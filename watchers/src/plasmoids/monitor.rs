//! Native replacement for the bottleneck and service-monitor Python jobs.

use crate::plasmoids::config::{MonitorConfig, ServiceConfig, ServiceScope};
use serde_json::{json, Value};
use std::collections::{HashMap, HashSet};
use std::fs;
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};
use zbus::blocking::Connection;

const SYSTEMD_DEST: &str = "org.freedesktop.systemd1";
const SYSTEMD_PATH: &str = "/org/freedesktop/systemd1";
const SYSTEMD_MANAGER: &str = "org.freedesktop.systemd1.Manager";
const SYSTEMD_UNIT: &str = "org.freedesktop.systemd1.Unit";

pub struct ServiceMonitor {
    dead_since: HashMap<String, u64>,
    status_path: PathBuf,
    dead_since_path: PathBuf,
    unit_paths: HashMap<(ServiceScope, String), zbus::zvariant::OwnedObjectPath>,
    last_failed_written: Option<Value>,
}

impl ServiceMonitor {
    pub fn new() -> Self {
        let status_path = service_status_path();
        let dead_since_path = status_path.with_file_name("mytoolbox-services-dead-since.json");
        let last_failed_written = read_json(&status_path)
            .and_then(|previous| previous.get("failed_services").cloned());
        Self {
            dead_since: read_dead_since(&dead_since_path),
            status_path,
            dead_since_path,
            unit_paths: HashMap::new(),
            last_failed_written,
        }
    }

    pub fn collect(
        &mut self,
        config: &MonitorConfig,
        now: u64,
        uptime: u64,
    ) -> Result<Value, String> {
        let needs_session = config
            .services
            .iter()
            .any(|service| service.scope == ServiceScope::User);
        let needs_system = config
            .services
            .iter()
            .any(|service| service.scope == ServiceScope::System);
        let session_bus = if needs_session {
            Some(
                crate::dbus::session().ok_or_else(|| {
                    "could not connect to the user systemd bus: connection unavailable".to_string()
                })?,
            )
        } else {
            None
        };
        let system_bus = if needs_system {
            Some(
                crate::dbus::system().ok_or_else(|| {
                    "could not connect to the system systemd bus: connection unavailable"
                        .to_string()
                })?,
            )
        } else {
            None
        };
        let previous_dead_since = self.dead_since.clone();
        let home = std::env::var_os("HOME")
            .map(PathBuf::from)
            .unwrap_or_default();
        let state_dir = home.join(".local/state");
        let mut reset_session = false;
        let mut reset_system = false;
        let unit_paths = &mut self.unit_paths;
        let failed = collect_service_failures(
            config,
            now,
            uptime,
            &state_dir,
            &mut self.dead_since,
            |service| {
                let connection = match service.scope {
                    ServiceScope::User => session_bus.as_ref(),
                    ServiceScope::System => system_bus.as_ref(),
                };
                let Some(connection) = connection else {
                    return false;
                };
                match unit_is_active_cached(connection, service.scope, &service.unit, unit_paths) {
                    Ok(active) => active,
                    Err(UnitQueryError::Method) => false,
                    Err(UnitQueryError::Transport) => {
                        match service.scope {
                            ServiceScope::User => reset_session = true,
                            ServiceScope::System => reset_system = true,
                        }
                        false
                    }
                }
            },
        );
        if reset_session {
            crate::dbus::clear_session();
            self.unit_paths.retain(|(scope, _), _| *scope != ServiceScope::User);
        }
        if reset_system {
            crate::dbus::clear_system();
            self.unit_paths.retain(|(scope, _), _| *scope != ServiceScope::System);
        }
        if self.dead_since != previous_dead_since {
            atomic_write_json(&self.dead_since_path, &json!(self.dead_since))?;
        }

        let status = json!({
            "timestamp": iso_timestamp(now),
            "failed_services": failed,
        });
        if self.last_failed_written.as_ref() != Some(&status["failed_services"]) {
            atomic_write_json(&self.status_path, &status)?;
            self.last_failed_written = Some(status["failed_services"].clone());
        }
        Ok(status)
    }
}

fn collect_service_failures(
    config: &MonitorConfig,
    now: u64,
    uptime: u64,
    state_dir: &Path,
    dead_since: &mut HashMap<String, u64>,
    mut is_active: impl FnMut(&ServiceConfig) -> bool,
) -> Vec<Value> {
    let mut failed = Vec::new();
    let configured = config
        .services
        .iter()
        .map(|service| dead_since_key(service.scope, &service.unit))
        .collect::<HashSet<_>>();
    dead_since.retain(|key, _| configured.contains(key));
    for service in &config.services {
        let key = dead_since_key(service.scope, &service.unit);
        if is_active(service) {
            dead_since.remove(&key);
            continue;
        }

        let since = dead_since.entry(key).or_insert(now);
        if now.saturating_sub(*since) >= config.service_grace_secs {
            let display = if service.scope == ServiceScope::System {
                format!("{} (sudo)", service.display)
            } else {
                service.display.clone()
            };
            failed.push(json!({"name": display, "since": since}));
        }
    }

    failed.extend(check_autostart(now, uptime, state_dir));
    failed
}

fn dead_since_key(scope: ServiceScope, unit: &str) -> String {
    let scope = match scope {
        ServiceScope::User => "user",
        ServiceScope::System => "system",
    };
    format!("{scope}:{unit}")
}

enum UnitQueryError {
    Method,
    Transport,
}

fn query_unit_active_state(
    connection: &Connection,
    path: &zbus::zvariant::OwnedObjectPath,
) -> Result<bool, UnitQueryError> {
    let prop_reply = connection
        .call_method(
            Some(SYSTEMD_DEST),
            path.as_str(),
            Some("org.freedesktop.DBus.Properties"),
            "Get",
            &(SYSTEMD_UNIT, "ActiveState"),
        )
        .map_err(|err| match err {
            zbus::Error::InputOutput(_) => UnitQueryError::Transport,
            _ => UnitQueryError::Method,
        })?;
    let value: zbus::zvariant::OwnedValue = prop_reply
        .body()
        .deserialize()
        .map_err(|_| UnitQueryError::Method)?;
    let state = String::try_from(value).map_err(|_| UnitQueryError::Method)?;
    Ok(state == "active")
}

fn unit_is_active_cached(
    connection: &Connection,
    scope: ServiceScope,
    unit: &str,
    unit_paths: &mut HashMap<(ServiceScope, String), zbus::zvariant::OwnedObjectPath>,
) -> Result<bool, UnitQueryError> {
    let key = (scope, unit.to_owned());
    if let Some(path) = unit_paths.get(&key).cloned() {
        match query_unit_active_state(connection, &path) {
            Ok(active) => return Ok(active),
            Err(UnitQueryError::Transport) => return Err(UnitQueryError::Transport),
            Err(UnitQueryError::Method) => {
                unit_paths.remove(&key);
            }
        }
    }
    let reply = connection
        .call_method(
            Some(SYSTEMD_DEST),
            SYSTEMD_PATH,
            Some(SYSTEMD_MANAGER),
            "GetUnit",
            &(unit,),
        )
        .map_err(|err| match err {
            zbus::Error::InputOutput(_) => UnitQueryError::Transport,
            _ => UnitQueryError::Method,
        })?;
    let path: zbus::zvariant::OwnedObjectPath = reply
        .body()
        .deserialize()
        .map_err(|_| UnitQueryError::Method)?;
    let active = query_unit_active_state(connection, &path)?;
    unit_paths.insert(key, path);
    Ok(active)
}

fn check_autostart(now: u64, uptime: u64, state_dir: &Path) -> Vec<Value> {
    let mut failed = Vec::new();
    let boot_time = now.saturating_sub(uptime);

    let autostart_path = state_dir.join("mytoolbox-autostart-status.json");
    let autostart = read_json(&autostart_path).unwrap_or_default();
    let last_run = autostart
        .get("last_run")
        .and_then(Value::as_f64)
        .unwrap_or(0.0) as u64;
    let autostart_status = autostart
        .get("status")
        .and_then(Value::as_str)
        .unwrap_or("unknown");
    let missing = autostart
        .get("missing_dependencies")
        .and_then(Value::as_array)
        .map(|items| items.iter().filter_map(Value::as_str).collect::<Vec<_>>())
        .unwrap_or_default();
    if uptime > 120 {
        if last_run < boot_time {
            failed.push(json!({"name": "Autostart Script (Not Run)", "since": boot_time}));
        } else if autostart_status == "dependency_error" && !missing.is_empty() {
            failed.push(json!({
                "name": format!("Autostart Script (Missing: {})", missing.join(", ")),
                "since": last_run,
            }));
        }
    }

    failed
}

fn read_json(path: &Path) -> Option<Value> {
    let metadata = fs::symlink_metadata(path).ok()?;
    if metadata.file_type().is_symlink()
        || !metadata.is_file()
        || metadata.uid() != unsafe { libc::getuid() }
    {
        return None;
    }
    let text = fs::read_to_string(path).ok()?;
    serde_json::from_str(&text).ok()
}

fn read_dead_since(path: &Path) -> HashMap<String, u64> {
    read_json(path)
        .and_then(|value| serde_json::from_value(value).ok())
        .unwrap_or_default()
}

fn service_status_path() -> PathBuf {
    let directory = if Path::new("/dev/shm").is_dir() {
        PathBuf::from("/dev/shm")
    } else {
        std::env::temp_dir()
    };
    directory.join("mytoolbox-services-status.json")
}

fn atomic_write_json(path: &Path, value: &Value) -> Result<(), String> {
    let bytes = serde_json::to_vec(value).map_err(|err| err.to_string())?;
    if let Ok(metadata) = fs::symlink_metadata(path) {
        if metadata.file_type().is_symlink()
            || !metadata.is_file()
            || metadata.uid() != unsafe { libc::getuid() }
        {
            return Err(format!("refusing unsafe status path {}", path.display()));
        }
    }
    rust_common::fs_util::atomic_write_if_changed(path, &bytes, 0o600)
        .map(|_| ())
        .map_err(|err| format!("could not publish {}: {err}", path.display()))
}

fn iso_timestamp(seconds: u64) -> String {
    rust_common::time::format_utc_iso(seconds as i64)
}

#[cfg(test)]
mod tests {
    use super::{check_autostart, collect_service_failures, read_dead_since};
    use crate::plasmoids::config::{MonitorConfig, ServiceConfig, ServiceScope};
    use serde_json::json;
    use std::collections::HashMap;

    #[test]
    fn inactive_services_are_reported_only_after_the_grace_period_and_recover() {
        let config = MonitorConfig::default();
        let state =
            std::env::temp_dir().join(format!("watchers-monitor-state-{}", std::process::id()));
        std::fs::create_dir_all(&state).unwrap();
        let mut dead_since = HashMap::new();
        let inactive = |_service: &crate::plasmoids::config::ServiceConfig| false;
        let first = collect_service_failures(&config, 100, 500, &state, &mut dead_since, inactive);
        assert!(first.iter().all(|item| item["name"] != "Kanata"));
        let overdue =
            collect_service_failures(&config, 160, 560, &state, &mut dead_since, inactive);
        assert!(overdue
            .iter()
            .any(|item| item == &json!({"name":"Kanata","since":100})));

        let active = |_service: &crate::plasmoids::config::ServiceConfig| true;
        let recovered =
            collect_service_failures(&config, 170, 570, &state, &mut dead_since, active);
        assert!(!recovered.iter().any(|item| item["name"] == "Kanata"));
        let _ = std::fs::remove_dir_all(state);
    }

    #[test]
    fn same_unit_in_different_scopes_keeps_independent_grace_state() {
        let config = MonitorConfig {
            services: vec![
                ServiceConfig {
                    unit: "shared.service".to_string(),
                    display: "User Shared".to_string(),
                    scope: ServiceScope::User,
                },
                ServiceConfig {
                    unit: "shared.service".to_string(),
                    display: "System Shared".to_string(),
                    scope: ServiceScope::System,
                },
            ],
            ..MonitorConfig::default()
        };
        let state = std::env::temp_dir().join(format!(
            "watchers-monitor-scoped-grace-{}",
            std::process::id()
        ));
        std::fs::create_dir_all(&state).unwrap();
        let mut dead_since = HashMap::new();
        let system_active = |service: &ServiceConfig| service.scope == ServiceScope::System;
        let first = collect_service_failures(&config, 100, 0, &state, &mut dead_since, system_active);
        assert!(first.is_empty());
        let overdue =
            collect_service_failures(&config, 160, 0, &state, &mut dead_since, system_active);
        assert_eq!(overdue, vec![json!({"name":"User Shared","since":100})]);
        let _ = std::fs::remove_dir_all(state);
    }

    #[test]
    fn autostart_grace_suppresses_missing_status_until_two_minutes() {
        let state =
            std::env::temp_dir().join(format!("watchers-monitor-grace-{}", std::process::id()));
        std::fs::create_dir_all(&state).unwrap();
        let failed = check_autostart(1_700_000_000, 60, &state);
        assert!(!failed
            .iter()
            .any(|item| item["name"] == "Autostart Script (Not Run)"));
        let _ = std::fs::remove_dir_all(state);
    }

    #[test]
    fn backup_health_is_not_polled_by_the_persistent_monitor() {
        let state =
            std::env::temp_dir().join(format!("watchers-monitor-failure-{}", std::process::id()));
        std::fs::create_dir_all(&state).unwrap();
        std::fs::write(
            state.join("mytoolbox-autostart-status.json"),
            r#"{"last_run":1699999900,"status":"dependency_error","missing_dependencies":["foo"]}"#,
        )
        .unwrap();
        std::fs::write(
            state.join("mytoolbox-backup-status.json"),
            r#"{"status":"failed","last_success":1699999000,"error":"permission denied"}"#,
        )
        .unwrap();
        let failed = check_autostart(1_700_000_000, 200, &state);
        assert!(failed
            .iter()
            .any(|item| item["name"] == "Autostart Script (Missing: foo)"));
        assert!(failed.iter().all(|item| !item["name"]
            .as_str()
            .is_some_and(|name| name.starts_with("Agnostic Backup"))));
        let _ = std::fs::remove_dir_all(state);
    }

    #[test]
    fn restores_service_grace_state_from_json() {
        let path =
            std::env::temp_dir().join(format!("watchers-dead-since-{}.json", std::process::id()));
        std::fs::write(&path, r#"{"watchers.service":123}"#).unwrap();
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o600)).unwrap();
        let restored = read_dead_since(&path);
        assert_eq!(restored.get("watchers.service"), Some(&123));
        std::fs::remove_file(path).unwrap();
    }
}
