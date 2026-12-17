//! Runtime configuration for the consolidated service and device monitor.

use serde::Deserialize;
use std::collections::BTreeMap;
use std::env;
use std::fs;
use std::io::ErrorKind;
use std::path::PathBuf;

#[derive(Clone, Debug, Deserialize)]
#[serde(default, deny_unknown_fields)]
pub struct MonitorConfig {
    pub interval_secs: u64,
    pub service_grace_secs: u64,
    pub thresholds: Thresholds,
    pub host_overrides: BTreeMap<String, ThresholdOverrides>,
    pub services: Vec<ServiceConfig>,
}

#[derive(Clone, Debug, Deserialize)]
#[serde(default, deny_unknown_fields)]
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
#[serde(default, deny_unknown_fields)]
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
#[serde(deny_unknown_fields)]
pub struct ServiceConfig {
    pub unit: String,
    pub display: String,
    pub scope: ServiceScope,
}

#[derive(Clone, Copy, Debug, Deserialize, Eq, PartialEq)]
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
        let mut config: Self = jsonc_parser::parse_to_serde_value(text, &Default::default())
            .map_err(|err| err.to_string())?;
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

#[cfg(test)]
mod tests {
    use super::{MonitorConfig, ServiceScope};
    use std::path::PathBuf;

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
    fn rejects_invalid_intervals_and_unknown_service_fields() {
        assert!(MonitorConfig::parse(r#"{"interval_secs": 0}"#).is_err());
        assert!(MonitorConfig::parse(
            r#"{"services": [{"unit":"watchers.service","display":"Watchers","scope":"user","oops":true}]}"#
        )
        .is_err());
    }
}
