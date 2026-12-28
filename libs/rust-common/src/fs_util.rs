//! Shared filesystem, locking, encoding, and allocator helpers.

#[cfg(unix)]
use std::fs::{self, File, OpenOptions};
#[cfg(unix)]
use std::io::{self, Write};
#[cfg(unix)]
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
#[cfg(unix)]
use std::os::unix::io::AsRawFd;
#[cfg(unix)]
use std::path::{Path, PathBuf};
#[cfg(unix)]
use std::sync::atomic::{AtomicU64, Ordering};
#[cfg(unix)]
use std::time::{SystemTime, UNIX_EPOCH};

#[cfg(unix)]
static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

/// Lowercase hexadecimal encoding of arbitrary bytes.
pub fn hex_encode(bytes: &[u8]) -> String {
    const DIGITS: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for &byte in bytes {
        out.push(DIGITS[(byte >> 4) as usize] as char);
        out.push(DIGITS[(byte & 0x0f) as usize] as char);
    }
    out
}

/// Decodes octal escapes (`\040`, `\011`, `\012`, `\134`, ...) used in `/proc/self/mountinfo`.
///
/// Processes left-to-right in a single pass so `\134040` decodes to literal `\040`.
pub fn unescape_octal(value: &str) -> String {
    if !value.contains('\\') {
        return value.to_string();
    }
    let bytes = value.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut index = 0;
    while index < bytes.len() {
        if bytes[index] == b'\\'
            && index + 3 < bytes.len()
            && matches!(bytes[index + 1], b'0'..=b'3')
            && matches!(bytes[index + 2], b'0'..=b'7')
            && matches!(bytes[index + 3], b'0'..=b'7')
        {
            let code = (bytes[index + 1] - b'0') * 64
                + (bytes[index + 2] - b'0') * 8
                + (bytes[index + 3] - b'0');
            out.push(code);
            index += 4;
        } else {
            out.push(bytes[index]);
            index += 1;
        }
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// Best-effort return of freed glibc heap pages to the OS.
pub fn trim_process_heap() {
    #[cfg(all(target_os = "linux", target_env = "gnu"))]
    unsafe {
        libc::malloc_trim(0);
    }
}

#[cfg(unix)]
pub fn create_temp_file_in(dir: &Path, prefix: &str, mode: u32) -> io::Result<(PathBuf, File)> {
    fs::create_dir_all(dir)?;
    let pid = std::process::id();
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_nanos())
        .unwrap_or(0);
    for _ in 0..64 {
        let seq = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
        let candidate = dir.join(format!(".{prefix}.{pid}.{nanos}.{seq}"));
        match OpenOptions::new()
            .write(true)
            .read(true)
            .create_new(true)
            .mode(mode)
            .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
            .open(&candidate)
        {
            Ok(file) => return Ok((candidate, file)),
            Err(err) if err.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(err) => return Err(err),
        }
    }
    Err(io::Error::new(
        io::ErrorKind::AlreadyExists,
        "could not allocate unique temporary file",
    ))
}

#[cfg(unix)]
pub fn sync_dir(dir: &Path) -> io::Result<()> {
    OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_DIRECTORY | libc::O_CLOEXEC)
        .open(dir)?
        .sync_all()
}

#[cfg(unix)]
pub fn set_file_mode(file: &File, mode: u32) -> io::Result<()> {
    if unsafe { libc::fchmod(file.as_raw_fd(), mode as libc::mode_t) } != 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

#[cfg(unix)]
fn atomic_write_inner(
    path: &Path,
    contents: &[u8],
    mode: u32,
    refuse_symlink: bool,
) -> io::Result<bool> {
    if let Ok(meta) = fs::symlink_metadata(path) {
        if meta.file_type().is_symlink() || !meta.is_file() {
            if refuse_symlink {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    format!("{} is not a regular file", path.display()),
                ));
            }
        } else if (meta.permissions().mode() & 0o777) == (mode & 0o777)
            && fs::read(path).is_ok_and(|existing| existing == contents)
        {
            return Ok(false);
        }
    }
    let parent = path
        .parent()
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "path has no parent"))?;
    fs::create_dir_all(parent)?;
    let prefix = path
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_else(|| "tmp".to_owned());
    let (temp_path, mut temp_file) = create_temp_file_in(parent, &prefix, mode)?;
    let result = (|| -> io::Result<()> {
        temp_file.write_all(contents)?;
        temp_file.flush()?;
        temp_file.sync_all()?;
        set_file_mode(&temp_file, mode)?;
        drop(temp_file);
        if refuse_symlink {
            if let Ok(meta) = fs::symlink_metadata(path) {
                if meta.file_type().is_symlink() || !meta.is_file() {
                    return Err(io::Error::new(
                        io::ErrorKind::InvalidInput,
                        format!("{} is not a regular file", path.display()),
                    ));
                }
            }
        }
        fs::rename(&temp_path, path)?;
        sync_dir(parent)?;
        Ok(())
    })();
    if result.is_err() {
        let _ = fs::remove_file(&temp_path);
    }
    result.map(|()| true)
}

/// Atomically writes `contents` to `path` with `mode`, refusing symlinks and
/// non-regular destination files. Returns `Ok(false)` when unchanged.
#[cfg(unix)]
pub fn atomic_write_if_changed(path: &Path, contents: &[u8], mode: u32) -> io::Result<bool> {
    atomic_write_inner(path, contents, mode, true)
}

/// Atomically writes `contents` to `path` with `mode`, refusing symlinks.
#[cfg(unix)]
pub fn atomic_write(path: &Path, contents: &[u8], mode: u32) -> io::Result<()> {
    atomic_write_if_changed(path, contents, mode).map(|_| ())
}

/// Atomically writes `contents` to `path` with `mode`, replacing any existing
/// symlink at `path` itself (never following it). Returns `Ok(false)` when
/// `path` is already a regular file with matching contents and mode.
#[cfg(unix)]
pub fn atomic_write_replace_if_changed(
    path: &Path,
    contents: &[u8],
    mode: u32,
) -> io::Result<bool> {
    atomic_write_inner(path, contents, mode, false)
}

/// Atomically writes `contents` to `path` with `mode`, replacing any existing symlink.
#[cfg(unix)]
pub fn atomic_write_replace(path: &Path, contents: &[u8], mode: u32) -> io::Result<()> {
    atomic_write_replace_if_changed(path, contents, mode).map(|_| ())
}

/// Advisory `flock(2)` guard that refuses symlinks.
#[cfg(unix)]
#[derive(Debug)]
pub struct FileLock {
    file: File,
}

#[cfg(unix)]
impl FileLock {
    pub fn acquire_exclusive(path: &Path, label: &str) -> Result<Self, String> {
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent).map_err(|err| format!("could not create lock dir: {err}"))?;
        }
        if fs::symlink_metadata(path).is_ok_and(|meta| meta.file_type().is_symlink()) {
            return Err(format!("{label} must not be a symlink"));
        }
        let file = OpenOptions::new()
            .create(true)
            .read(true)
            .write(true)
            .mode(0o600)
            .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
            .open(path)
            .map_err(|err| format!("could not open {label}: {err}"))?;
        loop {
            if unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX) } == 0 {
                return Ok(Self { file });
            }
            let err = io::Error::last_os_error();
            if err.kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(format!("could not lock {label}: {err}"));
        }
    }

    pub fn try_acquire_exclusive(path: &Path, label: &str) -> Result<Option<Self>, String> {
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent).map_err(|err| format!("could not create lock dir: {err}"))?;
        }
        if fs::symlink_metadata(path).is_ok_and(|meta| meta.file_type().is_symlink()) {
            return Err(format!("{label} must not be a symlink"));
        }
        let file = OpenOptions::new()
            .create(true)
            .read(true)
            .write(true)
            .mode(0o600)
            .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
            .open(path)
            .map_err(|err| format!("could not open {label}: {err}"))?;
        if unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
            let err = io::Error::last_os_error();
            if err.raw_os_error() == Some(libc::EWOULDBLOCK) {
                return Ok(None);
            }
            return Err(format!("could not lock {label}: {err}"));
        }
        Ok(Some(Self { file }))
    }

    /// Probes whether an existing lock file is exclusively locked without creating it.
    pub fn is_locked(path: &Path, label: &str) -> Result<bool, String> {
        let meta = match fs::symlink_metadata(path) {
            Ok(meta) => meta,
            Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(false),
            Err(err) => return Err(format!("could not stat {label}: {err}")),
        };
        if meta.file_type().is_symlink() {
            return Err(format!("{label} must not be a symlink"));
        }
        let file = match OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
            .open(path)
        {
            Ok(file) => file,
            Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(false),
            Err(err) => return Err(format!("could not open {label}: {err}")),
        };
        if unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_SH | libc::LOCK_NB) } != 0 {
            let err = io::Error::last_os_error();
            if err.raw_os_error() == Some(libc::EWOULDBLOCK) {
                return Ok(true);
            }
            return Err(format!("could not probe {label}: {err}"));
        }
        unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_UN) };
        Ok(false)
    }
}

#[cfg(unix)]
impl Drop for FileLock {
    fn drop(&mut self) {
        unsafe {
            libc::flock(self.file.as_raw_fd(), libc::LOCK_UN);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hex_encode_and_octal_unescape() {
        assert_eq!(hex_encode(&[0x00, 0x0f, 0xab, 0xff]), "000fabff");
        assert_eq!(unescape_octal("/mnt/plain"), "/mnt/plain");
        assert_eq!(unescape_octal("/mnt/a\\040b"), "/mnt/a b");
        assert_eq!(unescape_octal("/mnt/a\\134b"), "/mnt/a\\b");
        assert_eq!(unescape_octal("/mnt/\\134040"), "/mnt/\\040");
        assert_eq!(unescape_octal("/mnt/\\999"), "/mnt/\\999");
    }

    #[cfg(unix)]
    #[test]
    fn atomic_write_is_idempotent_and_refuses_symlinks() {
        use std::os::unix::fs::MetadataExt;

        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!(
            "rust-common-fs-util-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir_all(&dir).unwrap();
        let file = dir.join("state.json");

        assert!(atomic_write_if_changed(&file, b"one", 0o600).unwrap());
        let ino = fs::symlink_metadata(&file).unwrap().ino();
        assert!(!atomic_write_if_changed(&file, b"one", 0o600).unwrap());
        assert_eq!(fs::symlink_metadata(&file).unwrap().ino(), ino);
        assert!(atomic_write_if_changed(&file, b"two", 0o640).unwrap());
        assert_eq!(fs::symlink_metadata(&file).unwrap().permissions().mode() & 0o777, 0o640);

        let target = dir.join("outside.txt");
        fs::write(&target, b"keep").unwrap();
        let link = dir.join("link.txt");
        std::os::unix::fs::symlink(&target, &link).unwrap();
        assert!(atomic_write(&link, b"evil", 0o600).is_err());
        assert_eq!(fs::read(&target).unwrap(), b"keep");

        assert!(atomic_write_replace_if_changed(&link, b"replaced", 0o644).unwrap());
        assert!(!fs::symlink_metadata(&link).unwrap().file_type().is_symlink());
        assert_eq!(fs::read(&link).unwrap(), b"replaced");
        assert_eq!(fs::read(&target).unwrap(), b"keep");

        let _ = fs::remove_dir_all(dir);
    }

    #[cfg(unix)]
    #[test]
    fn file_lock_is_exclusive_probeable_and_refuses_symlinks() {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!(
            "rust-common-file-lock-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir_all(&dir).unwrap();
        let lock_path = dir.join("state.lock");

        let first = FileLock::try_acquire_exclusive(&lock_path, "test lock")
            .unwrap()
            .expect("first lock");
        assert!(FileLock::is_locked(&lock_path, "test lock").unwrap());
        assert!(FileLock::try_acquire_exclusive(&lock_path, "test lock")
            .unwrap()
            .is_none());
        assert_eq!(
            fs::symlink_metadata(&lock_path)
                .unwrap()
                .permissions()
                .mode()
                & 0o777,
            0o600
        );
        drop(first);
        assert!(!FileLock::is_locked(&lock_path, "test lock").unwrap());
        let again = FileLock::try_acquire_exclusive(&lock_path, "test lock")
            .unwrap()
            .expect("released lock");
        drop(again);

        let target = dir.join("outside.lock");
        fs::write(&target, b"keep").unwrap();
        let link = dir.join("link.lock");
        std::os::unix::fs::symlink(&target, &link).unwrap();
        let acquire_error = match FileLock::acquire_exclusive(&link, "test lock") {
            Ok(_) => panic!("a symlink lock must be refused"),
            Err(error) => error,
        };
        assert!(
            acquire_error.contains("must not be a symlink"),
            "{acquire_error}"
        );
        let try_error = match FileLock::try_acquire_exclusive(&link, "test lock") {
            Ok(_) => panic!("a symlink lock must be refused"),
            Err(error) => error,
        };
        assert!(try_error.contains("must not be a symlink"), "{try_error}");
        assert_eq!(fs::read(&target).unwrap(), b"keep");

        let _ = fs::remove_dir_all(dir);
    }
}
