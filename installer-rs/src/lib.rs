pub mod completions;
pub mod config;
pub mod daemon;
pub mod desktop;
pub mod github;
pub mod health;
pub mod installer;
pub mod ipc;
pub mod logging;
pub mod login_check;
pub mod manifest;
pub mod notify;
pub mod plasmoids;
pub mod self_update;
pub mod systemd;

#[allow(unused_imports)]
use serde as _;
use sha2::{Digest, Sha256};
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::unix::fs::OpenOptionsExt;
use std::os::unix::io::AsRawFd;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

pub const BUILD_VERSION: &str = env!("INSTALLER_BUILD_VERSION");
pub const BUILD_REVISION: &str = env!("INSTALLER_BUILD_REVISION");

static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ParsedUrl {
    pub scheme: String,
    pub has_userinfo: bool,
    pub host: String,
    pub port: Option<u16>,
    pub path: String,
    pub query: Option<String>,
    pub fragment: Option<String>,
}

impl ParsedUrl {
    pub fn parse(raw: &str) -> Option<Self> {
        if raw.is_empty() || raw.chars().any(|c| c.is_ascii_control() || c.is_ascii_whitespace()) {
            return None;
        }
        let (scheme_raw, rest) = raw.split_once("://")?;
        if scheme_raw.is_empty()
            || !scheme_raw
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'+' | b'-' | b'.'))
        {
            return None;
        }
        let scheme = scheme_raw.to_ascii_lowercase();
        let (without_fragment, fragment) = match rest.split_once('#') {
            Some((before, frag)) => (before, Some(frag.to_owned())),
            None => (rest, None),
        };
        let (without_query, query) = match without_fragment.split_once('?') {
            Some((before, q)) => (before, Some(q.to_owned())),
            None => (without_fragment, None),
        };
        let (authority, path) = match without_query.find('/') {
            Some(idx) => (&without_query[..idx], without_query[idx..].to_owned()),
            None => (without_query, String::new()),
        };
        if authority.is_empty() {
            return None;
        }
        let (has_userinfo, hostport) = match authority.rsplit_once('@') {
            Some((_info, hp)) => (true, hp),
            None => (false, authority),
        };
        let (host, port) = if let Some(stripped) = hostport.strip_prefix('[') {
            let close = stripped.find(']')?;
            let host = stripped[..close].to_ascii_lowercase();
            let tail = &stripped[close + 1..];
            let port = if tail.is_empty() {
                None
            } else {
                Some(tail.strip_prefix(':')?.parse::<u16>().ok()?)
            };
            (host, port)
        } else if let Some((h, p)) = hostport.rsplit_once(':') {
            if h.contains(':') {
                return None;
            }
            let port = if p.is_empty() { None } else { Some(p.parse::<u16>().ok()?) };
            (h.to_ascii_lowercase(), port)
        } else {
            (hostport.to_ascii_lowercase(), None)
        };
        if host.is_empty() {
            return None;
        }
        Some(Self { scheme, has_userinfo, host, port, path, query, fragment })
    }
}

pub fn is_full_revision(value: &str) -> bool {
    value.len() == 40 && value.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

pub fn is_sha256_hex(value: &str) -> bool {
    value.len() == 64 && value.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

pub fn hex_encode(bytes: &[u8]) -> String {
    const DIGITS: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        out.push(DIGITS[(b >> 4) as usize] as char);
        out.push(DIGITS[(b & 0x0f) as usize] as char);
    }
    out
}

pub fn sha256_hex(data: &[u8]) -> String {
    let mut hasher = Sha256::new();
    hasher.update(data);
    hex_encode(&hasher.finalize()[..])
}

pub fn sha256_file(path: &Path) -> io::Result<String> {
    let mut file = File::open(path)?;
    let mut hasher = Sha256::new();
    let mut buf = [0u8; 65536];
    loop {
        let read = file.read(&mut buf)?;
        if read == 0 {
            break;
        }
        hasher.update(&buf[..read]);
    }
    Ok(hex_encode(&hasher.finalize()[..]))
}

pub fn base64_encode(input: &[u8]) -> String {
    const TABLE: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(input.len().div_ceil(3) * 4);
    let mut i = 0;
    while i + 3 <= input.len() {
        let n = ((input[i] as u32) << 16) | ((input[i + 1] as u32) << 8) | (input[i + 2] as u32);
        out.push(TABLE[((n >> 18) & 0x3f) as usize] as char);
        out.push(TABLE[((n >> 12) & 0x3f) as usize] as char);
        out.push(TABLE[((n >> 6) & 0x3f) as usize] as char);
        out.push(TABLE[(n & 0x3f) as usize] as char);
        i += 3;
    }
    match input.len() - i {
        1 => {
            let n = (input[i] as u32) << 16;
            out.push(TABLE[((n >> 18) & 0x3f) as usize] as char);
            out.push(TABLE[((n >> 12) & 0x3f) as usize] as char);
            out.push_str("==");
        }
        2 => {
            let n = ((input[i] as u32) << 16) | ((input[i + 1] as u32) << 8);
            out.push(TABLE[((n >> 18) & 0x3f) as usize] as char);
            out.push(TABLE[((n >> 12) & 0x3f) as usize] as char);
            out.push(TABLE[((n >> 6) & 0x3f) as usize] as char);
            out.push('=');
        }
        _ => {}
    }
    out
}

pub fn base64_decode(input: &str) -> Result<Vec<u8>, String> {
    fn val(b: u8) -> Option<u8> {
        match b {
            b'A'..=b'Z' => Some(b - b'A'),
            b'a'..=b'z' => Some(b - b'a' + 26),
            b'0'..=b'9' => Some(b - b'0' + 52),
            b'+' => Some(62),
            b'/' => Some(63),
            _ => None,
        }
    }
    let cleaned: Vec<u8> = input.bytes().filter(|b| !b.is_ascii_whitespace()).collect();
    if cleaned.is_empty() {
        return Ok(Vec::new());
    }
    if !cleaned.len().is_multiple_of(4) {
        return Err("invalid base64 length".to_owned());
    }
    let mut out = Vec::with_capacity(cleaned.len() / 4 * 3);
    for (idx, chunk) in cleaned.chunks_exact(4).enumerate() {
        let is_last = idx + 1 == cleaned.len() / 4;
        let a = val(chunk[0]).ok_or_else(|| "invalid base64 byte".to_owned())?;
        let b = val(chunk[1]).ok_or_else(|| "invalid base64 byte".to_owned())?;
        match (chunk[2], chunk[3]) {
            (b'=', b'=') if is_last => out.push(((((a as u32) << 18) | ((b as u32) << 12)) >> 16) as u8),
            (c, b'=') if is_last => {
                let c = val(c).ok_or_else(|| "invalid base64 byte".to_owned())?;
                let n = ((a as u32) << 18) | ((b as u32) << 12) | ((c as u32) << 6);
                out.push((n >> 16) as u8);
                out.push((n >> 8) as u8);
            }
            (c, d) => {
                let c = val(c).ok_or_else(|| "invalid base64 byte".to_owned())?;
                let d = val(d).ok_or_else(|| "invalid base64 byte".to_owned())?;
                let n = ((a as u32) << 18) | ((b as u32) << 12) | ((c as u32) << 6) | (d as u32);
                out.push((n >> 16) as u8);
                out.push((n >> 8) as u8);
                out.push(n as u8);
            }
        }
    }
    Ok(out)
}

pub fn parse_unpadded_u64(value: &str) -> Option<u64> {
    if value.is_empty() || !value.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    if value.len() > 1 && value.starts_with('0') {
        return None;
    }
    value.parse::<u64>().ok()
}

pub fn parse_semver(value: &str) -> Option<(u64, u64, u64)> {
    let mut parts = value.split('.');
    let major = parse_unpadded_u64(parts.next()?)?;
    let minor = parse_unpadded_u64(parts.next()?)?;
    let patch = parse_unpadded_u64(parts.next()?)?;
    if parts.next().is_some() {
        return None;
    }
    Some((major, minor, patch))
}

pub fn parse_v00_sequence(value: &str) -> Option<u64> {
    parse_unpadded_u64(value.strip_prefix("v0.0.")?)
}

pub fn is_valid_env_name(name: &str) -> bool {
    let mut bytes = name.bytes();
    matches!(bytes.next(), Some(b'A'..=b'Z' | b'_'))
        && bytes.all(|b| matches!(b, b'A'..=b'Z' | b'0'..=b'9' | b'_'))
}

pub fn is_valid_desktop_env_name(name: &str) -> bool {
    let mut bytes = name.bytes();
    matches!(bytes.next(), Some(b'A'..=b'Z' | b'a'..=b'z' | b'_'))
        && bytes.all(|b| matches!(b, b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'_'))
}

pub fn is_valid_component_id(id: &str) -> bool {
    let mut bytes = id.bytes();
    matches!(bytes.next(), Some(b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9'))
        && bytes.all(|b| matches!(b, b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'_' | b'-'))
}

pub fn is_valid_repo(repo: &str) -> bool {
    let Some((owner, name)) = repo.split_once('/') else {
        return false;
    };
    !name.contains('/')
        && !owner.is_empty()
        && !name.is_empty()
        && !matches!(owner, "." | "..")
        && !matches!(name, "." | "..")
        && [owner, name].iter().all(|part| {
            part.bytes()
                .all(|b| matches!(b, b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'_' | b'.' | b'-'))
        })
}

pub fn now_epoch_secs() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs() as i64)
        .unwrap_or(0)
}

pub fn local_tz_offset_secs(epoch_secs: i64) -> i64 {
    let t = epoch_secs as libc::time_t;
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    let ptr = unsafe { libc::localtime_r(&t, &mut tm) };
    if ptr.is_null() { 0 } else { tm.tm_gmtoff as i64 }
}

pub fn format_timestamp_local(epoch_secs: i64) -> String {
    let t = epoch_secs as libc::time_t;
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    if unsafe { libc::localtime_r(&t, &mut tm) }.is_null() {
        return "1970-01-01T00:00:00+00:00".to_owned();
    }
    let offset = tm.tm_gmtoff as i64;
    let sign = if offset >= 0 { '+' } else { '-' };
    let abs = offset.unsigned_abs();
    format!(
        "{:04}-{:02}-{:02}T{:02}:{:02}:{:02}{}{:02}:{:02}",
        tm.tm_year + 1900,
        tm.tm_mon + 1,
        tm.tm_mday,
        tm.tm_hour,
        tm.tm_min,
        tm.tm_sec,
        sign,
        abs / 3600,
        (abs % 3600) / 60
    )
}

fn days_from_civil(year: i64, month: i64, day: i64) -> i64 {
    let y = year - if month <= 2 { 1 } else { 0 };
    let era = if y >= 0 { y } else { y - 399 } / 400;
    let yoe = y - era * 400;
    let m = month + if month > 2 { -3 } else { 9 };
    let doy = (153 * m + 2) / 5 + day - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    era * 146097 + doe - 719468
}

pub fn parse_iso_timestamp(input: &str, fallback_offset_secs: i64) -> Option<i64> {
    if input.len() < 19 {
        return None;
    }
    let bytes = input.as_bytes();
    if bytes[4] != b'-' || bytes[7] != b'-' || !matches!(bytes[10], b'T' | b' ') || bytes[13] != b':' || bytes[16] != b':' {
        return None;
    }
    let (year, month, day): (i64, i64, i64) = (input[0..4].parse().ok()?, input[5..7].parse().ok()?, input[8..10].parse().ok()?);
    let (hour, minute, second): (i64, i64, i64) = (input[11..13].parse().ok()?, input[14..16].parse().ok()?, input[17..19].parse().ok()?);
    if !(1..=12).contains(&month) || !(1..=31).contains(&day) || !(0..=23).contains(&hour) || !(0..=59).contains(&minute) || !(0..=60).contains(&second) {
        return None;
    }
    let mut rest = &input[19..];
    if let Some(after_dot) = rest.strip_prefix('.') {
        let digits = after_dot.bytes().take_while(|b| b.is_ascii_digit()).count();
        if digits == 0 {
            return None;
        }
        rest = &after_dot[digits..];
    }
    let offset_secs = if rest.is_empty() {
        fallback_offset_secs
    } else if rest == "Z" {
        0
    } else if rest.len() == 6 && matches!(rest.as_bytes()[0], b'+' | b'-') && rest.as_bytes()[3] == b':' {
        let sign = if rest.as_bytes()[0] == b'+' { 1_i64 } else { -1_i64 };
        let (oh, om): (i64, i64) = (rest[1..3].parse().ok()?, rest[4..6].parse().ok()?);
        if !(0..=23).contains(&oh) || !(0..=59).contains(&om) {
            return None;
        }
        sign * (oh * 3600 + om * 60)
    } else {
        return None;
    };
    Some(days_from_civil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second - offset_secs)
}

pub fn create_temp_file_in(dir: &Path, prefix: &str, mode: u32) -> io::Result<(PathBuf, File)> {
    fs::create_dir_all(dir)?;
    let pid = std::process::id();
    let nanos = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(0);
    for _ in 0..64 {
        let seq = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
        let candidate = dir.join(format!(".{prefix}.{pid}.{nanos}.{seq}"));
        match OpenOptions::new().write(true).read(true).create_new(true).mode(mode).custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC).open(&candidate) {
            Ok(file) => return Ok((candidate, file)),
            Err(err) if err.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(err) => return Err(err),
        }
    }
    Err(io::Error::new(io::ErrorKind::AlreadyExists, "could not allocate unique temporary file"))
}

pub fn sync_dir(dir: &Path) -> io::Result<()> {
    OpenOptions::new().read(true).custom_flags(libc::O_DIRECTORY).open(dir)?.sync_all()
}

pub fn set_mode(file: &File, mode: u32) -> io::Result<()> {
    if unsafe { libc::fchmod(file.as_raw_fd(), mode as libc::mode_t) } != 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

pub fn trim_process_heap() {
    #[cfg(all(target_os = "linux", target_env = "gnu"))]
    unsafe {
        libc::malloc_trim(0);
    }
}

pub fn atomic_write_if_changed(path: &Path, contents: &[u8], mode: u32) -> io::Result<bool> {
    use std::os::unix::fs::PermissionsExt;
    if let Ok(meta) = fs::symlink_metadata(path)
        && !meta.file_type().is_symlink()
        && meta.is_file()
        && (meta.permissions().mode() & 0o777) == (mode & 0o777)
        && fs::read(path).is_ok_and(|existing| existing == contents)
    {
        return Ok(false);
    }
    let parent = path.parent().ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "path has no parent"))?;
    fs::create_dir_all(parent)?;
    let prefix = path.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| "tmp".to_owned());
    let (temp_path, mut temp_file) = create_temp_file_in(parent, &prefix, mode)?;
    let result = (|| -> io::Result<()> {
        temp_file.write_all(contents)?;
        temp_file.flush()?;
        temp_file.sync_all()?;
        set_mode(&temp_file, mode)?;
        drop(temp_file);
        fs::rename(&temp_path, path)?;
        sync_dir(parent)?;
        Ok(())
    })();
    if result.is_err() {
        let _ = fs::remove_file(&temp_path);
    }
    result.map(|()| true)
}

pub fn atomic_write(path: &Path, contents: &[u8], mode: u32) -> io::Result<()> {
    atomic_write_if_changed(path, contents, mode).map(|_| ())
}

pub struct FileLock {
    file: File,
}

impl FileLock {
    pub fn acquire_exclusive(path: &Path, label: &str) -> Result<Self, String> {
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent).map_err(|e| format!("could not create lock dir: {e}"))?;
        }
        if fs::symlink_metadata(path).is_ok_and(|m| m.file_type().is_symlink()) {
            return Err(format!("{label} must not be a symlink"));
        }
        let file = OpenOptions::new().create(true).read(true).write(true).mode(0o600).custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC).open(path).map_err(|e| format!("could not open {label}: {e}"))?;
        if unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX) } != 0 {
            return Err(format!("could not lock {label}: {}", io::Error::last_os_error()));
        }
        Ok(Self { file })
    }

    pub fn try_acquire_exclusive(path: &Path, label: &str) -> Result<Option<Self>, String> {
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent).map_err(|e| format!("could not create lock dir: {e}"))?;
        }
        if fs::symlink_metadata(path).is_ok_and(|m| m.file_type().is_symlink()) {
            return Err(format!("{label} must not be a symlink"));
        }
        let file = OpenOptions::new().create(true).read(true).write(true).mode(0o600).custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC).open(path).map_err(|e| format!("could not open {label}: {e}"))?;
        if unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
            let err = io::Error::last_os_error();
            if err.raw_os_error() == Some(libc::EWOULDBLOCK) {
                return Ok(None);
            }
            return Err(format!("could not lock {label}: {err}"));
        }
        Ok(Some(Self { file }))
    }

    /// Probes whether an existing lock file is exclusively locked without creating it
    /// or taking an exclusive lock that would block a starting owner.
    pub fn is_locked(path: &Path, label: &str) -> Result<bool, String> {
        let meta = match fs::symlink_metadata(path) {
            Ok(m) => m,
            Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(false),
            Err(err) => return Err(format!("could not stat {label}: {err}")),
        };
        if meta.file_type().is_symlink() {
            return Err(format!("{label} must not be a symlink"));
        }
        let file = match OpenOptions::new().read(true).custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC).open(path) {
            Ok(f) => f,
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

impl Drop for FileLock {
    fn drop(&mut self) {
        unsafe { libc::flock(self.file.as_raw_fd(), libc::LOCK_UN); }
    }
}

pub fn which(program: &str) -> Option<PathBuf> {
    which_in(program, &std::env::var_os("PATH")?.to_string_lossy())
}

pub fn which_in(program: &str, path_env: &str) -> Option<PathBuf> {
    use std::os::unix::fs::PermissionsExt;
    if program.is_empty() {
        return None;
    }
    let candidate = Path::new(program);
    if program.contains('/') {
        let meta = fs::metadata(candidate).ok()?;
        return (meta.is_file() && (meta.permissions().mode() & 0o111) != 0).then(|| candidate.to_path_buf());
    }
    for dir in std::env::split_paths(path_env) {
        let full = dir.join(program);
        if let Ok(meta) = fs::metadata(&full) && meta.is_file() && (meta.permissions().mode() & 0o111) != 0 {
            return Some(full);
        }
    }
    None
}

pub fn default_apps_root_with(data_home: Option<&Path>, exe: Option<&Path>, cwd: Option<&Path>) -> Result<PathBuf, String> {
    if let Some(exe_path) = exe {
        for ancestor in exe_path.ancestors().skip(1) {
            if ancestor.join("release-components.json").is_file() {
                return Ok(ancestor.to_path_buf());
            }
        }
        if let Some(prefix) = exe_path.parent().and_then(Path::parent)
            && prefix != Path::new("/")
        {
            let prefix_payload = prefix.join("lib/commonui-installer");
            if prefix_payload.join("release-components.json").is_file() {
                return Ok(prefix_payload);
            }
        }
    }
    if let Some(dh) = data_home {
        let user_payload = dh.join("commonui-installer");
        if user_payload.join("release-components.json").is_file() {
            return Ok(user_payload);
        }
    }
    let system_payload = PathBuf::from("/usr/lib/commonui-installer");
    if system_payload.join("release-components.json").is_file() {
        return Ok(system_payload);
    }
    if let Some(cwd_path) = cwd {
        for ancestor in cwd_path.ancestors() {
            if ancestor.join("release-components.json").is_file() {
                return Ok(ancestor.to_path_buf());
            }
        }
    }
    Err("could not find release-components.json beside the installer or in XDG_DATA_HOME/commonui-installer".to_owned())
}

pub fn default_apps_root() -> Result<PathBuf, String> {
    let dh = config::xdg_data_home().ok();
    let exe = std::env::current_exe().ok();
    let cwd = std::env::current_dir().ok();
    default_apps_root_with(dh.as_deref(), exe.as_deref(), cwd.as_deref())
}

pub fn expanduser(raw: &str) -> PathBuf {
    if raw == "~" && let Some(home) = std::env::var_os("HOME") {
        return PathBuf::from(home);
    }
    if let Some(rest) = raw.strip_prefix("~/") && let Some(home) = std::env::var_os("HOME") {
        return PathBuf::from(home).join(rest);
    }
    PathBuf::from(raw)
}

pub fn canonical_lexical(path: &Path) -> PathBuf {
    if let Ok(resolved) = fs::canonicalize(path) {
        return resolved;
    }
    let mut existing = Vec::new();
    let mut current = path.to_path_buf();
    loop {
        if let Ok(resolved) = fs::canonicalize(&current) {
            let mut out = resolved;
            for part in existing.into_iter().rev() {
                out.push(part);
            }
            return out;
        }
        match (current.file_name().map(std::ffi::OsStr::to_os_string), current.parent()) {
            (Some(name), Some(parent)) => {
                existing.push(name);
                current = parent.to_path_buf();
            }
            _ => return path.to_path_buf(),
        }
    }
}
