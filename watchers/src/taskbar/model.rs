//! Data structures representing Plasma task manager applets and synchronization state.

use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct TaskManager {
    pub panel: i32,
    pub screen: i32,
    pub widget: i32,
    pub plugin: String,
    pub root: String,
    pub general: String,
    pub launchers: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SyncDecision {
    pub launchers: Option<String>,
    pub conflict: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SyncResult {
    pub managers: usize,
    pub changed: bool,
    pub conflict: bool,
    pub launchers: Option<String>,
}
