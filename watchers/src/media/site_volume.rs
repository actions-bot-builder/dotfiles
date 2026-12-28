use std::collections::BTreeMap;
use std::env;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

fn settings_path() -> Result<PathBuf, String> {
    if let Some(sync_root) = env::var_os("DOTFILES_SYNC_REPO")
        .filter(|path| !path.is_empty())
        .map(PathBuf::from)
    {
        return Ok(sync_root.join("watchers/site-volumes.json"));
    }
    let config_dir = env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .or_else(|| env::var_os("HOME").map(|home| PathBuf::from(home).join(".config")))
        .ok_or_else(|| "HOME or XDG_CONFIG_HOME is missing".to_string())?;
    Ok(config_dir.join("watchers/site-volumes.json"))
}

pub fn normalize_hostname(hostname: &str) -> Result<String, String> {
    let trimmed = hostname.trim().to_ascii_lowercase();
    let hostname = trimmed.strip_suffix('.').unwrap_or(&trimmed);
    if hostname.is_empty() || hostname.len() > 253 {
        return Err("site hostname is empty or too long".to_string());
    }

    for label in hostname.split('.') {
        let bytes = label.as_bytes();
        if bytes.is_empty()
            || bytes.len() > 63
            || bytes[0] == b'-'
            || bytes[bytes.len() - 1] == b'-'
            || !bytes
                .iter()
                .all(|byte| byte.is_ascii_alphanumeric() || *byte == b'-')
        {
            return Err("site hostname is invalid".to_string());
        }
    }

    Ok(hostname
        .strip_prefix("www.")
        .unwrap_or(hostname)
        .to_string())
}

fn read_settings(path: &Path) -> Result<BTreeMap<String, u8>, String> {
    match fs::read(path) {
        Ok(contents) => serde_json::from_slice(&contents)
            .map_err(|err| format!("could not parse {}: {err}", path.display())),
        Err(err) if err.kind() == io::ErrorKind::NotFound => Ok(BTreeMap::new()),
        Err(err) => Err(format!("could not read {}: {err}", path.display())),
    }
}

pub fn get(hostname: &str) -> Result<Option<u8>, String> {
    get_at(&settings_path()?, hostname)
}

pub fn set(hostname: &str, volume: Option<u8>) -> Result<Option<u8>, String> {
    set_at(&settings_path()?, hostname, volume)
}

fn get_at(path: &Path, hostname: &str) -> Result<Option<u8>, String> {
    let hostname = normalize_hostname(hostname)?;
    let settings = read_settings(path)?;
    Ok(settings.get(&hostname).copied())
}

fn set_at(path: &Path, hostname: &str, volume: Option<u8>) -> Result<Option<u8>, String> {
    if volume.is_some_and(|volume| volume > 100) {
        return Err("site volume must be between 0 and 100".to_string());
    }

    let hostname = normalize_hostname(hostname)?;
    let _repo_lock = crate::sync_guard::lock_sync_repo_for_path(path)?;
    let _local_lock = if _repo_lock.is_none() {
        Some(rust_common::fs_util::FileLock::acquire_exclusive(
            &local_lock_path(path),
            "site volume settings lock",
        )?)
    } else {
        None
    };
    let mut settings = read_settings(path)?;
    if settings.get(&hostname).copied() == volume {
        return Ok(volume);
    }

    match volume {
        Some(volume) => {
            settings.insert(hostname, volume);
        }
        None => {
            settings.remove(&hostname);
        }
    }

    write_settings(path, &settings)?;
    Ok(volume)
}

fn local_lock_path(path: &Path) -> PathBuf {
    let name = path
        .file_name()
        .and_then(|name| name.to_str())
        .unwrap_or("site-volumes.json");
    path.with_file_name(format!(".{name}.lock"))
}

fn write_settings(path: &Path, settings: &BTreeMap<String, u8>) -> Result<(), String> {
    let mut contents = serde_json::to_vec_pretty(settings)
        .map_err(|err| format!("could not encode site volume settings: {err}"))?;
    contents.push(b'\n');
    rust_common::fs_util::atomic_write(path, &contents, 0o644)
        .map_err(|err| format!("could not write {}: {err}", path.display()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::sync::mpsc;
    use std::thread;
    use std::time::Duration;

    static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            let path = env::temp_dir().join(format!(
                "watchers-site-volume-{}-{}",
                std::process::id(),
                NEXT_DIR.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn normalizes_hostnames_and_validates_volumes() {
        assert_eq!(normalize_hostname(" WWW.Example.COM. ").unwrap(), "example.com");
        assert_eq!(normalize_hostname("www.www.example.com").unwrap(), "www.example.com");
        for invalid in ["", ".", "-bad.example", "bad-.example", "a..b", "example.com..", "a b"] {
            assert!(normalize_hostname(invalid).is_err(), "{invalid}");
        }

        let dir = TestDir::new();
        let path = dir.0.join("watchers/site-volumes.json");
        assert_eq!(set_at(&path, "example.com", Some(101)).unwrap_err(), "site volume must be between 0 and 100");
        assert_eq!(set_at(&path, "www.example.com", Some(0)).unwrap(), Some(0));
        assert_eq!(set_at(&path, "example.com", Some(100)).unwrap(), Some(100));
        assert_eq!(get_at(&path, "WWW.EXAMPLE.COM.").unwrap(), Some(100));
        assert_eq!(set_at(&path, "example.com", None).unwrap(), None);
        assert_eq!(get_at(&path, "example.com").unwrap(), None);
    }

    #[test]
    fn concurrent_local_updates_are_serialized_with_a_local_lock() {
        let dir = TestDir::new();
        let path = dir.0.join("site-volumes.json");
        let held_lock = rust_common::fs_util::FileLock::acquire_exclusive(
            &local_lock_path(&path),
            "test site volume lock",
        )
        .unwrap();
        let (started_tx, started_rx) = mpsc::channel();
        let (done_tx, done_rx) = mpsc::channel();
        let worker_path = path.clone();
        let worker = thread::spawn(move || {
            started_tx.send(()).unwrap();
            let result = set_at(&worker_path, "example.com", Some(42));
            done_tx.send(result).unwrap();
        });
        started_rx.recv().unwrap();
        assert!(
            done_rx.recv_timeout(Duration::from_millis(150)).is_err(),
            "site volume write did not wait for the local lock"
        );
        drop(held_lock);
        done_rx.recv_timeout(Duration::from_secs(2)).unwrap().unwrap();
        worker.join().unwrap();
        assert_eq!(get_at(&path, "example.com").unwrap(), Some(42));
    }

    #[test]
    fn malformed_settings_are_preserved_instead_of_overwritten() {
        let dir = TestDir::new();
        let path = dir.0.join("site-volumes.json");
        fs::write(&path, "{not json").unwrap();
        let err = set_at(&path, "example.com", Some(30)).unwrap_err();
        assert!(err.contains("could not parse"), "{err}");
        assert_eq!(fs::read_to_string(&path).unwrap(), "{not json");
    }
}
