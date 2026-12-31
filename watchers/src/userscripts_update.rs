//! Refreshes the loopback server's host-local cache from the rolling release.

use ring::digest::{digest, SHA256};
use serde::Deserialize;
use std::collections::BTreeMap;
use std::env;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::fd::AsRawFd;
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::path::{Component, Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::thread;
use std::time::Duration;

const RELEASE_BASE_URL: &str =
    "https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest";
const RELEASE_BASE_URL_ENV: &str = "WATCHERS_USERSCRIPTS_RELEASE_URL";
const UPDATE_INTERVAL: Duration = Duration::from_secs(60);
const UPDATE_INTERVAL_ENV: &str = "WATCHERS_USERSCRIPTS_UPDATE_INTERVAL_MS";
const MANIFEST_NAME: &str = "userscripts-manifest.json";
const MANIFEST_SCHEMA_VERSION: u64 = 1;
const MAX_MANIFEST_BYTES: usize = 64 * 1024;
const MAX_SCRIPT_BYTES: usize = 2 * 1024 * 1024;

#[derive(Debug, Deserialize, PartialEq, Eq)]
struct ReleaseManifest {
    schema_version: u64,
    source_commit: String,
    assets: BTreeMap<String, String>,
}

pub fn cache_dir(home: &Path) -> PathBuf {
    env::var_os("XDG_CACHE_HOME")
        .map(PathBuf::from)
        .filter(|path| path.is_absolute())
        .unwrap_or_else(|| home.join(".cache"))
        .join("watchers/userscripts")
}

fn release_base_url() -> String {
    env::var(RELEASE_BASE_URL_ENV)
        .ok()
        .map(|value| value.trim().trim_end_matches('/').to_owned())
        .filter(|value| !value.is_empty())
        .unwrap_or_else(|| RELEASE_BASE_URL.to_owned())
}

fn update_interval() -> Duration {
    env::var(UPDATE_INTERVAL_ENV)
        .ok()
        .and_then(|value| value.trim().parse::<u64>().ok())
        .filter(|millis| *millis > 0)
        .map(Duration::from_millis)
        .unwrap_or(UPDATE_INTERVAL)
}

pub fn start(cache_root: PathBuf) -> io::Result<()> {
    let base_url = release_base_url();
    let interval = update_interval();
    thread::Builder::new()
        .name("watchers-userscripts-update".to_owned())
        .spawn(move || loop {
            if let Err(error) = sync_latest_at(&cache_root, &base_url) {
                eprintln!("watchers userscripts: latest bundle sync failed: {error}");
            }
            thread::sleep(interval);
        })
        .map_err(io::Error::other)?;
    Ok(())
}

fn sync_latest_at(cache_root: &Path, base_url: &str) -> Result<(), String> {
    fs::create_dir_all(cache_root)
        .map_err(|error| format!("could not create {}: {error}", cache_root.display()))?;
    let Some(_lock) = acquire_update_lock(cache_root)? else {
        return Ok(());
    };

    let current = current_snapshot(cache_root)?;
    let manifest_bytes = download(
        &format!("{}/{MANIFEST_NAME}", base_url.trim_end_matches('/')),
        MAX_MANIFEST_BYTES,
    )?;
    let manifest = parse_manifest(&manifest_bytes)?;
    if let Some((_, current_manifest)) = current.as_ref() {
        if current_manifest == &manifest {
            return Ok(());
        }
    }

    let snapshot_name = format!("{}-{}", manifest.source_commit, sha256_hex(&manifest_bytes));
    let releases_dir = cache_root.join("releases");
    fs::create_dir_all(&releases_dir)
        .map_err(|error| format!("could not create {}: {error}", releases_dir.display()))?;
    let mut staging = StagingDir::create(cache_root)?;

    for (name, expected_hash) in &manifest.assets {
        let contents = download(
            &format!("{}/{}", base_url.trim_end_matches('/'), name),
            MAX_SCRIPT_BYTES,
        )?;
        if !sha256_hex(&contents).eq_ignore_ascii_case(expected_hash) {
            return Err(format!("checksum mismatch for {name}"));
        }
        validate_script(name, &contents)?;
        write_new_file(&staging.path.join(name), &contents)?;
    }
    write_new_file(&staging.path.join(MANIFEST_NAME), &manifest_bytes)?;
    sync_directory(&staging.path)?;

    let snapshot = releases_dir.join(&snapshot_name);
    let snapshot_exists = fs::symlink_metadata(&snapshot).is_ok();
    let reusable = if snapshot_exists {
        match read_snapshot(&snapshot) {
            Ok((cached_bytes, cached_manifest)) => {
                cached_bytes == manifest_bytes
                    && cached_manifest == manifest
                    && validate_snapshot(&snapshot, &cached_manifest).is_ok()
            }
            Err(_) => false,
        }
    } else {
        false
    };
    if reusable {
        staging.remove()?;
    } else {
        if snapshot_exists {
            let _ = quarantine_damaged_cache_path(&snapshot)?;
        }
        fs::rename(&staging.path, &snapshot)
            .map_err(|error| format!("could not publish {}: {error}", snapshot.display()))?;
        staging.disarm();
        sync_directory(&releases_dir)?;
    }

    switch_current(cache_root, &snapshot_name)?;
    eprintln!(
        "watchers userscripts: updated local bundles from {}",
        manifest.source_commit
    );
    Ok(())
}

fn acquire_update_lock(cache_root: &Path) -> Result<Option<File>, String> {
    let lock = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .open(cache_root.join(".update.lock"))
        .map_err(|error| format!("could not open userscript update lock: {error}"))?;
    let result = unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) };
    if result == 0 {
        return Ok(Some(lock));
    }
    let error = io::Error::last_os_error();
    if error.raw_os_error() == Some(libc::EWOULDBLOCK) || error.raw_os_error() == Some(libc::EAGAIN)
    {
        return Ok(None);
    }
    Err(format!("could not lock userscript cache: {error}"))
}

fn current_snapshot(cache_root: &Path) -> Result<Option<(PathBuf, ReleaseManifest)>, String> {
    let current = cache_root.join("current");
    let metadata = match fs::symlink_metadata(&current) {
        Ok(metadata) => metadata,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(format!("could not inspect userscript cache: {error}")),
    };
    if !metadata.file_type().is_symlink() {
        return Ok(None);
    }
    let Ok(target) = fs::read_link(&current) else {
        return Ok(None);
    };
    let mut components = target.components();
    if !matches!(components.next(), Some(Component::Normal(name)) if name == "releases")
        || !matches!(components.next(), Some(Component::Normal(_)))
        || components.next().is_some()
    {
        return Ok(None);
    }
    let snapshot = cache_root.join(target);
    let Ok((_, manifest)) = read_snapshot(&snapshot) else {
        return Ok(None);
    };
    if validate_snapshot(&snapshot, &manifest).is_err() {
        return Ok(None);
    }
    Ok(Some((snapshot, manifest)))
}

fn read_snapshot(snapshot: &Path) -> Result<(Vec<u8>, ReleaseManifest), String> {
    let metadata = fs::symlink_metadata(snapshot)
        .map_err(|error| format!("could not inspect userscript snapshot: {error}"))?;
    if !metadata.is_dir() {
        return Err(format!(
            "userscript snapshot {} is not a directory",
            snapshot.display()
        ));
    }
    let bytes = read_regular_file(&snapshot.join(MANIFEST_NAME), MAX_MANIFEST_BYTES)?;
    let manifest = parse_manifest(&bytes)?;
    Ok((bytes, manifest))
}

fn validate_snapshot(snapshot: &Path, manifest: &ReleaseManifest) -> Result<(), String> {
    for (name, expected_hash) in &manifest.assets {
        let contents = read_regular_file(&snapshot.join(name), MAX_SCRIPT_BYTES)?;
        if !sha256_hex(&contents).eq_ignore_ascii_case(expected_hash) {
            return Err(format!("cached checksum mismatch for {name}"));
        }
        validate_script(name, &contents)?;
    }
    Ok(())
}

fn parse_manifest(bytes: &[u8]) -> Result<ReleaseManifest, String> {
    if bytes.len() > MAX_MANIFEST_BYTES {
        return Err("userscript release manifest is too large".to_owned());
    }
    let manifest: ReleaseManifest = serde_json::from_slice(bytes)
        .map_err(|error| format!("invalid userscript release manifest: {error}"))?;
    if manifest.schema_version != MANIFEST_SCHEMA_VERSION {
        return Err(format!(
            "unsupported userscript release manifest schema {}",
            manifest.schema_version
        ));
    }
    if !matches!(manifest.source_commit.len(), 40 | 64)
        || !manifest
            .source_commit
            .bytes()
            .all(|byte| byte.is_ascii_hexdigit())
    {
        return Err("userscript release manifest has an invalid source commit".to_owned());
    }
    if manifest.assets.is_empty()
        || manifest
            .assets
            .iter()
            .any(|(name, hash)| !is_script_asset_name(name) || !is_sha256(hash))
    {
        return Err("userscript release manifest has an invalid asset list".to_owned());
    }
    Ok(manifest)
}

fn is_script_asset_name(name: &str) -> bool {
    let Some(stem) = name.strip_suffix(".user.js") else {
        return false;
    };
    stem.as_bytes()
        .first()
        .is_some_and(u8::is_ascii_alphanumeric)
        && stem
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'-' | b'_' | b'.'))
}

fn validate_script(name: &str, contents: &[u8]) -> Result<(), String> {
    let text = std::str::from_utf8(contents)
        .map_err(|_| format!("downloaded userscript {name} is not UTF-8"))?;
    if !text.starts_with("// ==UserScript==") || !text.contains("// ==/UserScript==") {
        return Err(format!("downloaded file {name} is not a userscript"));
    }
    Ok(())
}

fn download(url: &str, max_bytes: usize) -> Result<Vec<u8>, String> {
    let limit = max_bytes.to_string();
    let output = Command::new("curl")
        .args([
            "-q",
            "--fail",
            "--silent",
            "--show-error",
            "--location",
            "--connect-timeout",
            "5",
            "--max-time",
            "30",
            "--max-filesize",
            &limit,
            "--proto",
            "=https,http",
            "--proto-redir",
            "=https",
            "--header",
            "Cache-Control: no-cache",
            "--output",
            "-",
            url,
        ])
        .output()
        .map_err(|error| format!("could not run curl for userscript update: {error}"))?;
    if !output.status.success() {
        let details = String::from_utf8_lossy(&output.stderr).trim().to_owned();
        return Err(format!(
            "download failed for {url}: {}",
            if details.is_empty() {
                output.status.to_string()
            } else {
                details
            }
        ));
    }
    if output.stdout.len() > max_bytes {
        return Err(format!("download exceeded the size limit for {url}"));
    }
    Ok(output.stdout)
}

fn write_new_file(path: &Path, contents: &[u8]) -> Result<(), String> {
    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(0o644)
        .open(path)
        .map_err(|error| format!("could not create {}: {error}", path.display()))?;
    file.write_all(contents)
        .map_err(|error| format!("could not write {}: {error}", path.display()))?;
    file.sync_all()
        .map_err(|error| format!("could not sync {}: {error}", path.display()))
}

fn read_regular_file(path: &Path, max_bytes: usize) -> Result<Vec<u8>, String> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)
        .map_err(|error| format!("could not open {}: {error}", path.display()))?;
    if !file
        .metadata()
        .map_err(|error| format!("could not inspect {}: {error}", path.display()))?
        .is_file()
    {
        return Err(format!("{} is not a regular file", path.display()));
    }
    let mut contents = Vec::new();
    file.take(max_bytes as u64 + 1)
        .read_to_end(&mut contents)
        .map_err(|error| format!("could not read {}: {error}", path.display()))?;
    if contents.len() > max_bytes {
        return Err(format!("{} exceeds the size limit", path.display()));
    }
    Ok(contents)
}

fn switch_current(cache_root: &Path, snapshot_name: &str) -> Result<(), String> {
    let current = cache_root.join("current");
    match fs::symlink_metadata(&current) {
        Ok(metadata) if metadata.file_type().is_symlink() => {}
        Ok(_) => {
            let _ = quarantine_damaged_cache_path(&current)?;
        }
        Err(error) if error.kind() == io::ErrorKind::NotFound => {}
        Err(error) => {
            return Err(format!(
                "could not inspect userscript cache pointer {}: {error}",
                current.display()
            ));
        }
    }

    static NEXT_LINK: AtomicUsize = AtomicUsize::new(0);
    let temporary = cache_root.join(format!(
        ".current-{}-{}",
        std::process::id(),
        NEXT_LINK.fetch_add(1, Ordering::Relaxed)
    ));
    let relative_snapshot = Path::new("releases").join(snapshot_name);
    std::os::unix::fs::symlink(&relative_snapshot, &temporary)
        .map_err(|error| format!("could not create userscript cache pointer: {error}"))?;
    if let Err(error) = fs::rename(&temporary, &current) {
        let _ = fs::remove_file(&temporary);
        return Err(format!(
            "could not publish userscript cache pointer: {error}"
        ));
    }
    sync_directory(cache_root)
}

fn sync_directory(path: &Path) -> Result<(), String> {
    File::open(path)
        .and_then(|directory| directory.sync_all())
        .map_err(|error| format!("could not sync directory {}: {error}", path.display()))
}

fn quarantine_damaged_cache_path(path: &Path) -> Result<Option<PathBuf>, String> {
    match fs::symlink_metadata(path) {
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => {
            return Err(format!(
                "could not inspect damaged userscript cache path {}: {error}",
                path.display()
            ));
        }
        Ok(_) => {}
    }
    let parent = path
        .parent()
        .ok_or_else(|| format!("userscript cache path has no parent: {}", path.display()))?;
    let name = path
        .file_name()
        .and_then(|value| value.to_str())
        .filter(|value| !value.is_empty())
        .unwrap_or("cache-entry");
    let pid = std::process::id();
    let nanos = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|duration| duration.as_nanos())
        .unwrap_or(0);
    static REPAIR_SEQUENCE: AtomicUsize = AtomicUsize::new(0);
    for _ in 0..64 {
        let seq = REPAIR_SEQUENCE.fetch_add(1, Ordering::Relaxed);
        let candidate = parent.join(format!(".{name}.damaged-{pid}-{nanos}-{seq}"));
        if fs::symlink_metadata(&candidate).is_ok() {
            continue;
        }
        match fs::rename(path, &candidate) {
            Ok(()) => {
                let _ = sync_directory(parent);
                return Ok(Some(candidate));
            }
            Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(error) => {
                return Err(format!(
                    "could not quarantine damaged userscript cache path {}: {error}",
                    path.display()
                ));
            }
        }
    }
    Err(format!(
        "could not allocate a quarantine path for {}",
        path.display()
    ))
}

fn is_sha256(value: &str) -> bool {
    value.len() == 64 && value.bytes().all(|byte| byte.is_ascii_hexdigit())
}

fn sha256_hex(bytes: &[u8]) -> String {
    digest(&SHA256, bytes)
        .as_ref()
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect()
}

struct StagingDir {
    path: PathBuf,
    armed: bool,
}

impl StagingDir {
    fn create(cache_root: &Path) -> Result<Self, String> {
        static NEXT_DIR: AtomicUsize = AtomicUsize::new(0);
        let path = cache_root.join(format!(
            ".staging-{}-{}",
            std::process::id(),
            NEXT_DIR.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&path)
            .map_err(|error| format!("could not create userscript staging directory: {error}"))?;
        fs::set_permissions(&path, fs::Permissions::from_mode(0o755))
            .map_err(|error| format!("could not set staging directory permissions: {error}"))?;
        Ok(Self { path, armed: true })
    }

    fn remove(mut self) -> Result<(), String> {
        fs::remove_dir_all(&self.path)
            .map_err(|error| format!("could not remove temporary userscript directory: {error}"))?;
        self.armed = false;
        Ok(())
    }

    fn disarm(&mut self) {
        self.armed = false;
    }
}

impl Drop for StagingDir {
    fn drop(&mut self) {
        if self.armed {
            let _ = fs::remove_dir_all(&self.path);
        }
    }
}

#[cfg(test)]
pub(super) fn sync_latest_from(cache_root: &Path, base_url: &str) -> Result<(), String> {
    sync_latest_at(cache_root, base_url)
}

#[cfg(test)]
pub(super) fn test_manifest(source_commit: &str, assets: &[(String, Vec<u8>)]) -> Vec<u8> {
    let assets = assets
        .iter()
        .map(|(name, contents)| (name.clone(), sha256_hex(contents)))
        .collect::<BTreeMap<_, _>>();
    serde_json::to_vec(&serde_json::json!({
        "schema_version": MANIFEST_SCHEMA_VERSION,
        "source_commit": source_commit,
        "assets": assets,
    }))
    .unwrap()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::sync::atomic::{AtomicUsize, Ordering};

    struct TestDir(PathBuf);

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn refuses_future_or_corrupt_manifests_without_replacing_current_cache() {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        let root = env::temp_dir().join(format!(
            "watchers-userscript-update-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&root).unwrap();
        let _cleanup = TestDir(root.clone());
        let manifest = serde_json::json!({
            "schema_version": MANIFEST_SCHEMA_VERSION + 1,
            "source_commit": "a".repeat(40),
            "assets": {},
        });
        let bytes = serde_json::to_vec(&manifest).unwrap();
        assert!(parse_manifest(&bytes).unwrap_err().contains("unsupported"));
        assert!(parse_manifest(br#"{"schema_version":true}"#).is_err());
        assert!(current_snapshot(&root).unwrap().is_none());
    }

    #[test]
    fn replaces_a_non_symlink_current_pointer_and_tolerates_a_broken_target() {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        let root = env::temp_dir().join(format!(
            "watchers-userscript-pointer-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir_all(root.join("releases/snap")).unwrap();
        let _cleanup = TestDir(root.clone());
        let current = root.join("current");
        fs::create_dir(&current).unwrap();
        fs::write(current.join("junk"), b"not a snapshot").unwrap();
        assert!(current_snapshot(&root).unwrap().is_none());

        switch_current(&root, "snap").unwrap();
        assert!(fs::symlink_metadata(&current).unwrap().file_type().is_symlink());
        assert_eq!(fs::read_link(&current).unwrap(), Path::new("releases/snap"));
        assert!(
            fs::read_dir(&root).unwrap().flatten().any(|entry| {
                entry
                    .file_name()
                    .to_string_lossy()
                    .contains(".current.damaged-")
            })
        );
        // A valid-shaped pointer to a snapshot without a manifest is unusable,
        // not fatal, so the next sync can publish a replacement.
        assert!(current_snapshot(&root).unwrap().is_none());
    }

    #[test]
    fn release_manifest_accepts_dynamic_script_names_and_rejects_paths() {
        let assets = vec![
            (
                "first.user.js".to_owned(),
                b"// ==UserScript==\n// ==/UserScript==\n".to_vec(),
            ),
            (
                "future-tool.user.js".to_owned(),
                b"// ==UserScript==\n// ==/UserScript==\n".to_vec(),
            ),
        ];
        let bytes = test_manifest(&"a".repeat(40), &assets);
        assert_eq!(parse_manifest(&bytes).unwrap().assets.len(), 2);

        for name in [
            "../outside.user.js",
            "nested/tool.user.js",
            "not-a-script.js",
        ] {
            let invalid = test_manifest(&"b".repeat(40), &[(name.to_owned(), assets[0].1.clone())]);
            assert!(parse_manifest(&invalid).is_err(), "{name}");
        }
        assert!(parse_manifest(&test_manifest(&"c".repeat(40), &[])).is_err());
    }
}
