//! Revisioned, atomic storage for the Gmail watcher sync state and mail cache.
//!
//! Files live under `$XDG_CACHE_HOME/watchers/gmail/` with mode 0600. Both
//! files carry `data_revision`; unknown keys (top-level and nested in cached
//! mails) are preserved on rewrite. Invalid JSON, corrupt revision markers and
//! future revisions are never overwritten.

use crate::data_revision::shared_data_revision;
use serde::{Deserialize, Serialize};
use serde_json::{Map, Value, json};
use std::collections::{BTreeMap, HashMap};
use std::fs::{self, File, OpenOptions};
use std::io::{self, Write};
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::os::unix::io::AsRawFd;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

pub const DATA_REVISION: u64 = 1;

static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);

pub fn oauth_token_path(dir: &Path) -> PathBuf {
    dir.join("oauth.json")
}

pub fn read_refresh_token(path: &Path) -> Option<String> {
    let text = fs::read_to_string(path).ok()?;
    let value: Value = serde_json::from_str(&text).ok()?;
    value
        .get("refresh_token")
        .and_then(Value::as_str)
        .map(str::trim)
        .filter(|token| !token.is_empty())
        .map(str::to_string)
}

#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Mail {
    pub id: String,
    pub uid: u64,
    pub uidvalidity: u64,
    pub subject: String,
    pub from: String,
    pub body: String,
    pub received_at: u64,
    #[serde(flatten)]
    pub extra: BTreeMap<String, Value>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct SyncState {
    pub uidvalidity: u64,
    pub last_uid: u64,
    /// True when a usable state marker existed on disk (as opposed to a first
    /// run or a missing/corrupt state file that needs a fresh baseline).
    pub initialized: bool,
}

pub struct MailStore {
    dir: PathBuf,
}

impl MailStore {
    pub fn new(dir: PathBuf) -> Self {
        Self { dir }
    }

    pub fn state_path(&self) -> PathBuf {
        self.dir.join("state.json")
    }

    pub fn mails_path(&self) -> PathBuf {
        self.dir.join("mails.json")
    }

    pub fn oauth_path(&self) -> PathBuf {
        oauth_token_path(&self.dir)
    }

    pub fn load_refresh_token(&self) -> Option<String> {
        read_refresh_token(&self.oauth_path())
    }

    pub fn save_refresh_token(
        &self,
        email: &str,
        refresh_token: &str,
    ) -> Result<bool, String> {
        ensure_dir(&self.dir)?;
        let path = self.oauth_path();
        let _guard = FileLock::acquire(&lock_path(&path))?;
        let file = read_state_file(&path);
        if !file.writable {
            return Ok(false);
        }
        let mut object = file.object;
        object.insert("data_revision".to_string(), json!(DATA_REVISION));
        object.insert("email".to_string(), json!(email));
        object.insert("refresh_token".to_string(), json!(refresh_token));
        write_json_atomic(&path, &Value::Object(object))?;
        Ok(true)
    }

    pub fn load_sync_state(&self) -> SyncState {
        read_sync_state(&self.state_path())
    }

    pub fn save_sync_state(&self, state: &SyncState) -> Result<bool, String> {
        ensure_dir(&self.dir)?;
        let path = self.state_path();
        let _guard = FileLock::acquire(&lock_path(&path))?;
        let file = read_state_file(&path);
        if !file.writable {
            return Ok(false);
        }
        let mut object = file.object;
        object.insert("data_revision".to_string(), json!(DATA_REVISION));
        object.insert("uidvalidity".to_string(), json!(state.uidvalidity));
        object.insert("last_uid".to_string(), json!(state.last_uid));
        write_json_atomic(&path, &Value::Object(object))?;
        Ok(true)
    }

    pub fn load_mails(&self) -> Vec<Mail> {
        read_mails_file(&self.mails_path()).mails
    }

    /// Store a mail at the front of the cache, de-duplicating by id and keeping
    /// at most `keep` entries. Existing unknown keys are retained.
    pub fn add_mail(&self, mail: &Mail, keep: usize) -> Result<bool, String> {
        ensure_dir(&self.dir)?;
        let path = self.mails_path();
        let _guard = FileLock::acquire(&lock_path(&path))?;
        let file = read_mails_file(&path);
        if !file.writable {
            return Ok(false);
        }
        let mut mails = file.mails;
        mails.retain(|existing| existing.id != mail.id);
        mails.insert(0, mail.clone());
        mails.truncate(keep.max(1));

        let mut array = Vec::with_capacity(mails.len());
        for item in &mails {
            let serialized = serde_json::to_value(item).map_err(|error| error.to_string())?;
            let merged = if let Some(existing) = file.raw_by_id.get(&item.id) {
                let mut object = existing.clone();
                if let Value::Object(fields) = serialized {
                    for (key, value) in fields {
                        if key == "extra" {
                            continue;
                        }
                        object.insert(key, value);
                    }
                    if let Some(Value::Object(extra)) = item.extra_to_value() {
                        for (key, value) in extra {
                            object.entry(key).or_insert(value);
                        }
                    }
                }
                Value::Object(object)
            } else {
                serialized
            };
            array.push(merged);
        }

        let mut object = file.object;
        object.insert("data_revision".to_string(), json!(DATA_REVISION));
        object.insert("mails".to_string(), Value::Array(array));
        write_json_atomic(&path, &Value::Object(object))?;
        Ok(true)
    }

    pub fn find_mail(&self, id: Option<&str>) -> Option<Mail> {
        let mails = self.load_mails();
        match id {
            Some(id) => mails.into_iter().find(|mail| mail.id == id),
            None => mails.into_iter().next(),
        }
    }
}

impl Mail {
    /// Helper used while merging raw cached entries back into serialized mails.
    fn extra_to_value(&self) -> Option<Value> {
        if self.extra.is_empty() {
            None
        } else {
            Some(Value::Object(self.extra.clone().into_iter().collect()))
        }
    }
}

struct StateFile {
    object: Map<String, Value>,
    writable: bool,
}

fn read_sync_state(path: &Path) -> SyncState {
    let file = read_state_file(path);
    let uidvalidity = file.object.get("uidvalidity").and_then(Value::as_u64);
    let last_uid = file.object.get("last_uid").and_then(Value::as_u64);
    SyncState {
        uidvalidity: uidvalidity.unwrap_or(0),
        last_uid: last_uid.unwrap_or(0),
        initialized: uidvalidity.is_some() || last_uid.is_some(),
    }
}

fn read_state_file(path: &Path) -> StateFile {
    match fs::read_to_string(path) {
        Err(error) if error.kind() == io::ErrorKind::NotFound => StateFile {
            object: Map::new(),
            writable: true,
        },
        Err(_) => StateFile {
            object: Map::new(),
            writable: false,
        },
        Ok(text) => match serde_json::from_str::<Value>(&text) {
            Ok(Value::Object(object)) => {
                let revision = shared_data_revision(&Value::Object(object.clone()));
                StateFile {
                    object,
                    writable: revision <= DATA_REVISION,
                }
            }
            Ok(_) | Err(_) => StateFile {
                object: Map::new(),
                writable: false,
            },
        },
    }
}

struct MailsFile {
    object: Map<String, Value>,
    mails: Vec<Mail>,
    raw_by_id: HashMap<String, Map<String, Value>>,
    writable: bool,
}

fn read_mails_file(path: &Path) -> MailsFile {
    let file = read_state_file(path);
    let mut writable = file.writable;
    let mut mails = Vec::new();
    let mut raw_by_id = HashMap::new();
    match file.object.get("mails") {
        None => {}
        Some(Value::Array(entries)) => {
            for entry in entries {
                let Ok(mail) = serde_json::from_value::<Mail>(entry.clone()) else {
                    writable = false;
                    continue;
                };
                if let Value::Object(object) = entry {
                    raw_by_id.insert(mail.id.clone(), object.clone());
                }
                mails.push(mail);
            }
        }
        Some(_) => writable = false,
    }
    MailsFile {
        object: file.object,
        mails,
        raw_by_id,
        writable,
    }
}

fn ensure_dir(dir: &Path) -> Result<(), String> {
    if !dir.exists() {
        fs::create_dir_all(dir)
            .map_err(|error| format!("could not create {}: {error}", dir.display()))?;
        let _ = fs::set_permissions(dir, fs::Permissions::from_mode(0o700));
    }
    let metadata = fs::symlink_metadata(dir)
        .map_err(|error| format!("could not stat {}: {error}", dir.display()))?;
    if metadata.file_type().is_symlink() || !metadata.is_dir() {
        return Err(format!(
            "refusing unsafe Gmail cache directory {}",
            dir.display()
        ));
    }
    Ok(())
}

fn lock_path(path: &Path) -> PathBuf {
    let name = path
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_else(|| "gmail".to_string());
    path.with_file_name(format!(".{name}.lock"))
}

struct FileLock {
    file: File,
}

impl FileLock {
    fn acquire(path: &Path) -> Result<Self, String> {
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .mode(0o600)
            .open(path)
            .map_err(|error| format!("could not open lock {}: {error}", path.display()))?;
        loop {
            let result = unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX) };
            if result == 0 {
                return Ok(Self { file });
            }
            let error = io::Error::last_os_error();
            if error.kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(format!("could not lock {}: {error}", path.display()));
        }
    }
}

impl Drop for FileLock {
    fn drop(&mut self) {
        unsafe {
            libc::flock(self.file.as_raw_fd(), libc::LOCK_UN);
        }
    }
}

fn write_json_atomic(path: &Path, value: &Value) -> Result<(), String> {
    if let Ok(metadata) = fs::symlink_metadata(path) {
        if metadata.file_type().is_symlink() || !metadata.is_file() {
            return Err(format!("refusing unsafe Gmail state path {}", path.display()));
        }
    }
    let parent = path
        .parent()
        .ok_or_else(|| format!("{} has no parent directory", path.display()))?;
    let mut bytes = serde_json::to_vec_pretty(value).map_err(|error| error.to_string())?;
    bytes.push(b'\n');
    let name = path
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_else(|| "gmail.json".to_string());
    let temporary = parent.join(format!(
        ".{name}.{}.{}.tmp",
        std::process::id(),
        NEXT_TEMP.fetch_add(1, Ordering::Relaxed)
    ));
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(0o600)
        .open(&temporary)
        .map_err(|error| format!("could not create {}: {error}", temporary.display()))?;
    if let Err(error) = file
        .write_all(&bytes)
        .and_then(|_| file.sync_all())
        .and_then(|_| file.set_permissions(fs::Permissions::from_mode(0o600)))
    {
        let _ = fs::remove_file(&temporary);
        return Err(format!("could not write {}: {error}", temporary.display()));
    }
    drop(file);
    if let Err(error) = fs::rename(&temporary, path) {
        let _ = fs::remove_file(&temporary);
        return Err(format!("could not publish {}: {error}", path.display()));
    }
    if let Ok(directory) = File::open(parent) {
        let _ = directory.sync_all();
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{Mail, MailStore, SyncState, DATA_REVISION};
    use serde_json::{Value, json};
    use std::fs;
    use std::os::unix::fs::PermissionsExt;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_ID: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);
    impl TempDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-gmail-store-{}-{}",
                std::process::id(),
                NEXT_ID.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).expect("create temp dir");
            Self(path)
        }
    }
    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn sample_mail(id: &str) -> Mail {
        Mail {
            id: id.to_string(),
            uid: 10,
            uidvalidity: 7,
            subject: "Hello".to_string(),
            from: "alice@example.com".to_string(),
            body: "Body".to_string(),
            received_at: 1234,
            ..Mail::default()
        }
    }

    #[test]
    fn legacy_state_migrates_once_and_is_idempotent() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        fs::write(
            store.state_path(),
            r#"{ "uidvalidity": 7, "last_uid": 42, "future_top": { "keep": true } }"#,
        )
        .expect("write legacy state");
        let state = store.load_sync_state();
        assert_eq!(
            state,
            SyncState {
                uidvalidity: 7,
                last_uid: 42,
                initialized: true
            }
        );
        assert!(store.save_sync_state(&state).expect("save state"));
        let first = fs::read_to_string(store.state_path()).expect("read state");
        let parsed: Value = serde_json::from_str(&first).expect("valid JSON");
        assert_eq!(parsed["data_revision"], json!(DATA_REVISION));
        assert_eq!(parsed["future_top"]["keep"], json!(true));
        assert!(store.save_sync_state(&state).expect("idempotent save"));
        let second: Value =
            serde_json::from_str(&fs::read_to_string(store.state_path()).unwrap()).unwrap();
        assert_eq!(first.parse::<Value>().unwrap(), second);
        let mode = fs::metadata(store.state_path())
            .unwrap()
            .permissions()
            .mode()
            & 0o777;
        assert_eq!(mode, 0o600);
    }

    #[test]
    fn future_revision_and_corrupt_revision_are_readable_but_never_overwritten() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        for revision in [json!(DATA_REVISION + 1), json!(true), json!(-1), json!("bogus")] {
            let original = json!({
                "data_revision": revision,
                "uidvalidity": 7,
                "last_uid": 42,
                "future_top": { "nested": [1, 2] },
                "mails": [{ "id": "7-42", "uid": 42, "uidvalidity": 7, "subject": "Keep" }]
            });
            let bytes = serde_json::to_vec_pretty(&original).unwrap();
            fs::write(store.state_path(), &bytes).unwrap();
            fs::write(store.mails_path(), &bytes).unwrap();
            let state = store.load_sync_state();
            assert_eq!(state.last_uid, 42);
            assert_eq!(store.load_mails()[0].subject, "Keep");
            assert!(!store.save_sync_state(&state).expect("refuse without error"));
            assert!(!store.add_mail(&sample_mail("new"), 5).expect("refuse without error"));
            assert_eq!(fs::read(store.state_path()).unwrap(), bytes);
            assert_eq!(fs::read(store.mails_path()).unwrap(), bytes);
        }
    }

    #[test]
    fn oauth_token_round_trips_preserves_unknown_keys_and_refuses_bad_files() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        fs::write(
            store.oauth_path(),
            r#"{ "refresh_token": "old", "future_top": { "keep": true } }"#,
        )
        .unwrap();
        assert!(store.save_refresh_token("user@gmail.com", "new-token").unwrap());
        let saved: Value =
            serde_json::from_str(&fs::read_to_string(store.oauth_path()).unwrap()).unwrap();
        assert_eq!(saved["data_revision"], json!(DATA_REVISION));
        assert_eq!(saved["email"], json!("user@gmail.com"));
        assert_eq!(saved["refresh_token"], json!("new-token"));
        assert_eq!(saved["future_top"]["keep"], json!(true));
        assert_eq!(store.load_refresh_token().as_deref(), Some("new-token"));
        let mode = fs::metadata(store.oauth_path())
            .unwrap()
            .permissions()
            .mode()
            & 0o777;
        assert_eq!(mode, 0o600);

        for contents in [
            r#"{ "data_revision": 2, "refresh_token": "future" }"#.to_string(),
            r#"{ "data_revision": true, "refresh_token": "corrupt" }"#.to_string(),
            "{ broken".to_string(),
        ] {
            fs::write(store.oauth_path(), &contents).unwrap();
            assert!(!store.save_refresh_token("user@gmail.com", "new").unwrap());
            assert_eq!(fs::read_to_string(store.oauth_path()).unwrap(), contents);
        }
    }

    #[test]
    fn malformed_json_is_preserved_on_write() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        fs::write(store.state_path(), "{ broken").unwrap();
        fs::write(store.mails_path(), "not json").unwrap();
        assert!(!store.save_sync_state(&SyncState::default()).unwrap());
        assert!(!store.add_mail(&sample_mail("x"), 5).unwrap());
        assert_eq!(fs::read_to_string(store.state_path()).unwrap(), "{ broken");
        assert_eq!(fs::read_to_string(store.mails_path()).unwrap(), "not json");

        let malformed_shape = r#"{ "data_revision": 1, "mails": "not-an-array" }"#;
        fs::write(store.mails_path(), malformed_shape).unwrap();
        assert!(!store.add_mail(&sample_mail("y"), 5).unwrap());
        assert_eq!(fs::read_to_string(store.mails_path()).unwrap(), malformed_shape);

        let malformed_entry = r#"{ "data_revision": 1, "mails": [{ "uid": "bad" }] }"#;
        fs::write(store.mails_path(), malformed_entry).unwrap();
        assert!(!store.add_mail(&sample_mail("z"), 5).unwrap());
        assert_eq!(fs::read_to_string(store.mails_path()).unwrap(), malformed_entry);
    }

    #[test]
    fn mail_cache_preserves_unknown_top_level_and_nested_keys() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        let original = json!({
            "data_revision": DATA_REVISION,
            "future_top": { "nested": true },
            "mails": [{
                "id": "7-10",
                "uid": 10,
                "uidvalidity": 7,
                "subject": "Old",
                "future_mail_field": { "keep": "me" }
            }]
        });
        fs::write(store.mails_path(), serde_json::to_vec(&original).unwrap()).unwrap();
        let mail = Mail {
            uid: 10,
            subject: "Updated".to_string(),
            ..sample_mail("7-10")
        };
        assert!(store.add_mail(&mail, 5).unwrap());
        let saved: Value = serde_json::from_str(
            &fs::read_to_string(store.mails_path()).expect("read mails"),
        )
        .expect("valid JSON");
        assert_eq!(saved["future_top"]["nested"], json!(true));
        assert_eq!(saved["mails"][0]["subject"], json!("Updated"));
        assert_eq!(saved["mails"][0]["future_mail_field"]["keep"], json!("me"));
        assert_eq!(saved["data_revision"], json!(DATA_REVISION));
    }

    #[test]
    fn cache_truncates_to_limit_and_finds_latest_or_by_id() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        assert!(store.find_mail(None).is_none());
        for index in 1..=5 {
            let mail = Mail {
                uid: index,
                subject: format!("Mail {index}"),
                ..sample_mail(&format!("7-{index}"))
            };
            store.add_mail(&mail, 3).unwrap();
        }
        let mails = store.load_mails();
        assert_eq!(mails.len(), 3);
        assert_eq!(mails[0].subject, "Mail 5");
        assert_eq!(store.find_mail(None).unwrap().subject, "Mail 5");
        assert_eq!(store.find_mail(Some("7-3")).unwrap().subject, "Mail 3");
        assert!(store.find_mail(Some("missing")).is_none());
    }
}
