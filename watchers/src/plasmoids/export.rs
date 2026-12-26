//! Secure, atomic JSON publication for watcher-backed plasmoids.

use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::HashMap;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{SystemTime, UNIX_EPOCH};

const SCHEMA_VERSION: u32 = 1;
static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);

#[derive(Clone, Copy, Debug, Deserialize, Eq, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Status {
    Initializing,
    Ok,
    Degraded,
    Error,
    Disabled,
}

#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct Envelope {
    pub schema_version: u32,
    pub generation: u64,
    pub updated_at_ms: u64,
    pub last_success_at_ms: Option<u64>,
    pub status: Status,
    pub error: Option<String>,
    pub data: Value,
}

#[derive(Debug, Default)]
struct PublisherState {
    cache: HashMap<String, Envelope>,
}

#[derive(Clone, Debug)]
pub struct Publisher {
    directory: PathBuf,
    state: Arc<Mutex<PublisherState>>,
}

impl Publisher {
    pub fn new() -> Result<Self, String> {
        Self::at(runtime_dir())
    }

    pub fn at(directory: impl AsRef<Path>) -> Result<Self, String> {
        ensure_private_directory(directory.as_ref(), unsafe { libc::getuid() })
            .map_err(|err| format!("{}: {err}", directory.as_ref().display()))?;
        Ok(Self {
            directory: directory.as_ref().to_path_buf(),
            state: Arc::new(Mutex::new(PublisherState::default())),
        })
    }

    pub fn publish(
        &self,
        source: &str,
        status: Status,
        error: Option<String>,
        data: Value,
    ) -> Result<Envelope, String> {
        let mut guard = self.lock()?;
        self.publish_at(&mut guard, source, status, error, data, now_ms(), false)
    }

    /// Create an initial export only when no file exists; restarts never replace the last valid
    /// collection with an empty placeholder.
    pub fn initialize(&self, source: &str, data: Value) -> Result<(), String> {
        let mut guard = self.lock()?;
        let path = self.path(source)?;
        match fs::symlink_metadata(&path) {
            Ok(_) => Ok(()),
            Err(err) if err.kind() == io::ErrorKind::NotFound => self
                .publish_at(&mut guard, source, Status::Initializing, None, data, now_ms(), false)
                .map(|_| ()),
            Err(err) => Err(format!("could not inspect {}: {err}", path.display())),
        }
    }

    /// Writes a heartbeat even when its payload is unchanged. Export payload files do not use
    /// this path: their freshness is represented by the shared status heartbeat instead.
    pub fn heartbeat(&self, data: Value) -> Result<Envelope, String> {
        let mut guard = self.lock()?;
        self.publish_at(&mut guard, "status", Status::Ok, None, data, now_ms(), true)
    }

    pub fn fail(&self, source: &str, error: impl Into<String>) -> Result<Envelope, String> {
        let mut guard = self.lock()?;
        let previous = self.previous_envelope(&mut guard, source)?;
        self.publish_at(
            &mut guard,
            source,
            Status::Error,
            Some(error.into()),
            previous.data,
            now_ms(),
            false,
        )
    }

    pub fn read(&self, source: &str) -> Result<Option<Envelope>, String> {
        let path = self.path(source)?;
        let metadata = match fs::symlink_metadata(&path) {
            Ok(metadata) => metadata,
            Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(None),
            Err(err) => return Err(format!("could not inspect {}: {err}", path.display())),
        };
        validate_file(&path, &metadata, unsafe { libc::getuid() })?;
        if metadata.permissions().mode() & 0o777 != 0o600 {
            fs::set_permissions(&path, fs::Permissions::from_mode(0o600))
                .map_err(|err| format!("could not secure {}: {err}", path.display()))?;
        }
        let mut file =
            File::open(&path).map_err(|err| format!("could not read {}: {err}", path.display()))?;
        let mut bytes = Vec::new();
        file.read_to_end(&mut bytes)
            .map_err(|err| format!("could not read {}: {err}", path.display()))?;
        serde_json::from_slice(&bytes)
            .map(Some)
            .map_err(|err| format!("invalid {}: {err}", path.display()))
    }

    fn previous_envelope(
        &self,
        state: &mut PublisherState,
        source: &str,
    ) -> Result<Envelope, String> {
        if let Some(cached) = state.cache.get(source) {
            return Ok(cached.clone());
        }
        let loaded = self.read(source)?.unwrap_or_else(initial_envelope);
        state.cache.insert(source.to_owned(), loaded.clone());
        Ok(loaded)
    }

    fn publish_at(
        &self,
        state: &mut PublisherState,
        source: &str,
        status: Status,
        error: Option<String>,
        data: Value,
        timestamp: u64,
        touch_heartbeat: bool,
    ) -> Result<Envelope, String> {
        let path = self.path(source)?;
        let previous = self.previous_envelope(state, source)?;
        let is_success = matches!(status, Status::Ok | Status::Degraded);
        let meaningful_change =
            previous.data != data || previous.status != status || previous.error != error;

        if !meaningful_change && !touch_heartbeat {
            return Ok(previous);
        }

        let envelope = Envelope {
            schema_version: SCHEMA_VERSION,
            generation: previous.generation + u64::from(meaningful_change),
            updated_at_ms: timestamp,
            last_success_at_ms: if is_success {
                Some(timestamp)
            } else {
                previous.last_success_at_ms
            },
            status,
            error,
            data,
        };
        let bytes = serde_json::to_vec(&envelope)
            .map_err(|err| format!("could not serialize {}: {err}", path.display()))?;
        self.atomic_write(&path, &bytes)?;
        state.cache.insert(source.to_owned(), envelope.clone());
        Ok(envelope)
    }

    fn path(&self, source: &str) -> Result<PathBuf, String> {
        if source.is_empty()
            || !source
                .bytes()
                .all(|byte| byte.is_ascii_lowercase() || byte.is_ascii_digit() || byte == b'-')
        {
            return Err(format!("invalid export name '{source}'"));
        }
        Ok(self.directory.join(format!("{source}.json")))
    }

    fn lock(&self) -> Result<std::sync::MutexGuard<'_, PublisherState>, String> {
        self.state
            .lock()
            .map_err(|_| "export publication lock is poisoned".to_string())
    }

    fn atomic_write(&self, path: &Path, bytes: &[u8]) -> Result<(), String> {
        match fs::symlink_metadata(path) {
            Ok(metadata) => {
                validate_file(path, &metadata, unsafe { libc::getuid() })?;
                let existing = fs::read(path)
                    .map_err(|err| format!("could not read {}: {err}", path.display()))?;
                if existing == bytes {
                    return Ok(());
                }
            }
            Err(err) if err.kind() == io::ErrorKind::NotFound => {}
            Err(err) => return Err(format!("could not inspect {}: {err}", path.display())),
        }

        let id = NEXT_TEMP.fetch_add(1, Ordering::Relaxed);
        let temporary = self.directory.join(format!(
            ".{}.{}.{}.tmp",
            path.file_name()
                .and_then(|name| name.to_str())
                .unwrap_or("export"),
            std::process::id(),
            id
        ));
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(0o600)
            .open(&temporary)
            .map_err(|err| format!("could not create {}: {err}", temporary.display()))?;
        let write_result = file
            .write_all(bytes)
            .and_then(|()| file.set_permissions(fs::Permissions::from_mode(0o600)));
        drop(file);
        if let Err(err) = write_result {
            let _ = fs::remove_file(&temporary);
            return Err(format!("could not write {}: {err}", temporary.display()));
        }

        // Check the destination again immediately before rename. Rename replaces a symlink
        // itself, but refusing it makes an unsafe pre-existing path visible to the operator.
        match fs::symlink_metadata(path) {
            Ok(metadata) => {
                if let Err(error) = validate_file(path, &metadata, unsafe { libc::getuid() }) {
                    let _ = fs::remove_file(&temporary);
                    return Err(error);
                }
            }
            Err(err) if err.kind() == io::ErrorKind::NotFound => {}
            Err(err) => {
                let _ = fs::remove_file(&temporary);
                return Err(format!("could not inspect {}: {err}", path.display()));
            }
        }
        if let Err(err) = fs::rename(&temporary, path) {
            let _ = fs::remove_file(&temporary);
            return Err(format!("could not publish {}: {err}", path.display()));
        }
        Ok(())
    }
}

pub fn runtime_dir() -> PathBuf {
    PathBuf::from(format!("/tmp/watchers-{}", unsafe { libc::getuid() }))
}

fn ensure_private_directory(path: &Path, expected_uid: u32) -> io::Result<()> {
    match fs::symlink_metadata(path) {
        Ok(metadata) => validate_directory(path, &metadata, expected_uid)?,
        Err(err) if err.kind() == io::ErrorKind::NotFound => {
            let mut builder = fs::DirBuilder::new();
            builder.mode(0o700);
            match builder.create(path) {
                Ok(()) => {}
                Err(err) if err.kind() == io::ErrorKind::AlreadyExists => {}
                Err(err) => return Err(err),
            }
        }
        Err(err) => return Err(err),
    }

    let metadata = fs::symlink_metadata(path)?;
    validate_directory(path, &metadata, expected_uid)?;
    fs::set_permissions(path, fs::Permissions::from_mode(0o700))
}

fn validate_directory(path: &Path, metadata: &fs::Metadata, expected_uid: u32) -> io::Result<()> {
    if metadata.file_type().is_symlink() || !metadata.is_dir() {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            format!("{} is not a real directory", path.display()),
        ));
    }
    if metadata.uid() != expected_uid {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            format!(
                "{} is owned by uid {}, expected uid {expected_uid}",
                path.display(),
                metadata.uid()
            ),
        ));
    }
    Ok(())
}

fn validate_file(path: &Path, metadata: &fs::Metadata, expected_uid: u32) -> Result<(), String> {
    if metadata.file_type().is_symlink() || !metadata.is_file() {
        return Err(format!("{} is not a regular file", path.display()));
    }
    if metadata.uid() != expected_uid {
        return Err(format!(
            "{} is owned by uid {}, expected uid {expected_uid}",
            path.display(),
            metadata.uid()
        ));
    }
    Ok(())
}

fn initial_envelope() -> Envelope {
    Envelope {
        schema_version: SCHEMA_VERSION,
        generation: 0,
        updated_at_ms: 0,
        last_success_at_ms: None,
        status: Status::Initializing,
        error: None,
        data: Value::Object(Default::default()),
    }
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis()
        .min(u64::MAX as u128) as u64
}

#[cfg(test)]
mod tests {
    use super::{ensure_private_directory, Publisher, Status};
    use serde_json::json;
    use std::fs;
    use std::os::unix::fs::MetadataExt;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);

    impl TempDir {
        fn new() -> Self {
            let id = NEXT_DIR.fetch_add(1, Ordering::Relaxed);
            let path = std::env::temp_dir()
                .join(format!("watchers-export-test-{}-{id}", std::process::id()));
            fs::create_dir(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn exports_are_private_and_increment_only_for_changes() {
        let root = TempDir::new();
        let publisher = Publisher::at(&root.0).unwrap();
        let first = publisher
            .publish("diskusage", Status::Ok, None, json!({"disks": []}))
            .unwrap();
        let path = root.0.join("diskusage.json");
        let before = fs::symlink_metadata(&path).unwrap();
        assert_eq!(before.mode() & 0o777, 0o600);
        assert_eq!(fs::metadata(&root.0).unwrap().mode() & 0o777, 0o700);

        let unchanged = publisher
            .publish("diskusage", Status::Ok, None, json!({"disks": []}))
            .unwrap();
        let after = fs::symlink_metadata(&path).unwrap();
        assert_eq!(unchanged.generation, first.generation);
        assert_eq!(before.ino(), after.ino());

        let changed = publisher
            .publish("diskusage", Status::Ok, None, json!({"disks": [1]}))
            .unwrap();
        assert_eq!(changed.generation, first.generation + 1);
        assert_ne!(before.ino(), fs::symlink_metadata(&path).unwrap().ino());
    }

    #[test]
    fn failures_keep_the_last_valid_payload_and_recovery_clears_error() {
        let root = TempDir::new();
        let publisher = Publisher::at(&root.0).unwrap();
        publisher
            .publish("psssnapshot", Status::Ok, None, json!({"rows": [1]}))
            .unwrap();
        let failed = publisher.fail("psssnapshot", "proc scan failed").unwrap();
        assert_eq!(failed.data, json!({"rows": [1]}));
        assert_eq!(failed.status, Status::Error);
        assert_eq!(failed.error.as_deref(), Some("proc scan failed"));

        let recovered = publisher
            .publish("psssnapshot", Status::Ok, None, json!({"rows": [1]}))
            .unwrap();
        assert_eq!(recovered.status, Status::Ok);
        assert_eq!(recovered.error, None);
        assert_eq!(recovered.data, json!({"rows": [1]}));
    }

    #[test]
    fn rejects_symlink_directories_and_destinations() {
        let root = TempDir::new();
        let real = root.0.join("real");
        fs::create_dir(&real).unwrap();
        let link = root.0.join("link");
        std::os::unix::fs::symlink(&real, &link).unwrap();
        assert!(Publisher::at(&link).is_err());

        let publisher = Publisher::at(&real).unwrap();
        let target = root.0.join("target");
        fs::write(&target, b"keep").unwrap();
        std::os::unix::fs::symlink(&target, real.join("diskusage.json")).unwrap();
        assert!(publisher
            .publish("diskusage", Status::Ok, None, json!({"disks": []}))
            .is_err());
        assert_eq!(fs::read(&target).unwrap(), b"keep");
    }

    #[test]
    fn rejects_a_directory_with_the_wrong_owner() {
        let root = TempDir::new();
        let expected = unsafe { libc::getuid() }.wrapping_add(1);
        assert!(ensure_private_directory(&root.0, expected).is_err());
    }

    #[test]
    fn publisher_restart_reads_the_previous_generation() {
        let root = TempDir::new();
        let first = Publisher::at(&root.0).unwrap();
        let written = first
            .publish("mytoolbox", Status::Ok, None, json!({"online": true}))
            .unwrap();
        drop(first);
        let restarted = Publisher::at(&root.0).unwrap();
        let next = restarted
            .publish("mytoolbox", Status::Ok, None, json!({"online": false}))
            .unwrap();
        assert_eq!(next.generation, written.generation + 1);
    }

    #[test]
    fn cloned_publishers_serialize_concurrent_generation_updates() {
        let root = TempDir::new();
        let publisher = Publisher::at(&root.0).unwrap();
        let mut threads = Vec::new();
        for value in 0..8 {
            let publisher = publisher.clone();
            threads.push(std::thread::spawn(move || {
                publisher
                    .publish("devices-alerts", Status::Ok, None, json!({"value": value}))
                    .unwrap();
            }));
        }
        for thread in threads {
            thread.join().unwrap();
        }
        let final_state = publisher.read("devices-alerts").unwrap().unwrap();
        assert_eq!(final_state.generation, 8);
        assert!(final_state.data["value"]
            .as_u64()
            .is_some_and(|value| value < 8));
    }

    #[test]
    fn initialize_does_not_replace_a_valid_payload() {
        let root = TempDir::new();
        let publisher = Publisher::at(&root.0).unwrap();
        let written = publisher
            .publish("psssnapshot", Status::Ok, None, json!({"rows": [1]}))
            .unwrap();
        publisher
            .initialize("psssnapshot", json!({"rows": []}))
            .unwrap();
        let current = publisher.read("psssnapshot").unwrap().unwrap();
        assert_eq!(current.generation, written.generation);
        assert_eq!(current.data, json!({"rows": [1]}));
    }

    #[test]
    fn initialize_creates_a_missing_export_without_relocking_the_publisher() {
        let root = TempDir::new();
        let publisher = Publisher::at(&root.0).unwrap();
        publisher
            .initialize("psssnapshot", json!({"rows": []}))
            .unwrap();
        let current = publisher.read("psssnapshot").unwrap().unwrap();
        assert_eq!(current.status, Status::Initializing);
        assert_eq!(current.data, json!({"rows": []}));
    }
}
