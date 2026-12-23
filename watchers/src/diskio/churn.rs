//! Persistent record of the SSD write-churn events this watcher detects.
//!
//! The watcher raises no desktop notifications; every detection is appended to
//! `~/.cache/disk-churn.json` instead, and the Bottleneck plasmoid renders that file as a
//! scrollable list through the shared watcher data source. A spike therefore stays visible
//! after the moment it happened, and the list survives a daemon restart.
//!
//! The file uses the same envelope every other watcher export uses (`schema_version`,
//! `generation`, `updated_at_ms`, `status`, `data`), because the plasmoid reads it with the
//! shared native `WatcherData` consumer. The churn list itself is `data.entries`.

use serde::{Deserialize, Serialize};
use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::os::unix::fs::{MetadataExt, OpenOptionsExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

pub const SCHEMA_VERSION: u32 = 1;
/// The plasmoid scrolls three rows; a longer tail only costs memory and sync time.
pub const MAX_ENTRIES: usize = 20;
/// Freshness is published per detection, not per sample, so the export is not a heartbeat.
const STATUS_OK: &str = "ok";
static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);

/// One detection: which app churned, how fast, and over which window.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct ChurnEntry {
    /// Human-facing app name (`Chrome`, `docker 0123456789ab`).
    pub label: String,
    /// Grouping key, so repeated detections of one app stay distinguishable.
    pub app: String,
    pub mb_per_min: u64,
    pub written_bytes: u64,
    pub span_secs: u64,
    pub detected_at_ms: u64,
    pub mounts: Vec<String>,
    pub units: Vec<String>,
}

/// The `data` object of the export document.
#[derive(Clone, Debug, Default, Deserialize, PartialEq, Serialize)]
pub struct ChurnLog {
    #[serde(default)]
    pub entries: Vec<ChurnEntry>,
}

/// The export envelope shared by every watcher-backed plasmoid.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
struct Envelope {
    schema_version: u32,
    generation: u64,
    updated_at_ms: u64,
    last_success_at_ms: u64,
    status: String,
    error: Option<String>,
    data: ChurnLog,
}

impl Default for Envelope {
    fn default() -> Self {
        Self {
            schema_version: SCHEMA_VERSION,
            generation: 0,
            updated_at_ms: 0,
            last_success_at_ms: 0,
            status: STATUS_OK.to_string(),
            error: None,
            data: ChurnLog::default(),
        }
    }
}

/// `$XDG_CACHE_HOME/disk-churn.json`, falling back to `~/.cache/disk-churn.json`.
pub fn default_path() -> Option<PathBuf> {
    if let Some(dir) = std::env::var_os("XDG_CACHE_HOME") {
        let dir = PathBuf::from(dir);
        if dir.is_absolute() {
            return Some(dir.join("disk-churn.json"));
        }
    }
    std::env::var_os("HOME").map(|home| PathBuf::from(home).join(".cache").join("disk-churn.json"))
}

/// Prepends `entry` to the log at `path`, stamps it and trims the tail.
pub fn record(path: &Path, mut entry: ChurnEntry) -> Result<(), String> {
    let detected_at_ms = now_ms();
    entry.detected_at_ms = detected_at_ms;
    let mut envelope = read(path)?;
    envelope.data.entries.insert(0, entry);
    envelope.data.entries.truncate(MAX_ENTRIES);
    envelope.generation += 1;
    envelope.updated_at_ms = detected_at_ms;
    envelope.last_success_at_ms = detected_at_ms;
    envelope.status = STATUS_OK.to_string();
    envelope.error = None;
    write(path, &envelope)
}

/// Reads the export, treating a missing or unparsable cache file as an empty history.
fn read(path: &Path) -> Result<Envelope, String> {
    match fs::symlink_metadata(path) {
        Ok(metadata) => {
            if metadata.file_type().is_symlink() || !metadata.is_file() {
                return Err(format!("{} is not a regular file", path.display()));
            }
            if metadata.uid() != unsafe { libc::getuid() } {
                return Err(format!("{} is owned by another user", path.display()));
            }
            if metadata.permissions().mode() & 0o777 != 0o600 {
                fs::set_permissions(path, fs::Permissions::from_mode(0o600))
                    .map_err(|err| format!("could not secure {}: {err}", path.display()))?;
            }
        }
        Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(Envelope::default()),
        Err(err) => return Err(format!("could not inspect {}: {err}", path.display())),
    }
    let bytes =
        fs::read(path).map_err(|err| format!("could not read {}: {err}", path.display()))?;
    match serde_json::from_slice(&bytes) {
        Ok(envelope) => Ok(envelope),
        Err(err) => {
            // A cache file is not authoritative state: a truncated write (power loss,
            // a killed editor) must not stop every later detection from being recorded.
            eprintln!(
                "watchers diskio: {} is not a valid churn export ({err}); starting a new one",
                path.display()
            );
            Ok(Envelope::default())
        }
    }
}

fn write(path: &Path, envelope: &Envelope) -> Result<(), String> {
    let directory = path
        .parent()
        .ok_or_else(|| format!("{} has no parent directory", path.display()))?;
    fs::create_dir_all(directory)
        .map_err(|err| format!("could not create {}: {err}", directory.display()))?;
    let bytes = serde_json::to_vec_pretty(envelope)
        .map_err(|err| format!("could not serialize the churn export: {err}"))?;

    let id = NEXT_TEMP.fetch_add(1, Ordering::Relaxed);
    let temporary = directory.join(format!(".disk-churn.{}.{}.tmp", std::process::id(), id));
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(0o600)
        .open(&temporary)
        .map_err(|err| format!("could not create {}: {err}", temporary.display()))?;
    let write_result = file
        .write_all(&bytes)
        .and_then(|()| file.set_permissions(fs::Permissions::from_mode(0o600)));
    drop(file);
    if let Err(err) = write_result {
        let _ = fs::remove_file(&temporary);
        return Err(format!("could not write {}: {err}", temporary.display()));
    }

    // Check the destination again immediately before the rename: a symlink there would
    // otherwise redirect the write somewhere the watcher must not touch.
    match fs::symlink_metadata(path) {
        Ok(metadata) if metadata.file_type().is_symlink() || !metadata.is_file() => {
            let _ = fs::remove_file(&temporary);
            return Err(format!("{} is not a regular file", path.display()));
        }
        Ok(metadata) if metadata.uid() != unsafe { libc::getuid() } => {
            let _ = fs::remove_file(&temporary);
            return Err(format!("{} is owned by another user", path.display()));
        }
        Ok(_) => {}
        Err(err) if err.kind() == io::ErrorKind::NotFound => {}
        Err(err) => {
            let _ = fs::remove_file(&temporary);
            return Err(format!("could not inspect {}: {err}", path.display()));
        }
    }

    fs::rename(&temporary, path).map_err(|err| {
        let _ = fs::remove_file(&temporary);
        format!("could not publish {}: {err}", path.display())
    })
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
    use super::{read, record, ChurnEntry, Envelope, MAX_ENTRIES, SCHEMA_VERSION};
    use std::fs;
    use std::os::unix::fs::{MetadataExt, PermissionsExt};
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);

    impl TempDir {
        fn new() -> Self {
            let id = NEXT_DIR.fetch_add(1, Ordering::Relaxed);
            let path = std::env::temp_dir()
                .join(format!("watchers-churn-test-{}-{id}", std::process::id()));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }

        fn file(&self) -> PathBuf {
            self.0.join("disk-churn.json")
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn entry(app: &str) -> ChurnEntry {
        ChurnEntry {
            label: app.to_string(),
            app: app.to_string(),
            mb_per_min: 600,
            written_bytes: 512 * 1024 * 1024,
            span_secs: 60,
            detected_at_ms: 0,
            mounts: vec!["/".to_string()],
            units: vec![format!("app-{app}-1234.scope")],
        }
    }

    #[test]
    fn records_newest_first_and_trims_the_tail() {
        let dir = TempDir::new();
        for index in 0..MAX_ENTRIES + 3 {
            record(&dir.file(), entry(&format!("app{index}"))).unwrap();
        }
        let envelope = read(&dir.file()).unwrap();
        assert_eq!(envelope.data.entries.len(), MAX_ENTRIES);
        assert_eq!(
            envelope.data.entries[0].app,
            format!("app{}", MAX_ENTRIES + 2)
        );
        assert!(envelope.data.entries[0].detected_at_ms > 0);
        assert_eq!(envelope.generation, (MAX_ENTRIES + 3) as u64);
        assert_eq!(envelope.schema_version, SCHEMA_VERSION);
        assert_eq!(envelope.status, "ok");
        assert!(envelope.updated_at_ms >= envelope.data.entries[0].detected_at_ms);
    }

    #[test]
    fn a_restart_reads_the_previous_entries() {
        let dir = TempDir::new();
        record(&dir.file(), entry("chrome")).unwrap();
        record(&dir.file(), entry("firefox")).unwrap();
        let envelope = read(&dir.file()).unwrap();
        assert_eq!(envelope.data.entries.len(), 2);
        assert_eq!(envelope.data.entries[0].app, "firefox");
        assert_eq!(envelope.data.entries[1].app, "chrome");
        assert_eq!(envelope.generation, 2);
    }

    #[test]
    fn a_corrupt_cache_file_is_replaced_instead_of_blocking_writes() {
        let dir = TempDir::new();
        fs::write(dir.file(), b"{\"entries\": [").unwrap();
        record(&dir.file(), entry("chrome")).unwrap();
        let envelope = read(&dir.file()).unwrap();
        assert_eq!(envelope.data.entries.len(), 1);
        assert_eq!(envelope.data.entries[0].app, "chrome");
    }

    #[test]
    fn the_export_matches_the_shared_watcher_envelope() {
        let dir = TempDir::new();
        record(&dir.file(), entry("chrome")).unwrap();
        let document: serde_json::Value =
            serde_json::from_slice(&fs::read(dir.file()).unwrap()).unwrap();
        // What the plasmoid's native reader validates before exposing the data.
        assert_eq!(document["schema_version"], 1);
        assert!(document["generation"].is_number());
        assert!(document["updated_at_ms"].is_number());
        assert!(document["last_success_at_ms"].is_number());
        assert_eq!(document["status"], "ok");
        assert!(document["error"].is_null());
        assert!(document["data"].is_object());
        assert_eq!(document["data"]["entries"][0]["label"], "chrome");
        assert_eq!(document["data"]["entries"][0]["mb_per_min"], 600);
        assert_eq!(
            document["data"]["entries"][0]["written_bytes"],
            512 * 1024 * 1024
        );
        assert_eq!(document["data"]["entries"][0]["span_secs"], 60);
        assert!(document["data"]["entries"][0]["detected_at_ms"].is_number());
        assert_eq!(document["data"]["entries"][0]["mounts"][0], "/");
        assert_eq!(
            document["data"]["entries"][0]["units"][0],
            "app-chrome-1234.scope"
        );
    }

    #[test]
    fn the_log_is_private() {
        let dir = TempDir::new();
        record(&dir.file(), entry("chrome")).unwrap();
        let metadata = fs::symlink_metadata(dir.file()).unwrap();
        assert_eq!(metadata.permissions().mode() & 0o777, 0o600);
        assert_eq!(metadata.uid(), unsafe { libc::getuid() });
    }

    #[test]
    fn refuses_to_write_through_a_symlink() {
        let dir = TempDir::new();
        let target = dir.0.join("target.json");
        fs::write(&target, b"keep").unwrap();
        std::os::unix::fs::symlink(&target, dir.file()).unwrap();
        assert!(record(&dir.file(), entry("chrome")).is_err());
        assert_eq!(fs::read(&target).unwrap(), b"keep");
        assert!(fs::symlink_metadata(dir.file())
            .unwrap()
            .file_type()
            .is_symlink());
    }

    #[test]
    fn a_missing_export_reads_as_an_empty_history() {
        let dir = TempDir::new();
        let envelope: Envelope = read(&dir.file()).unwrap();
        assert!(envelope.data.entries.is_empty());
        assert_eq!(envelope.schema_version, SCHEMA_VERSION);
    }
}
