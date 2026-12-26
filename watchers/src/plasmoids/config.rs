//! Runtime configuration for the consolidated service and device monitor.

use serde::Deserialize;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::env;
use std::fs;
use std::io::ErrorKind;
use std::path::PathBuf;
use std::sync::Mutex;
use std::time::SystemTime;

#[derive(Clone, Debug, Deserialize)]
#[serde(default)]
pub struct MonitorConfig {
    pub interval_secs: u64,
    pub service_grace_secs: u64,
    pub thresholds: Thresholds,
    pub host_overrides: BTreeMap<String, ThresholdOverrides>,
    pub services: Vec<ServiceConfig>,
}

#[derive(Clone, Debug, Deserialize)]
#[serde(default)]
pub struct Thresholds {
    pub cpu_temp_c: f64,
    pub gpu_temp_c: f64,
    pub gpu_load_pct: f64,
    pub io_wait_pct: f64,
    pub disk_usage_pct: f64,
    pub btrfs_meta_pct: f64,
    pub ram_usage_pct: f64,
    pub swap_usage_pct: f64,
    pub battery_low_pct: f64,
    pub mouse_charged_pct: f64,
    pub mouse_notify_cooldown_mins: f64,
    pub disk_health_interval_hours: f64,
}

#[derive(Clone, Debug, Default, Deserialize)]
#[serde(default)]
pub struct ThresholdOverrides {
    pub cpu_temp_c: Option<f64>,
    pub gpu_temp_c: Option<f64>,
    pub gpu_load_pct: Option<f64>,
    pub io_wait_pct: Option<f64>,
    pub disk_usage_pct: Option<f64>,
    pub btrfs_meta_pct: Option<f64>,
    pub ram_usage_pct: Option<f64>,
    pub swap_usage_pct: Option<f64>,
    pub battery_low_pct: Option<f64>,
    pub mouse_charged_pct: Option<f64>,
    pub mouse_notify_cooldown_mins: Option<f64>,
    pub disk_health_interval_hours: Option<f64>,
}

#[derive(Clone, Debug, Deserialize, Eq, PartialEq)]
pub struct ServiceConfig {
    pub unit: String,
    pub display: String,
    pub scope: ServiceScope,
}

#[derive(Clone, Copy, Debug, Deserialize, Eq, Hash, PartialEq)]
#[serde(rename_all = "lowercase")]
pub enum ServiceScope {
    User,
    System,
}

impl Default for MonitorConfig {
    fn default() -> Self {
        Self {
            interval_secs: 10,
            service_grace_secs: 60,
            thresholds: Thresholds::default(),
            host_overrides: BTreeMap::new(),
            services: default_services(),
        }
    }
}

impl Default for Thresholds {
    fn default() -> Self {
        Self {
            cpu_temp_c: 94.0,
            gpu_temp_c: 100.0,
            gpu_load_pct: 120.0,
            io_wait_pct: 55.0,
            disk_usage_pct: 90.0,
            btrfs_meta_pct: 90.0,
            ram_usage_pct: 95.0,
            swap_usage_pct: 80.0,
            battery_low_pct: 40.0,
            mouse_charged_pct: 82.0,
            mouse_notify_cooldown_mins: 3.0,
            disk_health_interval_hours: 2.0,
        }
    }
}

impl MonitorConfig {
    pub fn path() -> PathBuf {
        if let Ok(path) = env::var("WATCHERS_MONITOR_CONFIG") {
            if !path.is_empty() {
                return PathBuf::from(path);
            }
        }
        let xdg = env::var_os("XDG_CONFIG_HOME").map(PathBuf::from);
        let home = env::var_os("HOME").map(PathBuf::from);
        Self::config_path(xdg, home)
    }

    fn config_path(xdg: Option<PathBuf>, home: Option<PathBuf>) -> PathBuf {
        let base = xdg
            .filter(|value| !value.as_os_str().is_empty())
            .or_else(|| {
                home.filter(|value| !value.as_os_str().is_empty())
                    .map(|home| home.join(".config"))
            })
            .unwrap_or_else(|| PathBuf::from(".config"));
        base.join("watchers").join("monitor.json")
    }

    pub fn load() -> Result<Self, String> {
        let path = Self::path();
        let text = match fs::read_to_string(&path) {
            Ok(text) => text,
            Err(err) if err.kind() == ErrorKind::NotFound => {
                return Ok(Self::default());
            }
            Err(err) => return Err(format!("{}: {err}", path.display())),
        };
        Self::parse(&text).map_err(|err| format!("{}: {err}", path.display()))
    }

    pub fn parse(text: &str) -> Result<Self, String> {
        let hostname = std::fs::read_to_string("/etc/hostname")
            .unwrap_or_default()
            .trim()
            .to_string();
        Self::parse_for_hostname(text, &hostname)
    }

    fn parse_for_hostname(text: &str, hostname: &str) -> Result<Self, String> {
        let mut config: Self = serde_json::from_value(crate::data_revision::parse_jsonc(text)?)
            .map_err(|error| error.to_string())?;
        if let Some(overrides) = config.host_overrides.get(hostname) {
            config.thresholds.apply(overrides);
        }
        config.validate()?;
        Ok(config)
    }

    fn validate(&self) -> Result<(), String> {
        if !(1..=3600).contains(&self.interval_secs) {
            return Err("interval_secs must be between 1 and 3600".into());
        }
        if !(1..=3600).contains(&self.service_grace_secs) {
            return Err("service_grace_secs must be between 1 and 3600".into());
        }
        for (name, value) in self.thresholds.values() {
            if !value.is_finite() || !(0.0..=1000.0).contains(&value) {
                return Err(format!(
                    "threshold {name} must be a finite value from 0 to 1000"
                ));
            }
        }
        for service in &self.services {
            if service.unit.is_empty()
                || !service.unit.ends_with(".service") && !service.unit.ends_with(".timer")
                || service.unit.contains('/')
                || service.display.trim().is_empty()
            {
                return Err(format!(
                    "invalid monitored service '{}': use a unit name and display label",
                    service.unit
                ));
            }
        }
        Ok(())
    }
}

impl Thresholds {
    fn apply(&mut self, values: &ThresholdOverrides) {
        macro_rules! assign {
            ($field:ident) => {
                if let Some(value) = values.$field {
                    self.$field = value;
                }
            };
        }
        assign!(cpu_temp_c);
        assign!(gpu_temp_c);
        assign!(gpu_load_pct);
        assign!(io_wait_pct);
        assign!(disk_usage_pct);
        assign!(btrfs_meta_pct);
        assign!(ram_usage_pct);
        assign!(swap_usage_pct);
        assign!(battery_low_pct);
        assign!(mouse_charged_pct);
        assign!(mouse_notify_cooldown_mins);
        assign!(disk_health_interval_hours);
    }

    fn values(&self) -> [(&'static str, f64); 12] {
        [
            ("cpu_temp_c", self.cpu_temp_c),
            ("gpu_temp_c", self.gpu_temp_c),
            ("gpu_load_pct", self.gpu_load_pct),
            ("io_wait_pct", self.io_wait_pct),
            ("disk_usage_pct", self.disk_usage_pct),
            ("btrfs_meta_pct", self.btrfs_meta_pct),
            ("ram_usage_pct", self.ram_usage_pct),
            ("swap_usage_pct", self.swap_usage_pct),
            ("battery_low_pct", self.battery_low_pct),
            ("mouse_charged_pct", self.mouse_charged_pct),
            (
                "mouse_notify_cooldown_mins",
                self.mouse_notify_cooldown_mins,
            ),
            (
                "disk_health_interval_hours",
                self.disk_health_interval_hours,
            ),
        ]
    }
}

fn default_services() -> Vec<ServiceConfig> {
    [
        ("kanata.service", "Kanata", ServiceScope::User),
        ("watchers.service", "Watchers", ServiceScope::User),
        ("cliphist.service", "Cliphist", ServiceScope::User),
        ("wireplumber.service", "WirePlumber", ServiceScope::User),
        (
            "dotfiles-monitor.timer",
            "Dotfiles Monitor",
            ServiceScope::User,
        ),
        (
            "input-remapper.service",
            "Input Remapper",
            ServiceScope::System,
        ),
        ("docker.service", "Docker", ServiceScope::System),
        ("bluetooth.service", "Bluetooth", ServiceScope::System),
    ]
    .into_iter()
    .map(|(unit, display, scope)| ServiceConfig {
        unit: unit.into(),
        display: display.into(),
        scope,
    })
    .collect()
}

/// External disk identifiers the user marked in Disk Usage plasmoid settings.
///
/// Disk Usage owns discovery and persistence through its KConfig settings. The
/// watcher reads all Disk Usage applet instances and unions their lists so a
/// drive marked external on one widget stops producing SMART health errors for
/// every consumer (Disk Usage and Devices & Alerts).
type ExternalDiskCache = Option<(PathBuf, Option<(Option<SystemTime>, u64)>, HashSet<String>)>;

static EXTERNAL_DISK_CACHE: Mutex<ExternalDiskCache> = Mutex::new(None);

pub fn external_disk_ids() -> HashSet<String> {
    let path = crate::taskbar::plasma_config_path();
    let stamp = fs::metadata(&path)
        .ok()
        .map(|meta| (meta.modified().ok(), meta.len()));
    let mut guard = EXTERNAL_DISK_CACHE
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    if let Some((cached_path, cached_stamp, cached_ids)) = guard.as_ref() {
        if *cached_path == path && *cached_stamp == stamp {
            return cached_ids.clone();
        }
    }
    let ids = if stamp.is_some() {
        fs::read_to_string(&path)
            .map(|text| parse_external_disk_ids(&text))
            .unwrap_or_default()
    } else {
        HashSet::new()
    };
    *guard = Some((path, stamp, ids.clone()));
    ids
}

fn parse_external_disk_ids(text: &str) -> HashSet<String> {
    let mut diskusage_applets: HashSet<(String, String)> = HashSet::new();
    let mut config_values: HashMap<(String, String), String> = HashMap::new();
    let mut group: Vec<String> = Vec::new();

    for raw_line in text.lines() {
        let line = raw_line.trim_end_matches('\r');
        let trimmed = line.trim();
        if trimmed.is_empty() || trimmed.starts_with('#') || trimmed.starts_with(';') {
            continue;
        }
        if let Some(section) = trimmed
            .strip_prefix('[')
            .and_then(|value| value.strip_suffix(']'))
        {
            group = section.split("][").map(str::to_string).collect();
            continue;
        }
        let Some((key, value)) = line.split_once('=') else {
            continue;
        };
        let key = key.trim();
        let value = value.trim();
        if group.len() == 4 && group[0] == "Containments" && group[2] == "Applets" {
            if key == "plugin" && value == "org.commonui.diskusage" {
                diskusage_applets.insert((group[1].clone(), group[3].clone()));
            }
        } else if group.len() == 6
            && group[0] == "Containments"
            && group[2] == "Applets"
            && group[4] == "Configuration"
            && group[5] == "General"
            && key == "externalDisks"
        {
            config_values.insert((group[1].clone(), group[3].clone()), value.to_string());
        }
    }

    let mut ids = HashSet::new();
    for applet in diskusage_applets {
        let Some(raw) = config_values.get(&applet) else {
            continue;
        };
        let decoded = kconfig_unescape(raw);
        let Ok(serde_json::Value::Array(values)) =
            serde_json::from_str::<serde_json::Value>(decoded.trim())
        else {
            continue;
        };
        for value in values {
            if let Some(id) = value.as_str().map(str::trim) {
                if !id.is_empty() {
                    ids.insert(id.to_string());
                }
            }
        }
    }
    ids
}

fn kconfig_unescape(value: &str) -> String {
    let mut decoded = String::with_capacity(value.len());
    let mut chars = value.chars();
    while let Some(character) = chars.next() {
        if character != '\\' {
            decoded.push(character);
            continue;
        }
        match chars.next() {
            Some('n') => decoded.push('\n'),
            Some('r') => decoded.push('\r'),
            Some('t') => decoded.push('\t'),
            Some('\\') => decoded.push('\\'),
            Some(other) => {
                decoded.push('\\');
                decoded.push(other);
            }
            None => decoded.push('\\'),
        }
    }
    decoded
}

#[cfg(test)]
mod tests {
    use super::{parse_external_disk_ids, MonitorConfig, ServiceScope};
    use std::collections::HashSet;
    use std::path::PathBuf;

    #[test]
    fn unions_external_ids_from_diskusage_applets_only() {
        let ids = parse_external_disk_ids(
            r#"
            [Containments][1][Applets][2]
            plugin=org.commonui.diskusage

            [Containments][1][Applets][2][Configuration][General]
            disabledDisks=["mount:/tmp"]
            externalDisks=["serial:USB Disk","partuuid:1111"]

            [Containments][2][Applets][7]
            plugin=org.commonui.diskusage

            [Containments][2][Applets][7][Configuration][General]
            externalDisks=["partuuid:1111","wwn:abc"]

            [Containments][3][Applets][9]
            plugin=com.user.devices-bottlenecks-alerts

            [Containments][3][Applets][9][Configuration][General]
            externalDisks=["serial:other"]
            "#,
        );
        assert_eq!(
            ids,
            HashSet::from([
                "serial:USB Disk".to_string(),
                "partuuid:1111".to_string(),
                "wwn:abc".to_string(),
            ])
        );
    }

    #[test]
    fn ignores_malformed_or_unrelated_external_disk_values() {
        let ids = parse_external_disk_ids(
            r#"
            [Containments][4][Applets][5][Configuration][General]
            externalDisks=["partuuid:before-plugin"]

            [Containments][4][Applets][5]
            plugin=org.commonui.diskusage

            [Containments][4][Applets][6]
            plugin=org.commonui.diskusage

            [Containments][4][Applets][6][Configuration][General]
            externalDisks=not-json

            [Containments][4][Applets][7]
            plugin=org.commonui.diskusage

            [Containments][4][Applets][7][Configuration][General]
            externalDisks=["", 42, "serial:kept"]
            "#,
        );
        assert_eq!(
            ids,
            HashSet::from([
                "partuuid:before-plugin".to_string(),
                "serial:kept".to_string(),
            ])
        );
    }

    #[test]
    fn default_config_uses_the_shared_watchers_directory() {
        assert_eq!(
            MonitorConfig::config_path(Some(PathBuf::from("/tmp/config-home")), None),
            PathBuf::from("/tmp/config-home/watchers/monitor.json")
        );
    }

    #[test]
    fn parses_jsonc_and_applies_host_overrides_before_validation() {
        let config = MonitorConfig::parse_for_hostname(
            r#"
            {
              // Keep host-specific thermal limits local to this config.
              "thresholds": { "cpu_temp_c": 94 },
              "host_overrides": {
                "test-host": { "cpu_temp_c": 100, "gpu_temp_c": 95 }
              },
              "services": [{ "unit": "watchers.service", "display": "Watchers", "scope": "user" }]
            }
            "#,
            "test-host",
        )
        .unwrap();
        assert_eq!(config.thresholds.cpu_temp_c, 100.0);
        assert_eq!(config.thresholds.gpu_temp_c, 95.0);
        assert_eq!(config.services[0].scope, ServiceScope::User);
    }

    #[test]
    fn rejects_invalid_intervals_and_ignores_unknown_service_fields() {
        assert!(MonitorConfig::parse(r#"{"interval_secs": 0}"#).is_err());
        let config = MonitorConfig::parse(
            r#"{"services": [{"unit":"watchers.service","display":"Watchers","scope":"user","oops":true}]}"#
        )
        .unwrap();
        assert_eq!(config.services[0].unit, "watchers.service");
    }
}
