//! Persistent state and flock advisory locking.
//!
//! `state.json` carries a `version` marker. Missing markers are treated as legacy
//! version 0 and migrated on the next write. Files written by newer revisions load
//! their known fields but are never overwritten or downgraded; unknown keys and
//! malformed files are likewise preserved.

use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};

use rust_common::data_revision::revision_for_key;
use serde::{Deserialize, Serialize};
use serde_json::{json, Map, Value};

use super::model::TaskManager;

pub const STATE_VERSION: u32 = 1;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct WidgetState {
    pub panel: i32,
    pub screen: i32,
    pub plugin: String,
    pub effective: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct State {
    pub version: u32,
    pub selected: Option<String>,
    pub widgets: HashMap<String, WidgetState>,
}

impl Default for State {
    fn default() -> Self {
        Self {
            version: STATE_VERSION,
            selected: None,
            widgets: HashMap::new(),
        }
    }
}

impl State {
    pub fn previous_for_widget(&self, widget_id: i32) -> Option<String> {
        let key = widget_id.to_string();
        if let Some(w) = self.widgets.get(&key) {
            return Some(w.effective.clone());
        }
        self.selected.clone()
    }
}

pub fn default_state_path() -> PathBuf {
    if let Ok(dir) = std::env::var("XDG_STATE_HOME") {
        let p = PathBuf::from(dir);
        if p.is_absolute() {
            return p.join("plasma-taskbar-sync").join("state.json");
        }
    }
    let home = std::env::var("HOME").unwrap_or_else(|_| ".".to_string());
    PathBuf::from(home)
        .join(".local")
        .join("state")
        .join("plasma-taskbar-sync")
        .join("state.json")
}

pub fn lock_path(state_path: &Path) -> PathBuf {
    state_path.with_file_name("sync.lock")
}

struct StateFile {
    object: Map<String, Value>,
    state: State,
    writable: bool,
}

fn read_state_file(path: &Path) -> StateFile {
    match fs::read_to_string(path) {
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => StateFile {
            object: Map::new(),
            state: State::default(),
            writable: true,
        },
        Err(_) => StateFile {
            object: Map::new(),
            state: State::default(),
            writable: false,
        },
        Ok(text) => match serde_json::from_str::<Value>(&text) {
            Ok(Value::Object(object)) => {
                let revision = revision_for_key(&object, "version");
                let (state, shape_ok) = state_from_object(&object, revision);
                StateFile {
                    object,
                    state,
                    writable: revision <= u64::from(STATE_VERSION) && shape_ok,
                }
            }
            Ok(_) | Err(_) => StateFile {
                object: Map::new(),
                state: State::default(),
                writable: false,
            },
        },
    }
}

fn state_from_object(object: &Map<String, Value>, revision: u64) -> (State, bool) {
    let mut shape_ok = true;
    let selected = match object.get("selected") {
        None | Some(Value::Null) => None,
        Some(Value::String(value)) => Some(value.clone()),
        Some(_) => {
            shape_ok = false;
            None
        }
    };
    let widgets = match object.get("widgets") {
        None => HashMap::new(),
        Some(Value::Object(entries)) => {
            let mut widgets = HashMap::with_capacity(entries.len());
            for (key, value) in entries {
                match serde_json::from_value::<WidgetState>(value.clone()) {
                    Ok(widget) => {
                        widgets.insert(key.clone(), widget);
                    }
                    Err(_) => shape_ok = false,
                }
            }
            widgets
        }
        Some(_) => {
            shape_ok = false;
            HashMap::new()
        }
    };
    (
        State {
            version: u32::try_from(revision).unwrap_or(u32::MAX),
            selected,
            widgets,
        },
        shape_ok,
    )
}

pub fn read_state(path: &Path) -> State {
    read_state_file(path).state
}

pub fn write_state(path: &Path, state: &State) {
    let existing = read_state_file(path);
    if !existing.writable {
        return;
    }
    let mut object = existing.object;
    let mut widgets = Map::new();
    for (key, widget) in &state.widgets {
        let mut fields = object
            .get("widgets")
            .and_then(Value::as_object)
            .and_then(|entries| entries.get(key))
            .and_then(Value::as_object)
            .cloned()
            .unwrap_or_default();
        fields.insert("panel".to_string(), json!(widget.panel));
        fields.insert("screen".to_string(), json!(widget.screen));
        fields.insert("plugin".to_string(), Value::String(widget.plugin.clone()));
        fields.insert(
            "effective".to_string(),
            Value::String(widget.effective.clone()),
        );
        widgets.insert(key.clone(), Value::Object(fields));
    }
    object.insert("version".to_string(), json!(STATE_VERSION));
    object.insert(
        "selected".to_string(),
        match &state.selected {
            Some(selected) => Value::String(selected.clone()),
            None => Value::Null,
        },
    );
    object.insert("widgets".to_string(), Value::Object(widgets));
    if let Ok(content) = serde_json::to_string_pretty(&Value::Object(object)) {
        let _ = rust_common::fs_util::atomic_write(path, content.as_bytes(), 0o644);
    }
}

pub fn from_managers(managers: &[TaskManager], selected: &str) -> State {
    let mut widgets = HashMap::new();
    for m in managers {
        widgets.insert(
            m.widget.to_string(),
            WidgetState {
                panel: m.panel,
                screen: m.screen,
                plugin: m.plugin.clone(),
                effective: m.launchers.clone(),
            },
        );
    }
    State {
        version: STATE_VERSION,
        selected: Some(selected.to_string()),
        widgets,
    }
}

pub struct FileLock(#[allow(dead_code)] rust_common::fs_util::FileLock);

impl FileLock {
    pub fn acquire(path: &Path) -> Result<Self, String> {
        rust_common::fs_util::FileLock::acquire_exclusive(path, "taskbar state lock").map(Self)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-taskbar-state-{}-{}",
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

    fn manager(widget: i32, screen: i32, panel: i32, launchers: &str) -> TaskManager {
        TaskManager {
            panel,
            screen,
            widget,
            plugin: "org.kde.plasma.icontasks".to_owned(),
            root: launchers.to_owned(),
            general: launchers.to_owned(),
            launchers: launchers.to_owned(),
        }
    }

    #[test]
    fn state_file_round_trips_and_missing_files_start_clean() {
        let dir = TestDir::new();
        let path = dir.0.join("state.json");
        assert_eq!(read_state(&path), State::default());

        let state = State {
            version: STATE_VERSION,
            selected: Some("app_a,app_b".to_owned()),
            widgets: HashMap::from([(
                "7".to_owned(),
                WidgetState {
                    panel: 1,
                    screen: 0,
                    plugin: "org.kde.plasma.icontasks".to_owned(),
                    effective: "app_a,app_b".to_owned(),
                },
            )]),
        };
        write_state(&path, &state);
        let content = fs::read_to_string(&path).unwrap();
        assert!(content.contains("\"version\": 1"), "{content}");
        assert_eq!(read_state(&path), state);
        let entries = fs::read_dir(&dir.0)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
            .collect::<Vec<_>>();
        assert_eq!(entries, vec!["state.json".to_owned()]);
    }

    #[test]
    fn legacy_unversioned_state_migrates_idempotently_and_preserves_unknown_keys() {
        let dir = TestDir::new();
        let path = dir.0.join("state.json");
        fs::write(
            &path,
            r#"{
                "selected": "a,b",
                "widgets": {
                    "7": {
                        "panel": 1,
                        "screen": 0,
                        "plugin": "org.kde.plasma.icontasks",
                        "effective": "a,b",
                        "future_widget_field": { "keep": true }
                    }
                },
                "future_top": { "nested": [1, 2] }
            }"#,
        )
        .unwrap();

        let loaded = read_state(&path);
        assert_eq!(loaded.version, 0);
        assert_eq!(loaded.selected.as_deref(), Some("a,b"));
        assert_eq!(loaded.widgets["7"].effective, "a,b");

        let state = from_managers(&[manager(7, 0, 1, "a,c")], "a,c");
        write_state(&path, &state);
        let first_bytes = fs::read(&path).unwrap();
        let saved: Value = serde_json::from_slice(&first_bytes).unwrap();
        assert_eq!(saved["version"], json!(1));
        assert_eq!(saved["selected"], json!("a,c"));
        assert_eq!(saved["widgets"]["7"]["effective"], json!("a,c"));
        assert_eq!(
            saved["widgets"]["7"]["future_widget_field"]["keep"],
            json!(true)
        );
        assert_eq!(saved["future_top"]["nested"], json!([1, 2]));

        write_state(&path, &state);
        assert_eq!(fs::read(&path).unwrap(), first_bytes);
        assert_eq!(read_state(&path), state);

        // An older unversioned file reappearing after a later write migrates again.
        fs::write(
            &path,
            r#"{"version": 0, "selected": "legacy", "widgets": {}}"#,
        )
        .unwrap();
        assert_eq!(read_state(&path).selected.as_deref(), Some("legacy"));
        write_state(&path, &state);
        let reappeared: Value = serde_json::from_str(&fs::read_to_string(&path).unwrap()).unwrap();
        assert_eq!(reappeared["version"], json!(1));
        assert_eq!(reappeared["selected"], json!("a,c"));
    }

    #[test]
    fn rewriting_current_state_preserves_unknown_top_level_and_nested_keys() {
        let dir = TestDir::new();
        let path = dir.0.join("state.json");
        let original = json!({
            "version": STATE_VERSION,
            "selected": "old",
            "widgets": {
                "7": {
                    "panel": 1,
                    "screen": 0,
                    "plugin": "org.kde.plasma.icontasks",
                    "effective": "old",
                    "future_widget": { "keep": "me" }
                }
            },
            "future_top": { "nested": true }
        });
        fs::write(&path, serde_json::to_vec_pretty(&original).unwrap()).unwrap();

        let loaded = read_state(&path);
        assert_eq!(loaded.version, STATE_VERSION);
        assert_eq!(loaded.selected.as_deref(), Some("old"));

        let state = from_managers(&[manager(7, 0, 1, "new")], "new");
        write_state(&path, &state);
        let saved: Value = serde_json::from_str(&fs::read_to_string(&path).unwrap()).unwrap();
        assert_eq!(saved["version"], json!(STATE_VERSION));
        assert_eq!(saved["selected"], json!("new"));
        assert_eq!(saved["widgets"]["7"]["effective"], json!("new"));
        assert_eq!(saved["widgets"]["7"]["panel"], json!(1));
        assert_eq!(saved["widgets"]["7"]["future_widget"]["keep"], json!("me"));
        assert_eq!(saved["future_top"]["nested"], json!(true));
    }

    #[test]
    fn future_and_corrupt_revisions_load_known_fields_without_overwriting() {
        let dir = TestDir::new();
        let path = dir.0.join("state.json");
        let versions = [
            json!(STATE_VERSION + 1),
            json!(999),
            json!(true),
            json!(-1),
            json!(1.5),
            json!("future"),
            json!(null),
        ];
        for version in versions {
            let original = json!({
                "version": version,
                "selected": "keep,me",
                "widgets": {
                    "7": {
                        "panel": 1,
                        "screen": 0,
                        "plugin": "org.kde.plasma.icontasks",
                        "effective": "keep,me",
                        "future": { "x": 1 }
                    }
                },
                "future_top": { "nested": [1, 2, 3] }
            });
            let bytes = serde_json::to_vec_pretty(&original).unwrap();
            fs::write(&path, &bytes).unwrap();

            let loaded = read_state(&path);
            assert_eq!(
                loaded.selected.as_deref(),
                Some("keep,me"),
                "version {version}"
            );
            assert_eq!(loaded.widgets["7"].effective, "keep,me");
            match version.as_u64() {
                Some(value) if value <= u64::from(u32::MAX) => {
                    assert_eq!(loaded.version, value as u32);
                }
                _ => assert_eq!(loaded.version, u32::MAX),
            }

            write_state(
                &path,
                &from_managers(&[manager(7, 0, 1, "new")], "new"),
            );
            assert_eq!(fs::read(&path).unwrap(), bytes, "version {version} changed");
        }
    }

    #[test]
    fn malformed_state_is_preserved_on_write() {
        let dir = TestDir::new();
        let path = dir.0.join("state.json");
        for body in ["", "   ", "{not json", "[]", "\"text\""] {
            fs::write(&path, body).unwrap();
            assert_eq!(read_state(&path), State::default(), "input: {body}");
            write_state(
                &path,
                &from_managers(&[manager(7, 0, 1, "new")], "new"),
            );
            assert_eq!(fs::read_to_string(&path).unwrap(), body, "input: {body}");
        }

        let malformed_shape = r#"{"version":1,"selected":42,"widgets":{}}"#;
        fs::write(&path, malformed_shape).unwrap();
        let loaded = read_state(&path);
        assert_eq!(loaded.version, 1);
        assert!(loaded.selected.is_none());
        write_state(
            &path,
            &from_managers(&[manager(7, 0, 1, "new")], "new"),
        );
        assert_eq!(fs::read_to_string(&path).unwrap(), malformed_shape);

        let malformed_widgets = r#"{"version":1,"selected":"ok","widgets":{"7":{"panel":"bad"},"8":{"panel":2,"screen":1,"plugin":"org.kde.plasma.icontasks","effective":"e"}}}"#;
        fs::write(&path, malformed_widgets).unwrap();
        let loaded = read_state(&path);
        assert_eq!(loaded.selected.as_deref(), Some("ok"));
        assert_eq!(loaded.widgets.len(), 1);
        assert_eq!(loaded.widgets["8"].effective, "e");
        write_state(
            &path,
            &from_managers(&[manager(7, 0, 1, "new")], "new"),
        );
        assert_eq!(fs::read_to_string(&path).unwrap(), malformed_widgets);
    }

    #[test]
    fn from_managers_tracks_widget_effective_values_and_selected_fallback() {
        let managers = vec![manager(7, 0, 1, "a,b"), manager(9, 1, 2, "a,b,c")];
        let mut state = from_managers(&managers, "a,b");
        assert_eq!(state.version, STATE_VERSION);
        assert_eq!(state.selected.as_deref(), Some("a,b"));
        assert_eq!(state.widgets.len(), 2);
        assert_eq!(state.previous_for_widget(7).as_deref(), Some("a,b"));
        assert_eq!(state.previous_for_widget(9).as_deref(), Some("a,b,c"));

        state.widgets.get_mut("9").unwrap().effective = "c,b,a".to_owned();
        assert_eq!(state.previous_for_widget(9).as_deref(), Some("c,b,a"));
        assert_eq!(state.previous_for_widget(42).as_deref(), Some("a,b"));

        let mut unselected = State::default();
        assert_eq!(unselected.previous_for_widget(7), None);
        unselected.selected = Some("fallback".to_owned());
        assert_eq!(unselected.previous_for_widget(7).as_deref(), Some("fallback"));
    }

    #[test]
    fn file_lock_is_exclusive_next_to_state_path() {
        let dir = TestDir::new();
        let state_path = dir.0.join("state.json");
        let lock = lock_path(&state_path);
        assert_eq!(lock, dir.0.join("sync.lock"));

        let held = FileLock::acquire(&lock).unwrap();
        assert!(matches!(
            rust_common::fs_util::FileLock::try_acquire_exclusive(&lock, "test lock"),
            Ok(None)
        ));
        drop(held);
        let _again = FileLock::acquire(&lock).unwrap();
    }
}
