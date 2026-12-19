use std::collections::BTreeMap;
use std::env;
use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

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
    let hostname = hostname.trim().trim_end_matches('.').to_ascii_lowercase();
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
        .unwrap_or(&hostname)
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
    let hostname = normalize_hostname(hostname)?;
    let path = settings_path()?;
    let settings = read_settings(&path)?;
    Ok(settings.get(&hostname).copied())
}

pub fn set(hostname: &str, volume: Option<u8>) -> Result<Option<u8>, String> {
    if volume.is_some_and(|volume| volume > 100) {
        return Err("site volume must be between 0 and 100".to_string());
    }

    let hostname = normalize_hostname(hostname)?;
    let path = settings_path()?;
    let _lock = crate::sync_guard::lock_sync_repo_for_path(&path)?;
    let mut settings = read_settings(&path)?;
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

    write_settings(&path, &settings)?;
    Ok(volume)
}

fn write_settings(path: &Path, settings: &BTreeMap<String, u8>) -> Result<(), String> {
    let parent = path
        .parent()
        .ok_or_else(|| "site volume settings path has no parent directory".to_string())?;
    fs::create_dir_all(parent)
        .map_err(|err| format!("could not create {}: {err}", parent.display()))?;

    let nonce = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_nanos();
    let name = path
        .file_name()
        .and_then(|name| name.to_str())
        .unwrap_or("site-volumes.json");
    let temporary_path = parent.join(format!("{name}.{}.{}.tmp", std::process::id(), nonce));
    let mut contents = serde_json::to_vec_pretty(settings)
        .map_err(|err| format!("could not encode site volume settings: {err}"))?;
    contents.push(b'\n');

    let result = (|| {
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temporary_path)?;
        file.write_all(&contents)?;
        file.sync_all()?;
        fs::rename(&temporary_path, path)
    })();

    if let Err(err) = result {
        let _ = fs::remove_file(&temporary_path);
        return Err(format!("could not write {}: {err}", path.display()));
    }
    Ok(())
}
