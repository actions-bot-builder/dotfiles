use crate::{
    FileLock, atomic_write, canonical_lexical, expanduser, is_valid_env_name, set_mode, which,
};
use serde_json::{Map, Value, json};
use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::fs;
use std::io::Write;
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::os::unix::io::AsRawFd;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

pub const DEFAULT_REPO: &str = "actions-bot-builder/dotfiles";
pub const PRIVATE_REPO_VARIABLE: &str = "DOTFILES_PRIVATE_REPO";
pub const SYNC_REPO_VARIABLE: &str = "DOTFILES_SYNC_REPO";
pub const ZETTELKASTEN_DIRECTORY_VARIABLE: &str = "ZETTELKASTEN_DIR";
pub const PATH_VARIABLES: [&str; 3] = [
    PRIVATE_REPO_VARIABLE,
    SYNC_REPO_VARIABLE,
    ZETTELKASTEN_DIRECTORY_VARIABLE,
];
pub const CONFIG_DIRECTORY: &str = "commonui-apps-launcher";
pub const CONFIG_FILENAME: &str = "config.json";
pub const INSTALLED_FILENAME: &str = "installed.json";
pub const LOGIN_UPDATE_CHECK_FIELD: &str = "check_updates_after_login";
pub const LOGIN_UPDATE_STATE_FILENAME: &str = "login-update-check.json";
pub const CONFIG_DATA_REVISION: i64 = 2;
pub const SUDO_SECRET_SCHEMA: [&str; 2] = ["x-commonui-installer", "sudo"];
pub const SUDO_SECRET_LABEL: &str = "CommonUI installer sudo password";

pub fn xdg_data_home_from(env: &HashMap<String, String>, home: &Path) -> Result<PathBuf, String> {
    if let Some(raw) = env.get("XDG_DATA_HOME").map(|s| s.trim()).filter(|s| !s.is_empty()) {
        let path = expanduser(raw);
        if !path.is_absolute() {
            return Err("XDG_DATA_HOME must be an absolute path".to_owned());
        }
        return Ok(path);
    }
    Ok(home.join(".local/share"))
}

pub fn xdg_data_home() -> Result<PathBuf, String> {
    let env: HashMap<String, String> = std::env::vars().collect();
    let home = PathBuf::from(env.get("HOME").cloned().unwrap_or_else(|| "/".to_owned()));
    xdg_data_home_from(&env, &home)
}

pub fn xdg_config_home_from(env: &HashMap<String, String>, home: &Path) -> Result<PathBuf, String> {
    if let Some(raw) = env.get("XDG_CONFIG_HOME").map(|s| s.trim()).filter(|s| !s.is_empty()) {
        let path = expanduser(raw);
        if !path.is_absolute() {
            return Err("XDG_CONFIG_HOME must be an absolute path".to_owned());
        }
        return Ok(path);
    }
    Ok(home.join(".config"))
}

pub fn xdg_config_home() -> Result<PathBuf, String> {
    let env: HashMap<String, String> = std::env::vars().collect();
    let home = PathBuf::from(env.get("HOME").cloned().unwrap_or_else(|| "/".to_owned()));
    xdg_config_home_from(&env, &home)
}

pub fn xdg_cache_home_from(env: &HashMap<String, String>, home: &Path) -> Result<PathBuf, String> {
    if let Some(raw) = env.get("XDG_CACHE_HOME").map(|s| s.trim()).filter(|s| !s.is_empty()) {
        let path = expanduser(raw);
        if !path.is_absolute() {
            return Err("XDG_CACHE_HOME must be an absolute path".to_owned());
        }
        return Ok(path);
    }
    Ok(home.join(".cache"))
}

pub fn xdg_cache_home() -> Result<PathBuf, String> {
    let env: HashMap<String, String> = std::env::vars().collect();
    let home = PathBuf::from(env.get("HOME").cloned().unwrap_or_else(|| "/".to_owned()));
    xdg_cache_home_from(&env, &home)
}

pub fn config_path(data_home: &Path) -> PathBuf {
    data_home.join(CONFIG_DIRECTORY).join(CONFIG_FILENAME)
}

pub fn installed_state_path(data_home: &Path) -> PathBuf {
    data_home.join(CONFIG_DIRECTORY).join(INSTALLED_FILENAME)
}

pub fn login_update_state_path(data_home: &Path) -> PathBuf {
    data_home.join(CONFIG_DIRECTORY).join(LOGIN_UPDATE_STATE_FILENAME)
}

fn validate_repo_path(value: &str, variable: &str) -> Result<String, String> {
    let raw = value.trim();
    if raw.is_empty() {
        return Ok(String::new());
    }
    if raw.chars().any(|c| matches!(c, '\n' | '\r' | '\0')) {
        return Err(format!("{variable} cannot contain line breaks or NUL characters"));
    }
    if raw.ends_with("/.env") || raw == ".env" {
        return Err(format!("enter the {variable} repository directory, not its .env file"));
    }
    let path = expanduser(raw);
    if !path.is_absolute() {
        return Err(format!("{variable} must be an absolute repository path"));
    }
    Ok(canonical_lexical(&path).to_string_lossy().into_owned())
}

pub fn validate_private_repo_path(value: &str) -> Result<String, String> {
    let path = validate_repo_path(value, PRIVATE_REPO_VARIABLE)?;
    if !path.is_empty()
        && Path::new(&path).file_name().and_then(|n| n.to_str()) == Some("dotfiles-sync")
    {
        return Err("DOTFILES_PRIVATE_REPO must not point to dotfiles-sync".to_owned());
    }
    Ok(path)
}

pub fn validate_sync_repo_path(value: &str) -> Result<String, String> {
    validate_repo_path(value, SYNC_REPO_VARIABLE)
}

pub fn validate_zettelkasten_dir(value: &str) -> Result<String, String> {
    validate_repo_path(value, ZETTELKASTEN_DIRECTORY_VARIABLE)
}

pub fn validate_paths(
    private_repo: &str,
    sync_repo: &str,
    zettelkasten_dir: &str,
) -> Result<(String, String, String), String> {
    let private_path = validate_private_repo_path(private_repo)?;
    let sync_path = validate_sync_repo_path(sync_repo)?;
    let notes_path = validate_zettelkasten_dir(zettelkasten_dir)?;
    if !private_path.is_empty()
        && !sync_path.is_empty()
        && canonical_lexical(Path::new(&private_path)) == canonical_lexical(Path::new(&sync_path))
    {
        return Err("DOTFILES_PRIVATE_REPO and DOTFILES_SYNC_REPO must be different paths".to_owned());
    }
    Ok((private_path, sync_path, notes_path))
}

pub fn private_checkout_roots(value: &str) -> Vec<PathBuf> {
    if value.trim().is_empty() {
        return Vec::new();
    }
    let Ok(repo) = validate_private_repo_path(value) else {
        return Vec::new();
    };
    let repo_path = PathBuf::from(repo);
    let mut roots = Vec::new();
    for candidate in [repo_path.clone(), repo_path.join("apps")] {
        if candidate.is_dir()
            && let Ok(resolved) = fs::canonicalize(&candidate)
        {
            roots.push(resolved);
        }
    }
    roots
}

pub fn data_revision(document: &Map<String, Value>, key: &str) -> i64 {
    let Some(value) = document.get(key) else {
        return 0;
    };
    if let Some(n) = value.as_i64()
        && n >= 0
    {
        return n;
    }
    i64::MAX
}

fn read_config_object(path: &Path) -> Result<Map<String, Value>, String> {
    let meta = match fs::symlink_metadata(path) {
        Ok(m) => m,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => return Ok(Map::new()),
        Err(_) => return Err("launcher config is unreadable or invalid".to_owned()),
    };
    if meta.file_type().is_symlink() || !meta.is_file() {
        return Err("launcher config must be a regular file".to_owned());
    }
    let text = fs::read_to_string(path)
        .map_err(|_| "launcher config is unreadable or invalid".to_owned())?;
    let parsed: Value = serde_json::from_str(&text)
        .map_err(|_| "launcher config is unreadable or invalid".to_owned())?;
    match parsed {
        Value::Object(map) => Ok(map),
        _ => Err("launcher config must contain an object".to_owned()),
    }
}

pub fn load_config_fields(path: &Path) -> Result<BTreeMap<String, String>, String> {
    let payload = read_config_object(path)?;
    let mut out = BTreeMap::new();
    for name in PATH_VARIABLES {
        match payload.get(name) {
            None => {
                out.insert(name.to_owned(), String::new());
            }
            Some(Value::String(s)) => {
                out.insert(name.to_owned(), s.clone());
            }
            Some(_) => return Err("launcher config has an invalid repository path".to_owned()),
        }
    }
    Ok(out)
}

pub fn load_config_login_update_check(path: &Path) -> Result<bool, String> {
    let payload = read_config_object(path)?;
    match payload.get(LOGIN_UPDATE_CHECK_FIELD) {
        None => Ok(false),
        Some(Value::Bool(v)) => Ok(*v),
        Some(_) => Err("launcher config has an invalid login update check setting".to_owned()),
    }
}

pub fn load_config(path: &Path) -> Result<BTreeMap<String, String>, String> {
    let fields = load_config_fields(path)?;
    let (private_repo, sync_repo, notes_dir) = validate_paths(
        fields.get(PRIVATE_REPO_VARIABLE).map(String::as_str).unwrap_or(""),
        fields.get(SYNC_REPO_VARIABLE).map(String::as_str).unwrap_or(""),
        fields
            .get(ZETTELKASTEN_DIRECTORY_VARIABLE)
            .map(String::as_str)
            .unwrap_or(""),
    )?;
    let mut out = BTreeMap::new();
    out.insert(PRIVATE_REPO_VARIABLE.to_owned(), private_repo);
    out.insert(SYNC_REPO_VARIABLE.to_owned(), sync_repo);
    out.insert(ZETTELKASTEN_DIRECTORY_VARIABLE.to_owned(), notes_dir);
    Ok(out)
}

fn write_config_locked<F>(path: &Path, updater: F) -> Result<(), String>
where
    F: FnOnce(&mut Map<String, Value>) -> Result<(), String>,
{
    let parent = path
        .parent()
        .ok_or_else(|| "launcher config path has no parent".to_owned())?;
    fs::create_dir_all(parent).map_err(|e| format!("could not create config dir: {e}"))?;
    let _ = fs::set_permissions(parent, fs::Permissions::from_mode(0o700));
    let lock_path = path.with_file_name(format!(
        "{}.lock",
        path.file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_else(|| "config.json".to_owned())
    ));
    let _lock = FileLock::acquire_exclusive(&lock_path, "launcher config lock")?;
    let mut current = read_config_object(path)?;
    if data_revision(&current, "data_revision") > CONFIG_DATA_REVISION {
        return Err("launcher config has a newer data revision".to_owned());
    }
    updater(&mut current)?;
    let mut serialized = serde_json::to_string_pretty(&Value::Object(current))
        .map_err(|e| format!("could not serialize launcher config: {e}"))?;
    serialized.push('\n');
    atomic_write(path, serialized.as_bytes(), 0o600)
        .map_err(|e| format!("could not write launcher config: {e}"))?;
    Ok(())
}

pub fn save_config(
    path: &Path,
    private_repo: &str,
    sync_repo: &str,
    zettelkasten_dir: &str,
    check_updates_after_login: Option<bool>,
) -> Result<(), String> {
    let (private_repo, sync_repo, zettelkasten_dir) =
        validate_paths(private_repo, sync_repo, zettelkasten_dir)?;
    write_config_locked(path, |current| {
        let setting = match check_updates_after_login {
            Some(v) => v,
            None => match current.get(LOGIN_UPDATE_CHECK_FIELD) {
                None => false,
                Some(Value::Bool(v)) => *v,
                Some(_) => {
                    return Err(
                        "launcher config has an invalid login update check setting".to_owned(),
                    );
                }
            },
        };
        current.insert("data_revision".to_owned(), json!(CONFIG_DATA_REVISION));
        current.insert(PRIVATE_REPO_VARIABLE.to_owned(), json!(private_repo));
        current.insert(SYNC_REPO_VARIABLE.to_owned(), json!(sync_repo));
        current.insert(ZETTELKASTEN_DIRECTORY_VARIABLE.to_owned(), json!(zettelkasten_dir));
        current.insert(LOGIN_UPDATE_CHECK_FIELD.to_owned(), json!(setting));
        Ok(())
    })
}

pub fn save_login_update_check(path: &Path, enabled: bool) -> Result<(), String> {
    write_config_locked(path, |current| {
        current.insert("data_revision".to_owned(), json!(CONFIG_DATA_REVISION));
        current.insert(LOGIN_UPDATE_CHECK_FIELD.to_owned(), json!(enabled));
        Ok(())
    })
}

pub fn read_versioned_registry(
    path: &Path,
    field: &str,
) -> (Map<String, Value>, Option<Value>, bool) {
    let meta = match fs::symlink_metadata(path) {
        Ok(m) => m,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => {
            return (Map::new(), None, true);
        }
        Err(_) => return (Map::new(), None, false),
    };
    if meta.file_type().is_symlink() || !meta.is_file() {
        return (Map::new(), None, false);
    }
    let Ok(text) = fs::read_to_string(path) else {
        return (Map::new(), None, false);
    };
    let Ok(Value::Object(doc)) = serde_json::from_str::<Value>(&text) else {
        return (Map::new(), None, false);
    };
    let writable = data_revision(&doc, "schema_version") <= 1;
    let value = doc.get(field).cloned();
    (doc, value, writable)
}

fn json_same_kind(a: &Value, b: &Value) -> bool {
    matches!(
        (a, b),
        (Value::Null, Value::Null)
            | (Value::Bool(_), Value::Bool(_))
            | (Value::Number(_), Value::Number(_))
            | (Value::String(_), Value::String(_))
            | (Value::Array(_), Value::Array(_))
            | (Value::Object(_), Value::Object(_))
    )
}

pub fn write_versioned_registry(path: &Path, field: &str, value: Value, mode: u32) -> bool {
    let Some(parent) = path.parent() else {
        return false;
    };
    if fs::create_dir_all(parent).is_err() {
        return false;
    }
    let lock_path = path.with_file_name(format!(
        "{}.lock",
        path.file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_else(|| "registry.json".to_owned())
    ));
    let Ok(_lock) = FileLock::acquire_exclusive(&lock_path, "registry lock") else {
        return false;
    };
    let (doc, current, writable) = read_versioned_registry(path, field);
    if !writable {
        return false;
    }
    if let Some(cur) = &current
        && !json_same_kind(cur, &value)
    {
        return false;
    }
    let merged_value = match (current, value) {
        (Some(Value::Object(mut cur_map)), Value::Object(new_map)) => {
            for (k, v) in new_map {
                cur_map.insert(k, v);
            }
            Value::Object(cur_map)
        }
        (_, val) => val,
    };
    let mut updated = doc.clone();
    updated.insert("schema_version".to_owned(), json!(1));
    updated.insert(field.to_owned(), merged_value);
    if updated == doc {
        return true;
    }
    let Ok(mut serialized) = serde_json::to_string_pretty(&Value::Object(updated)) else {
        return false;
    };
    serialized.push('\n');
    atomic_write(path, serialized.as_bytes(), mode).is_ok()
}

fn parse_dotenv_value(raw: &str) -> Option<bool> {
    let value = raw.trim();
    if value.is_empty() {
        return Some(false);
    }
    let first = value.as_bytes()[0];
    if first == b'\'' || first == b'"' {
        let quote = first as char;
        let mut escaped = false;
        let mut closing = None;
        for (idx, ch) in value.char_indices().skip(1) {
            if quote == '"' && escaped {
                escaped = false;
                continue;
            }
            if quote == '"' && ch == '\\' {
                escaped = true;
                continue;
            }
            if ch == quote {
                closing = Some(idx);
                break;
            }
        }
        let close_idx = closing?;
        let trailing = value[close_idx + 1..].trim();
        if !trailing.is_empty() && !trailing.starts_with('#') {
            return None;
        }
        return Some(!value[1..close_idx].trim().is_empty());
    }
    if value.starts_with('#') {
        return Some(false);
    }
    let mut uncommented = value;
    let bytes = value.as_bytes();
    for i in 1..bytes.len() {
        if bytes[i] == b'#' && bytes[i - 1].is_ascii_whitespace() {
            uncommented = &value[..i];
            break;
        }
    }
    Some(!uncommented.trim().is_empty())
}

pub fn parse_dotenv_presence(contents: &str) -> BTreeMap<String, bool> {
    let mut result = BTreeMap::new();
    for raw_line in contents.lines() {
        let mut line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        if let Some(rest) = line.strip_prefix("export ") {
            line = rest.trim();
        }
        let Some((key_raw, val_raw)) = line.split_once('=') else {
            continue;
        };
        let key = key_raw.trim();
        if !is_valid_env_name(key) {
            continue;
        }
        if let Some(present) = parse_dotenv_value(val_raw) {
            result.insert(key.to_owned(), present);
        }
    }
    result
}

pub fn dotenv_presence(path: Option<&Path>) -> BTreeMap<String, bool> {
    let Some(path) = path else {
        return BTreeMap::new();
    };
    let Ok(meta) = fs::symlink_metadata(path) else {
        return BTreeMap::new();
    };
    if meta.file_type().is_symlink() || !meta.is_file() {
        return BTreeMap::new();
    }
    let Ok(text) = fs::read_to_string(path) else {
        return BTreeMap::new();
    };
    parse_dotenv_presence(&text)
}

pub fn environment_presence(
    environ: &HashMap<String, String>,
    dotenv_path: Option<&Path>,
) -> BTreeMap<String, bool> {
    let mut result = dotenv_presence(dotenv_path);
    for (name, value) in environ {
        if is_valid_env_name(name) {
            result.insert(name.clone(), !value.trim().is_empty());
        }
    }
    result
}

fn dotenv_assignment_names(contents: &str) -> BTreeSet<String> {
    let mut names = BTreeSet::new();
    for raw_line in contents.lines() {
        let mut line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        if let Some(rest) = line.strip_prefix("export ") {
            line = rest.trim();
        }
        if let Some((key_raw, _)) = line.split_once('=') {
            let key = key_raw.trim();
            if is_valid_env_name(key) {
                names.insert(key.to_owned());
            }
        }
    }
    names
}

pub fn add_missing_env_assignments(env_path: &Path, names: &[String]) -> Result<Vec<String>, String> {
    let requested: BTreeSet<String> = names.iter().cloned().collect();
    if requested.iter().any(|n| !is_valid_env_name(n)) {
        return Err("environment scaffolding received an invalid variable name".to_owned());
    }
    let parent = env_path
        .parent()
        .ok_or_else(|| "private repository directory does not exist".to_owned())?;
    if !parent.is_dir() {
        return Err("private repository directory does not exist".to_owned());
    }
    struct DirUnlock(fs::File);
    impl Drop for DirUnlock {
        fn drop(&mut self) {
            unsafe {
                libc::flock(self.0.as_raw_fd(), libc::LOCK_UN);
            }
        }
    }
    let dir_file = fs::OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_DIRECTORY)
        .open(parent)
        .map_err(|e| format!("could not open private repository directory: {e}"))?;
    if unsafe { libc::flock(dir_file.as_raw_fd(), libc::LOCK_EX) } != 0 {
        return Err(format!(
            "could not lock private repository directory: {}",
            std::io::Error::last_os_error()
        ));
    }
    let _dir_lock = DirUnlock(dir_file);
    let (raw, existing_names) = match fs::symlink_metadata(env_path) {
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => (Vec::new(), BTreeSet::new()),
        Err(_) => return Err("private .env is unreadable or is not UTF-8".to_owned()),
        Ok(meta) => {
            if meta.file_type().is_symlink() {
                return Err("private .env must not be a symlink".to_owned());
            }
            if !meta.is_file() {
                return Err("private .env must be a regular file".to_owned());
            }
            let bytes = fs::read(env_path)
                .map_err(|_| "private .env is unreadable or is not UTF-8".to_owned())?;
            let text = std::str::from_utf8(&bytes)
                .map_err(|_| "private .env is unreadable or is not UTF-8".to_owned())?;
            let found = dotenv_assignment_names(text);
            (bytes, found)
        }
    };
    let missing: Vec<String> = requested
        .into_iter()
        .filter(|name| !existing_names.contains(name))
        .collect();
    if missing.is_empty() {
        if let Ok(meta) = fs::symlink_metadata(env_path)
            && meta.is_file()
            && (meta.permissions().mode() & 0o777) != 0o600
        {
            atomic_write(env_path, &raw, 0o600)
                .map_err(|e| format!("could not update private .env mode: {e}"))?;
        }
        return Ok(Vec::new());
    }
    let mut updated = raw;
    if !updated.is_empty() && !matches!(updated.last(), Some(b'\n' | b'\r')) {
        updated.push(b'\n');
    }
    for name in &missing {
        updated.extend_from_slice(name.as_bytes());
        updated.extend_from_slice(b"=\n");
    }
    atomic_write(env_path, &updated, 0o600)
        .map_err(|e| format!("could not write private .env: {e}"))?;
    Ok(missing)
}

pub fn store_sudo_password(password: &str) -> bool {
    if password.is_empty() {
        return false;
    }
    let Some(secret_tool) = which("secret-tool") else {
        return false;
    };
    let Ok(mut child) = Command::new(secret_tool)
        .args([
            "store",
            &format!("--label={SUDO_SECRET_LABEL}"),
            SUDO_SECRET_SCHEMA[0],
            SUDO_SECRET_SCHEMA[1],
        ])
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
    else {
        return false;
    };
    if let Some(mut stdin) = child.stdin.take() {
        let _ = stdin.write_all(password.as_bytes());
    }
    child.wait().is_ok_and(|status| status.success())
}

pub fn stored_sudo_password() -> Option<String> {
    let secret_tool = which("secret-tool")?;
    let output = Command::new(secret_tool)
        .args(["lookup", SUDO_SECRET_SCHEMA[0], SUDO_SECRET_SCHEMA[1]])
        .output()
        .ok()?;
    if !output.status.success() {
        return None;
    }
    let mut value = String::from_utf8(output.stdout).ok()?;
    if value.ends_with('\n') {
        value.pop();
    }
    (!value.is_empty()).then_some(value)
}

pub fn clear_stored_sudo_password() -> bool {
    let Some(secret_tool) = which("secret-tool") else {
        return false;
    };
    Command::new(secret_tool)
        .args(["clear", SUDO_SECRET_SCHEMA[0], SUDO_SECRET_SCHEMA[1]])
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .is_ok_and(|s| s.success())
}

pub fn validate_sudo_password(password: &str) -> (bool, String) {
    if password.is_empty() {
        return (false, "empty password".to_owned());
    }
    let Some(sudo) = which("sudo") else {
        return (false, "sudo is not installed".to_owned());
    };
    let mut child = match Command::new(sudo)
        .args(["-S", "-k", "-p", "", "--", "/bin/true"])
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::piped())
        .spawn()
    {
        Ok(c) => c,
        Err(err) => return (false, format!("sudo check failed: {err}")),
    };
    if let Some(mut stdin) = child.stdin.take() {
        let _ = stdin.write_all(password.as_bytes());
        let _ = stdin.write_all(b"\n");
    }
    match child.wait_with_output() {
        Ok(out) if out.status.success() => (true, String::new()),
        Ok(out) => {
            let stderr = String::from_utf8_lossy(&out.stderr);
            let last = stderr
                .lines()
                .map(str::trim)
                .filter(|l| !l.is_empty())
                .last()
                .unwrap_or("sudo rejected the password");
            (false, last.to_owned())
        }
        Err(err) => (false, format!("sudo check failed: {err}")),
    }
}

pub fn ensure_private_mode(file: &fs::File) {
    let _ = set_mode(file, 0o600);
}
