//! Periodic cleanup of `/dev/shm/chrome_cache` to prevent tmpfs RAM buildup.

use std::fs;
use std::io::ErrorKind;
use std::os::unix::fs::MetadataExt;
use std::path::Path;
use std::time::Duration;

const CACHE_DIRS: &[&str] = &["/dev/shm/chrome_cache", "/tmp/chrome_cache"];
const DEFAULT_INTERVAL_MINUTES: u64 = 10;
const DEFAULT_MIN_MB: u64 = 100;
const BYTES_PER_MB: u64 = 1024 * 1024;

fn parse_min_cache_bytes(value: &str) -> Option<u64> {
    value.parse::<u64>().ok()?.checked_mul(BYTES_PER_MB)
}

fn min_cache_bytes() -> u64 {
    match std::env::var("CHROME_CACHE_MIN_MB") {
        Ok(value) => match parse_min_cache_bytes(&value) {
            Some(bytes) => bytes,
            None => {
                eprintln!("watchers chrome-cache: invalid CHROME_CACHE_MIN_MB '{value}', using {DEFAULT_MIN_MB} MiB");
                DEFAULT_MIN_MB * BYTES_PER_MB
            }
        },
        Err(_) => DEFAULT_MIN_MB * BYTES_PER_MB,
    }
}

fn parse_clear_interval(value: &str) -> Option<Duration> {
    let minutes = value.parse::<u64>().ok()?;
    if minutes == 0 {
        return None;
    }
    minutes.checked_mul(60).map(Duration::from_secs)
}

fn clear_interval() -> Duration {
    let default = Duration::from_secs(DEFAULT_INTERVAL_MINUTES * 60);
    match std::env::var("CHROME_CACHE_INTERVAL_MINUTES") {
        Ok(value) => match parse_clear_interval(&value) {
            Some(interval) => interval,
            None => {
                eprintln!("watchers chrome-cache: invalid CHROME_CACHE_INTERVAL_MINUTES '{value}', using {DEFAULT_INTERVAL_MINUTES} minutes");
                default
            }
        },
        Err(_) => default,
    }
}

pub fn run_daemon() -> ! {
    let interval = clear_interval();
    loop {
        std::thread::sleep(interval);
        clear_all();
    }
}

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        None | Some("daemon") => run_daemon(),
        Some("once") => {
            if clear_all() {
                0
            } else {
                1
            }
        }
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => {
            eprintln!("watchers chrome-cache: unknown command '{other}'");
            print_usage();
            2
        }
    }
}

fn print_usage() {
    eprintln!(
        "Environment:
  CHROME_CACHE_MIN_MB            minimum cache size in MiB before cleanup (default: 100)
                                 set to 0 to clean regardless of size
  CHROME_CACHE_INTERVAL_MINUTES  interval between cache checks (default: 10)
                                 must be a positive integer
"
    );
    eprintln!(
        "Usage: watchers chrome-cache [command]

Commands:
  daemon (default)  clear chrome_cache at the configured interval (default: 10 minutes)
  once              clear chrome_cache immediately and exit"
    );
}

fn clear_all() -> bool {
    let mut ok = true;
    let min_bytes = min_cache_bytes();
    for dir in CACHE_DIRS {
        match clear_if_needed(Path::new(dir), min_bytes) {
            Ok(removed) if removed > 0 => {
            }
            Ok(_) => {}
            Err(err) => {
                eprintln!("watchers chrome-cache: {err}");
                ok = false;
            }
        }
    }
    ok
}

fn is_safe_cache_path(dir: &Path) -> bool {
    dir.is_absolute()
        && dir != Path::new("/")
        && dir != Path::new("/tmp")
        && dir != Path::new("/dev/shm")
}

/// Measures allocated storage recursively without following symlinks.
fn cache_size_bytes(path: &Path) -> Result<u64, String> {
    let meta = match fs::symlink_metadata(path) {
        Ok(meta) => meta,
        Err(err) if err.kind() == ErrorKind::NotFound => return Ok(0),
        Err(err) => return Err(format!("could not stat {}: {err}", path.display())),
    };

    if meta.file_type().is_symlink() {
        return Ok(0);
    }

    let mut bytes = meta.blocks().saturating_mul(512);
    if meta.is_dir() {
        let entries = match fs::read_dir(path) {
            Ok(entries) => entries,
            Err(err) if err.kind() == ErrorKind::NotFound => return Ok(0),
            Err(err) => return Err(format!("could not read {}: {err}", path.display())),
        };
        for entry in entries {
            let entry = entry.map_err(|err| format!("could not read entry in {}: {err}", path.display()))?;
            bytes = bytes.saturating_add(cache_size_bytes(&entry.path())?);
        }
    }

    Ok(bytes)
}

/// Clears the cache only when its allocated size reaches the configured threshold.
fn clear_if_needed(dir: &Path, min_bytes: u64) -> Result<usize, String> {
    if !is_safe_cache_path(dir) {
        return Err(format!("refusing unsafe cache path: {}", dir.display()));
    }

    let meta = match fs::symlink_metadata(dir) {
        Ok(meta) => meta,
        Err(err) if err.kind() == ErrorKind::NotFound => return Ok(0),
        Err(err) => return Err(format!("could not stat {}: {err}", dir.display())),
    };

    if meta.file_type().is_symlink() || !meta.is_dir() || meta.uid() != unsafe { libc::getuid() } {
        return clear_dir_contents(dir);
    }

    if min_bytes > 0 && cache_size_bytes(dir)? < min_bytes {
        return Ok(0);
    }

    clear_dir_contents(dir)
}

/// Removes all files and subdirectories inside `dir` without removing `dir` itself.
fn clear_dir_contents(dir: &Path) -> Result<usize, String> {
    if !is_safe_cache_path(dir) {
        return Err(format!("refusing unsafe cache path: {}", dir.display()));
    }

    let meta = match fs::symlink_metadata(dir) {
        Ok(meta) => meta,
        Err(err) if err.kind() == ErrorKind::NotFound => return Ok(0),
        Err(err) => return Err(format!("could not stat {}: {err}", dir.display())),
    };

    if meta.file_type().is_symlink() || !meta.is_dir() {
        return Err(format!(
            "refusing to clear non-directory or symlink: {}",
            dir.display()
        ));
    }

    let uid = unsafe { libc::getuid() };
    if meta.uid() != uid {
        return Err(format!(
            "refusing to clear {} (owned by uid {}, expected {})",
            dir.display(),
            meta.uid(),
            uid
        ));
    }

    let entries =
        fs::read_dir(dir).map_err(|err| format!("could not read {}: {err}", dir.display()))?;

    let mut removed = 0;
    for entry in entries {
        let entry = match entry {
            Ok(entry) => entry,
            Err(err) => {
                eprintln!("watchers chrome-cache: read_dir error in {}: {err}", dir.display());
                continue;
            }
        };
        let path = entry.path();
        let file_type = match entry.file_type() {
            Ok(kind) => kind,
            Err(err) if err.kind() == ErrorKind::NotFound => continue,
            Err(err) => {
                eprintln!("watchers chrome-cache: could not inspect {}: {err}", path.display());
                continue;
            }
        };

        // DirEntry::file_type does not follow symlinks, so symlinked subdirs take remove_file.
        let result = if file_type.is_dir() {
            fs::remove_dir_all(&path)
        } else {
            fs::remove_file(&path)
        };

        match result {
            Ok(()) => removed += 1,
            Err(err) if err.kind() == ErrorKind::NotFound => {}
            Err(err) => {
                eprintln!("watchers chrome-cache: failed to remove {}: {err}", path.display());
            }
        }
    }

    Ok(removed)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_ID: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);

    impl TempDir {
        fn new(name: &str) -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-chrome-cache-{name}-{}-{}",
                std::process::id(),
                NEXT_ID.fetch_add(1, Ordering::Relaxed)
            ));
            let _ = fs::remove_dir_all(&path);
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn missing_dir_is_a_noop() {
        let missing = std::env::temp_dir().join(format!(
            "watchers-chrome-cache-missing-{}",
            std::process::id()
        ));
        assert_eq!(clear_dir_contents(&missing).unwrap(), 0);
    }

    #[test]
    fn clears_contents_and_preserves_root_dir() {
        let root = TempDir::new("clear");
        let cache = root.0.join("chrome_cache");
        let nested = cache.join("Default/Cache/Cache_Data");
        fs::create_dir_all(&nested).unwrap();
        fs::write(cache.join("index"), b"idx").unwrap();
        fs::write(nested.join("entry_0"), b"payload").unwrap();

        let removed = clear_dir_contents(&cache).unwrap();
        assert_eq!(removed, 2);
        assert!(cache.is_dir());
        assert_eq!(fs::read_dir(&cache).unwrap().count(), 0);
    }

    #[test]
    fn refuses_symlink_cache_root_without_touching_target() {
        let root = TempDir::new("symlink");
        let target = root.0.join("real_target");
        let link = root.0.join("chrome_cache");
        fs::create_dir_all(&target).unwrap();
        fs::write(target.join("keep.txt"), b"important").unwrap();
        std::os::unix::fs::symlink(&target, &link).unwrap();

        assert!(clear_dir_contents(&link).is_err());
        assert!(target.join("keep.txt").exists());
    }

    #[test]
    fn parses_configured_interval() {
        assert_eq!(parse_clear_interval("1"), Some(Duration::from_secs(60)));
        assert_eq!(parse_clear_interval("10"), Some(Duration::from_secs(600)));
        assert_eq!(parse_clear_interval("30"), Some(Duration::from_secs(1800)));
        assert_eq!(parse_clear_interval("0"), None);
        assert_eq!(parse_clear_interval("-1"), None);
        assert_eq!(parse_clear_interval("invalid"), None);
        assert_eq!(parse_clear_interval("1.5"), None);
        assert_eq!(parse_clear_interval(&u64::MAX.to_string()), None);
        assert_eq!(DEFAULT_INTERVAL_MINUTES, 10);
    }

    #[test]
    fn parses_configured_threshold() {
        assert_eq!(parse_min_cache_bytes("100"), Some(100 * BYTES_PER_MB));
        assert_eq!(parse_min_cache_bytes("200"), Some(200 * BYTES_PER_MB));
        assert_eq!(parse_min_cache_bytes("0"), Some(0));
        assert_eq!(parse_min_cache_bytes("invalid"), None);
        assert_eq!(parse_min_cache_bytes("-1"), None);
        assert_eq!(parse_min_cache_bytes(&u64::MAX.to_string()), None);
        assert_eq!(DEFAULT_MIN_MB, 100);
    }

    #[test]
    fn preserves_cache_below_threshold() {
        let root = TempDir::new("below-threshold");
        let file = root.0.join("entry");
        fs::write(&file, b"payload").unwrap();

        let bytes = cache_size_bytes(&root.0).unwrap();
        assert_eq!(clear_if_needed(&root.0, bytes + 1).unwrap(), 0);
        assert!(file.exists());
    }

    #[test]
    fn clears_cache_at_threshold() {
        let root = TempDir::new("at-threshold");
        let nested = root.0.join("Default/Cache");
        fs::create_dir_all(&nested).unwrap();
        fs::write(nested.join("entry"), vec![1u8; 8192]).unwrap();

        let bytes = cache_size_bytes(&root.0).unwrap();
        assert!(bytes >= 8192);
        assert_eq!(clear_if_needed(&root.0, bytes).unwrap(), 1);
        assert!(root.0.is_dir());
        assert_eq!(fs::read_dir(&root.0).unwrap().count(), 0);
    }

    #[test]
    fn cache_size_does_not_follow_symlinks() {
        let root = TempDir::new("size-symlink");
        let target = TempDir::new("size-target");
        fs::write(target.0.join("entry"), vec![1u8; 8192]).unwrap();
        let link = root.0.join("link");
        std::os::unix::fs::symlink(&target.0, &link).unwrap();

        assert_eq!(cache_size_bytes(&link).unwrap(), 0);
        assert_eq!(clear_if_needed(&root.0, 0).unwrap(), 1);
        assert!(target.0.join("entry").exists());
    }

    #[test]
    fn refuses_unsafe_roots() {
        assert!(clear_dir_contents(Path::new("/")).is_err());
        assert!(clear_dir_contents(Path::new("/tmp")).is_err());
        assert!(clear_dir_contents(Path::new("/dev/shm")).is_err());
    }
}
