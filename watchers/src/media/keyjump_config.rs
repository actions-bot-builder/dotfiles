use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::BTreeMap;
use std::env;
use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

static NEXT_EVENT_ID: AtomicU64 = AtomicU64::new(0);
const MAX_UPDATE_BYTES: u64 = 4096;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct KeyjumpSettings {
    pub options_version: u8,
    pub activation_shortcut: Shortcut,
    pub new_tab_activation_shortcut: Shortcut,
    pub auto_trigger: bool,
    pub activate_new_tab: bool,
    pub ignore_while_input_focused: bool,
}

impl Default for KeyjumpSettings {
    fn default() -> Self {
        Self {
            options_version: 4,
            activation_shortcut: Shortcut::control(","),
            new_tab_activation_shortcut: Shortcut::control("."),
            auto_trigger: false,
            activate_new_tab: true,
            ignore_while_input_focused: false,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct Shortcut {
    pub key: String,
    #[serde(default)]
    pub shift_key: bool,
    #[serde(default)]
    pub ctrl_key: bool,
    #[serde(default)]
    pub alt_key: bool,
    #[serde(default)]
    pub meta_key: bool,
}

impl Shortcut {
    fn new(key: &str) -> Self {
        Self {
            key: key.to_string(),
            shift_key: false,
            ctrl_key: false,
            alt_key: false,
            meta_key: false,
        }
    }

    fn control(key: &str) -> Self {
        Self {
            ctrl_key: true,
            ..Self::new(key)
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct SettingUpdate {
    key: String,
    value: Value,
    updated_at_ns: u128,
    device_id: String,
}

fn sync_root() -> Result<PathBuf, String> {
    if let Some(sync_root) = env::var_os("DOTFILES_SYNC_REPO")
        .filter(|path| !path.is_empty())
        .map(PathBuf::from)
    {
        return Ok(sync_root);
    }
    let config_dir = env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .or_else(|| env::var_os("HOME").map(|home| PathBuf::from(home).join(".config")))
        .ok_or_else(|| "HOME or XDG_CONFIG_HOME is missing".to_string())?;
    Ok(config_dir)
}

fn updates_dir(sync_root: &Path) -> PathBuf {
    sync_root.join("watchers/keyjump/updates")
}

pub fn get() -> Result<KeyjumpSettings, String> {
    get_at(&sync_root()?)
}

pub fn set(key: &str, value: &Value) -> Result<KeyjumpSettings, String> {
    set_at(&sync_root()?, key, value)
}

fn get_at(sync_root: &Path) -> Result<KeyjumpSettings, String> {
    let directory = updates_dir(sync_root);
    let entries = match fs::read_dir(&directory) {
        Ok(entries) => entries,
        Err(err) if err.kind() == io::ErrorKind::NotFound => {
            return Ok(KeyjumpSettings::default());
        }
        Err(err) => return Err(format!("could not read {}: {err}", directory.display())),
    };

    let mut latest_updates: BTreeMap<String, (u128, String, String, Value)> = BTreeMap::new();
    for entry in entries {
        let entry =
            entry.map_err(|err| format!("could not read {}: {err}", directory.display()))?;
        let path = entry.path();
        if path.extension().and_then(|ext| ext.to_str()) != Some("json")
            || !entry
                .file_type()
                .map_err(|err| format!("could not inspect {}: {err}", path.display()))?
                .is_file()
        {
            continue;
        }
        if entry
            .metadata()
            .map_err(|err| format!("could not inspect {}: {err}", path.display()))?
            .len()
            > MAX_UPDATE_BYTES
        {
            return Err(format!(
                "{} is too large to be a Key Jump setting",
                path.display()
            ));
        }

        let bytes =
            fs::read(&path).map_err(|err| format!("could not read {}: {err}", path.display()))?;
        let update: SettingUpdate = serde_json::from_slice(&bytes)
            .map_err(|err| format!("could not parse {}: {err}", path.display()))?;
        if !is_known_key(&update.key) {
            continue;
        }
        let event_id = path
            .file_stem()
            .and_then(|stem| stem.to_str())
            .unwrap_or_default()
            .to_string();
        let ordering = (update.updated_at_ns, update.device_id.clone(), event_id);
        let is_latest = latest_updates.get(&update.key).is_none_or(
            |(updated_at_ns, device_id, event_id, _)| {
                ordering > (*updated_at_ns, device_id.clone(), event_id.clone())
            },
        );
        if is_latest {
            latest_updates.insert(
                update.key,
                (ordering.0, ordering.1, ordering.2, update.value),
            );
        }
    }

    // Each setting edit is an immutable file. rclone can combine additions
    // from both machines; this stable order resolves edits to the same setting.
    let mut settings = KeyjumpSettings::default();
    for (key, (_, _, _, value)) in latest_updates {
        apply_update(&mut settings, &key, &value)
            .map_err(|err| format!("invalid setting in watchers/keyjump/updates: {err}"))?;
    }
    Ok(settings)
}

fn set_at(sync_root: &Path, key: &str, value: &Value) -> Result<KeyjumpSettings, String> {
    let _lock = crate::sync_guard::lock_sync_repo_for_path(&updates_dir(sync_root))?;
    let current = get_at(sync_root)?;
    let mut updated = current.clone();
    apply_update(&mut updated, key, value)?;
    if updated == current {
        return Ok(current);
    }

    let directory = updates_dir(sync_root);
    fs::create_dir_all(&directory)
        .map_err(|err| format!("could not create {}: {err}", directory.display()))?;

    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default();
    let updated_at_ns = now.as_nanos();
    let device_id = device_id();
    let event_id = format!(
        "{updated_at_ns:032}-{device_id}-{}-{}",
        std::process::id(),
        NEXT_EVENT_ID.fetch_add(1, Ordering::Relaxed)
    );
    let update = SettingUpdate {
        key: key.to_string(),
        value: value.clone(),
        updated_at_ns,
        device_id,
    };
    let mut contents = serde_json::to_vec_pretty(&update)
        .map_err(|err| format!("could not encode Key Jump setting: {err}"))?;
    contents.push(b'\n');

    let temporary_path = directory.join(format!(".{event_id}.tmp"));
    let final_path = directory.join(format!("{event_id}.json"));
    let result = (|| {
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temporary_path)?;
        file.write_all(&contents)?;
        file.sync_all()?;
        fs::rename(&temporary_path, &final_path)
    })();
    if let Err(err) = result {
        let _ = fs::remove_file(&temporary_path);
        return Err(format!("could not write {}: {err}", final_path.display()));
    }

    Ok(updated)
}

fn device_id() -> String {
    let host = env::var("HOSTNAME").unwrap_or_else(|_| "unknown".to_string());
    let normalized: String = host
        .chars()
        .map(|character| {
            if character.is_ascii_alphanumeric() || character == '-' {
                character.to_ascii_lowercase()
            } else {
                '-'
            }
        })
        .take(64)
        .collect();
    if normalized.is_empty() {
        "unknown".to_string()
    } else {
        normalized
    }
}

fn apply_update(settings: &mut KeyjumpSettings, key: &str, value: &Value) -> Result<(), String> {
    match key {
        "activationShortcut" => {
            settings.activation_shortcut = parse_shortcut(value, key)?;
        }
        "newTabActivationShortcut" => {
            settings.new_tab_activation_shortcut = parse_shortcut(value, key)?;
        }
        "autoTrigger" => settings.auto_trigger = parse_bool(value, key)?,
        "activateNewTab" => settings.activate_new_tab = parse_bool(value, key)?,
        "ignoreWhileInputFocused" => {
            settings.ignore_while_input_focused = parse_bool(value, key)?;
        }
        _ => return Err(format!("unknown Key Jump setting {key:?}")),
    }
    Ok(())
}

fn is_known_key(key: &str) -> bool {
    matches!(
        key,
        "activationShortcut"
            | "newTabActivationShortcut"
            | "autoTrigger"
            | "activateNewTab"
            | "ignoreWhileInputFocused"
    )
}

fn parse_shortcut(value: &Value, key: &str) -> Result<Shortcut, String> {
    let shortcut: Shortcut = serde_json::from_value(value.clone())
        .map_err(|err| format!("{key} must be a shortcut: {err}"))?;
    if shortcut.key.is_empty() || shortcut.key.chars().count() > 64 {
        return Err(format!("{key} must contain a key of 1 to 64 characters"));
    }
    Ok(shortcut)
}

fn parse_bool(value: &Value, key: &str) -> Result<bool, String> {
    value
        .as_bool()
        .ok_or_else(|| format!("{key} must be true or false"))
}

#[cfg(test)]
mod tests {
    use super::*;

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            static NEXT_DIR: AtomicU64 = AtomicU64::new(0);
            let now = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap_or_default()
                .as_nanos();
            let path = env::temp_dir().join(format!(
                "watchers-keyjump-test-{}-{now}-{}",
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

    fn copy_updates(from: &Path, to: &Path) {
        let from = updates_dir(from);
        let to = updates_dir(to);
        fs::create_dir_all(&to).unwrap();
        if let Ok(entries) = fs::read_dir(from) {
            for entry in entries {
                let path = entry.unwrap().path();
                if path.extension().and_then(|ext| ext.to_str()) == Some("json") {
                    fs::copy(&path, to.join(path.file_name().unwrap())).unwrap();
                }
            }
        }
    }

    fn write_update(
        root: &Path,
        event_id: &str,
        device_id: &str,
        updated_at_ns: u128,
        key: &str,
        value: Value,
    ) {
        let directory = updates_dir(root);
        fs::create_dir_all(&directory).unwrap();
        let update = SettingUpdate {
            key: key.to_string(),
            value,
            updated_at_ns,
            device_id: device_id.to_string(),
        };
        fs::write(
            directory.join(format!("{event_id}.json")),
            serde_json::to_vec(&update).unwrap(),
        )
        .unwrap();
    }

    #[test]
    fn independent_machine_edits_merge_when_their_files_are_combined() {
        let desktop = TestDir::new();
        let laptop = TestDir::new();
        let merged = TestDir::new();

        set_at(&desktop.0, "autoTrigger", &Value::Bool(true)).unwrap();
        set_at(&laptop.0, "ignoreWhileInputFocused", &Value::Bool(true)).unwrap();
        copy_updates(&desktop.0, &merged.0);
        copy_updates(&laptop.0, &merged.0);

        let settings = get_at(&merged.0).unwrap();
        assert!(settings.auto_trigger);
        assert!(settings.ignore_while_input_focused);
        assert!(settings.activate_new_tab);
        assert_eq!(settings.activation_shortcut.key, ",");
        assert!(settings.activation_shortcut.ctrl_key);
        assert_eq!(settings.new_tab_activation_shortcut.key, ".");
        assert!(settings.new_tab_activation_shortcut.ctrl_key);
        assert_eq!(settings.options_version, 4);
    }

    #[test]
    fn a_later_edit_to_the_same_setting_wins_deterministically() {
        let merged = TestDir::new();
        write_update(
            &merged.0,
            "first",
            "desktop",
            10,
            "autoTrigger",
            Value::Bool(true),
        );
        write_update(
            &merged.0,
            "second",
            "laptop",
            20,
            "autoTrigger",
            Value::Bool(false),
        );

        assert!(!get_at(&merged.0).unwrap().auto_trigger);
    }

    #[test]
    fn popup_saves_only_changed_values_and_rejects_unknown_settings() {
        let root = TestDir::new();
        let first = set_at(&root.0, "autoTrigger", &Value::Bool(true)).unwrap();
        assert!(first.auto_trigger);
        set_at(&root.0, "autoTrigger", &Value::Bool(true)).unwrap();
        assert_eq!(fs::read_dir(updates_dir(&root.0)).unwrap().count(), 1);

        assert!(set_at(&root.0, "unknown", &Value::Bool(true)).is_err());
        assert_eq!(fs::read_dir(updates_dir(&root.0)).unwrap().count(), 1);
    }
}
