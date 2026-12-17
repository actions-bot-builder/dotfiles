//! Taskbar synchronization engine and conflict resolution rules.

use std::collections::HashSet;
use std::path::Path;

use super::model::{SyncDecision, SyncResult, TaskManager};
use super::plasma::PlasmaClient;
use super::state::{from_managers, read_state, write_state, State};

pub trait ConflictStrategy {
    fn primary_manager<'a>(&self, managers: &'a [TaskManager]) -> &'a TaskManager;
}

pub struct ScreenZeroWins;

impl ConflictStrategy for ScreenZeroWins {
    fn primary_manager<'a>(&self, managers: &'a [TaskManager]) -> &'a TaskManager {
        managers
            .iter()
            .find(|m| m.screen == 0)
            .unwrap_or(&managers[0])
    }
}

pub fn effective_launchers(root: &str, general: &str, previous: Option<&str>) -> String {
    if root == general {
        return root.to_string();
    }
    if let Some(prev) = previous {
        let root_changed = root != prev;
        let general_changed = general != prev;
        if root_changed && !general_changed {
            return root.to_string();
        }
        if general_changed && !root_changed {
            return general.to_string();
        }
        if root_changed {
            return root.to_string();
        }
    }
    if !general.is_empty() {
        general.to_string()
    } else {
        root.to_string()
    }
}

pub fn choose_launchers(managers: &[TaskManager], state: &State) -> SyncDecision {
    if managers.is_empty() {
        return SyncDecision {
            launchers: None,
            conflict: false,
        };
    }

    let strategy = ScreenZeroWins;

    if state.selected.is_none() && state.widgets.is_empty() {
        return SyncDecision {
            launchers: Some(strategy.primary_manager(managers).launchers.clone()),
            conflict: false,
        };
    }

    let changed: Vec<&TaskManager> = managers
        .iter()
        .filter(|m| {
            state.widgets.contains_key(&m.widget.to_string())
                && state.previous_for_widget(m.widget).as_deref() != Some(m.launchers.as_str())
        })
        .collect();

    if changed.is_empty() {
        let value = state
            .selected
            .clone()
            .unwrap_or_else(|| strategy.primary_manager(managers).launchers.clone());
        return SyncDecision {
            launchers: Some(value),
            conflict: false,
        };
    }

    let mut unique_changed = HashSet::new();
    for m in &changed {
        unique_changed.insert(&m.launchers);
    }

    if unique_changed.len() == 1 {
        return SyncDecision {
            launchers: Some(changed[0].launchers.clone()),
            conflict: false,
        };
    }

    SyncDecision {
        launchers: Some(strategy.primary_manager(managers).launchers.clone()),
        conflict: true,
    }
}

pub fn sync_once(
    client: &mut PlasmaClient,
    state_path: &Path,
    dry_run: bool,
) -> Result<SyncResult, String> {
    let state = read_state(state_path);
    let managers = client.task_managers(&state)?;
    let decision = choose_launchers(&managers, &state);

    let Some(target_launchers) = decision.launchers else {
        return Ok(SyncResult {
            managers: 0,
            changed: false,
            conflict: false,
            launchers: None,
        });
    };

    let needs_write = managers
        .iter()
        .any(|m| m.root != target_launchers || m.general != target_launchers);

    if needs_write && !dry_run {
        client.set_all_launchers(&target_launchers)?;
    }

    if !dry_run {
        let synced: Vec<TaskManager> = managers
            .iter()
            .map(|m| {
                let mut updated = m.clone();
                updated.root = target_launchers.clone();
                updated.general = target_launchers.clone();
                updated.launchers = target_launchers.clone();
                updated
            })
            .collect();
        write_state(state_path, &from_managers(&synced, &target_launchers));
    }

    Ok(SyncResult {
        managers: managers.len(),
        changed: needs_write,
        conflict: decision.conflict,
        launchers: Some(target_launchers),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn manager(widget: i32, screen: i32, launchers: &str) -> TaskManager {
        TaskManager {
            panel: screen + 10,
            screen,
            widget,
            plugin: "org.kde.plasma.icontasks".to_string(),
            root: launchers.to_string(),
            general: launchers.to_string(),
            launchers: launchers.to_string(),
        }
    }

    #[test]
    fn screen_zero_wins_initially() {
        let managers = vec![manager(2, 1, "app_b"), manager(1, 0, "app_a")];
        let state = State::default();
        let decision = choose_launchers(&managers, &state);
        assert_eq!(decision.launchers.as_deref(), Some("app_a"));
        assert!(!decision.conflict);
    }

    #[test]
    fn single_change_wins() {
        let managers = vec![manager(1, 0, "app_a,app_b"), manager(2, 1, "app_b,app_a")];
        let state = from_managers(
            &[manager(1, 0, "app_a,app_b"), manager(2, 1, "app_a,app_b")],
            "app_a,app_b",
        );
        let decision = choose_launchers(&managers, &state);
        assert_eq!(decision.launchers.as_deref(), Some("app_b,app_a"));
        assert!(!decision.conflict);
    }

    #[test]
    fn conflicting_changes_fallback_to_screen_zero() {
        let managers = vec![manager(1, 0, "app_x"), manager(2, 1, "app_y")];
        let state = from_managers(
            &[manager(1, 0, "app_base"), manager(2, 1, "app_base")],
            "app_base",
        );
        let decision = choose_launchers(&managers, &state);
        assert_eq!(decision.launchers.as_deref(), Some("app_x"));
        assert!(decision.conflict);
    }

    #[test]
    fn empty_edit_is_preserved() {
        assert_eq!(effective_launchers("", "a", Some("a")), "");
        assert_eq!(effective_launchers("a", "", Some("a")), "");
        assert_eq!(effective_launchers("a", "b", None), "b");
    }
}
