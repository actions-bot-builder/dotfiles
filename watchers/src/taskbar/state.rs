//! Persistent state and flock advisory locking.

use std::collections::HashMap;
use std::fs::{self, File, OpenOptions};
use std::os::unix::io::AsRawFd;
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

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

pub fn read_state(path: &Path) -> State {
    let content = match fs::read_to_string(path) {
        Ok(c) => c,
        Err(_) => return State::default(),
    };
    if content.trim().is_empty() {
        return State::default();
    }
    match serde_json::from_str::<State>(&content) {
        Ok(s) if s.version == STATE_VERSION => s,
        _ => State::default(),
    }
}

pub fn write_state(path: &Path, state: &State) {
    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let tmp = path.with_extension(format!("tmp.{}", std::process::id()));
    if let Ok(content) = serde_json::to_string_pretty(state) {
        if fs::write(&tmp, content).is_ok() {
            let _ = fs::rename(&tmp, path);
        }
    }
    let _ = fs::remove_file(&tmp);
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

pub struct FileLock {
    file: File,
}

impl FileLock {
    pub fn acquire(path: &Path) -> std::io::Result<Self> {
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent)?;
        }
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .open(path)?;

        let ret = unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX) };
        if ret != 0 {
            return Err(std::io::Error::last_os_error());
        }
        Ok(Self { file })
    }
}

impl Drop for FileLock {
    fn drop(&mut self) {
        unsafe {
            libc::flock(self.file.as_raw_fd(), libc::LOCK_UN);
        }
    }
}
