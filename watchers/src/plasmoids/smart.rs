//! Cached SMART probes shared by Disk Usage and Devices & Alerts.

use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::process::{Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};

const TBW_TTL: Duration = Duration::from_secs(3600);
const COMMAND_TIMEOUT: Duration = Duration::from_secs(5);
const SMART_WRAPPER: &str = "/usr/local/bin/dotfiles-smartctl";
const SUDO: &str = "/usr/bin/sudo";

#[derive(Clone, Debug, Default, Deserialize, PartialEq, Serialize)]
#[serde(default)]
pub struct SmartData {
    pub tbw: HashMap<String, String>,
    pub smart_errors: HashMap<String, String>,
    pub health_alerts: Vec<String>,
    pub last_health_check_ms: Option<u64>,
    pub health_error: Option<String>,
    pub health_errors: HashMap<String, String>,
    pub device_knames: BTreeMap<String, Vec<String>>,
}

#[derive(Default)]
pub struct SmartCache {
    data: SmartData,
    last_tbw_attempt: Option<Instant>,
    last_health_attempt: Option<Instant>,
}

impl SmartCache {
    pub fn data(&self) -> &SmartData {
        &self.data
    }

    pub fn restore(&mut self, mut data: SmartData) {
        if data.health_errors.is_empty() {
            if let Some(summary) = &data.health_error {
                data.health_errors = parse_health_error_map(summary);
            }
        }
        self.data = data;
        if !self.data.health_errors.is_empty() {
            self.recompute_health_error();
        }
        if let Some(last_ms) = self.data.last_health_check_ms {
            let age_ms = now_ms().saturating_sub(last_ms);
            if age_ms < 24 * 3600 * 1000 {
                if let Some(at) = Instant::now().checked_sub(Duration::from_millis(age_ms)) {
                    self.last_health_attempt = Some(at);
                    if !self.data.tbw.is_empty() {
                        self.last_tbw_attempt = Some(at);
                    }
                }
            }
        }
    }

    pub fn record_device_knames(&mut self, knames: &BTreeMap<String, Vec<String>>) -> bool {
        let mut changed = false;
        for (id, names) in knames {
            if self.data.device_knames.get(id) != Some(names) {
                self.data.device_knames.insert(id.clone(), names.clone());
                changed = true;
            }
        }
        changed
    }

    pub fn excluded_knames(
        &self,
        external_smart_devices: &[String],
        configured_external_ids: &HashSet<String>,
        active_internal_devices: &[String],
        current_device_knames: &BTreeMap<String, Vec<String>>,
    ) -> HashSet<String> {
        let mut excluded: HashSet<String> = external_smart_devices.iter().cloned().collect();
        for id in configured_external_ids {
            if let Some(names) = current_device_knames.get(id) {
                excluded.extend(names.iter().cloned());
            }
            if let Some(names) = self.data.device_knames.get(id) {
                for name in names {
                    if !active_internal_devices.contains(name) {
                        excluded.insert(name.clone());
                    }
                }
            }
        }
        excluded
    }

    pub fn prune_excluded(
        &mut self,
        excluded_knames: &HashSet<String>,
        active_tbw_devices: &[String],
    ) -> bool {
        let before = self.data.clone();
        for name in excluded_knames {
            self.data.tbw.remove(name);
            self.data.smart_errors.remove(name);
            self.data.health_errors.remove(name);
            let prefix = format!("/dev/{name} ");
            self.data
                .health_alerts
                .retain(|alert| !alert.contains(&prefix));
        }
        self.data
            .smart_errors
            .retain(|name, _| active_tbw_devices.contains(name));
        if !self.data.health_errors.is_empty() || before.health_errors != self.data.health_errors {
            self.recompute_health_error();
        }
        self.data != before
    }

    fn recompute_health_error(&mut self) {
        if self.data.health_errors.is_empty() {
            self.data.health_error = None;
            return;
        }
        let mut keys: Vec<&String> = self.data.health_errors.keys().collect();
        keys.sort();
        let joined = keys
            .into_iter()
            .filter_map(|name| {
                self.data
                    .health_errors
                    .get(name)
                    .map(|error| format!("/dev/{name}: {error}"))
            })
            .collect::<Vec<_>>()
            .join("; ");
        self.data.health_error = (!joined.is_empty()).then_some(joined);
    }

    pub fn refresh_if_due(
        &mut self,
        tbw_devices: &[String],
        health_devices: &[String],
        force: bool,
        health_interval: Duration,
    ) {
        let now = Instant::now();
        let tbw_interval = if health_interval >= TBW_TTL {
            health_interval
        } else {
            TBW_TTL
        };
        let refresh_tbw = !tbw_devices.is_empty()
            && (force
                || self
                    .last_tbw_attempt
                    .is_none_or(|last| now.duration_since(last) >= tbw_interval));
        let refresh_health = !health_devices.is_empty()
            && (force
                || self
                    .last_health_attempt
                    .is_none_or(|last| now.duration_since(last) >= health_interval));
        let mut tbw_health = HashMap::new();
        if refresh_tbw {
            self.last_tbw_attempt = Some(now);
            tbw_health = self.refresh_tbw(tbw_devices);
        }
        if refresh_health {
            self.last_health_attempt = Some(now);
            self.refresh_health(health_devices, &tbw_health);
        }
    }

    fn refresh_tbw(&mut self, disks: &[String]) -> HashMap<String, bool> {
        let mut errors = HashMap::new();
        let mut health_by_disk = HashMap::new();
        for name in disks {
            match query_tbw(name) {
                Ok((Some(value), health)) => {
                    self.data.tbw.insert(name.clone(), value);
                    self.data.smart_errors.remove(name);
                    if let Some(passed) = health {
                        health_by_disk.insert(name.clone(), passed);
                    }
                }
                Ok((None, health)) => {
                    if let Some(passed) = health {
                        health_by_disk.insert(name.clone(), passed);
                    }
                    if !self.data.tbw.contains_key(name) {
                        errors.insert(
                            name.clone(),
                            "Drive does not report a supported lifetime write counter".to_string(),
                        );
                    }
                }
                Err(error) => {
                    if !self.data.tbw.contains_key(name) {
                        errors.insert(name.clone(), error);
                    }
                }
            }
        }
        for (name, error) in errors {
            self.data.smart_errors.insert(name, error);
        }
        health_by_disk
    }

    fn refresh_health(&mut self, disks: &[String], tbw_health: &HashMap<String, bool>) {
        let mut current_alerts = Vec::new();
        let mut failed_names = Vec::new();
        for name in disks {
            let result = match tbw_health.get(name).copied() {
                Some(passed) => Ok(Some(passed)),
                None => query_health(name),
            };
            match result {
                Ok(Some(false)) => {
                    self.data.health_errors.remove(name);
                    current_alerts.push(format!("🚨 /dev/{name} SMART FAILING!"));
                }
                Ok(Some(true)) | Ok(None) => {
                    self.data.health_errors.remove(name);
                }
                Err(error) => {
                    failed_names.push(name.clone());
                    self.data.health_errors.insert(name.clone(), error);
                }
            }
        }
        let unresolved = self
            .data
            .health_alerts
            .iter()
            .filter(|alert| {
                !disks
                    .iter()
                    .any(|name| alert.contains(&format!("/dev/{name} ")))
                    || failed_names
                        .iter()
                        .any(|name| alert.contains(&format!("/dev/{name} ")))
            })
            .cloned();
        current_alerts.extend(unresolved);
        current_alerts.sort();
        current_alerts.dedup();
        self.data.health_alerts = current_alerts;
        self.data.last_health_check_ms = Some(now_ms());
        self.recompute_health_error();
    }
}

fn extract_health_from_json(text: &str) -> Option<bool> {
    let parsed: Value = serde_json::from_str(text).ok()?;
    parsed
        .get("smart_status")
        .and_then(|status| status.get("passed"))
        .and_then(Value::as_bool)
}

fn query_tbw(name: &str) -> Result<(Option<String>, Option<bool>), String> {
    let device = format!("/dev/{name}");
    let mut errors = Vec::new();
    let mut readable = false;
    let mut health_from_json = None;
    for (program, prefix) in smart_commands(&device) {
        for json_output in [true, false] {
            let mut args = prefix.clone();
            // The installed sudo wrapper has a strict allowlist for its
            // arguments. Keep standby avoidance for direct smartctl calls;
            // the wrapper's existing JSON/text forms are deliberately exact.
            args.extend(tbw_arguments(&device, json_output, prefix.is_empty()));
            let output = match run_bounded(program, &args, COMMAND_TIMEOUT) {
                Ok(output) => output,
                Err(error) => {
                    errors.push(error);
                    continue;
                }
            };
            let stdout = String::from_utf8_lossy(&output.stdout);
            if json_output && health_from_json.is_none() {
                health_from_json = extract_health_from_json(&stdout);
            }
            let value = if json_output {
                parse_tbw_json(&stdout)
            } else {
                parse_tbw_text(&stdout)
            };
            if let Some(value) = value {
                return Ok((Some(value), health_from_json));
            }
            let code = output.status.code().unwrap_or(-1);
            if code >= 0 && code & 0x07 == 0 {
                // A successful JSON response without a recognized counter may still have a
                // human-readable counter in the text-mode response, so try the second format.
                readable = true;
                continue;
            }
            let detail = String::from_utf8_lossy(&output.stderr).trim().to_string();
            if !detail.is_empty() {
                errors.push(detail);
            }
        }
    }
    if readable {
        Ok((None, health_from_json))
    } else {
        Err(if errors.is_empty() {
            "SMART data unavailable".into()
        } else {
            errors.join("; ")
        })
    }
}

fn query_health(name: &str) -> Result<Option<bool>, String> {
    let device = format!("/dev/{name}");
    let args = health_wrapper_arguments(&device);
    match run_bounded(SUDO, &args, COMMAND_TIMEOUT) {
        Ok(output) => {
            let stdout = String::from_utf8_lossy(&output.stdout);
            if stdout.trim().is_empty() {
                let stderr = String::from_utf8_lossy(&output.stderr).trim().to_string();
                if standby_was_skipped(output.status.code(), &stderr) {
                    return Ok(None);
                }
                return match udisks_smart_failing(&device) {
                    Some(failing) => Ok(Some(!failing)),
                    None if !stderr.is_empty() => Err(stderr),
                    None => Err(format!(
                        "SMART command returned no data (exit {})",
                        output.status.code().unwrap_or(-1)
                    )),
                };
            }
            let parsed: Value = serde_json::from_str(&stdout)
                .map_err(|err| format!("could not parse SMART response: {err}"))?;
            let status = parsed
                .get("smart_status")
                .and_then(|status| status.get("passed"))
                .and_then(Value::as_bool);
            if status.is_some() {
                Ok(status)
            } else {
                match udisks_smart_failing(&device) {
                    Some(failing) => Ok(Some(!failing)),
                    None => Err("SMART response did not contain smart_status.passed".into()),
                }
            }
        }
        Err(wrapper_error) => match udisks_smart_failing(&device) {
            Some(true) => Ok(Some(false)),
            Some(false) => Ok(Some(true)),
            None => Err(wrapper_error),
        },
    }
}

fn tbw_arguments(device: &str, json_output: bool, avoid_standby_wake: bool) -> Vec<String> {
    let mut args = Vec::new();
    if avoid_standby_wake {
        args.extend(["-n", "standby"].iter().map(|value| value.to_string()));
    }
    if json_output {
        args.push("--json=c".into());
    }
    args.extend(["-a", device].iter().map(|value| value.to_string()));
    args
}

fn health_wrapper_arguments(device: &str) -> Vec<String> {
    ["-n", SMART_WRAPPER, "-n", "standby", "-j", "-H", device]
        .iter()
        .map(|value| value.to_string())
        .collect()
}

fn standby_was_skipped(exit_code: Option<i32>, stderr: &str) -> bool {
    exit_code == Some(2) && stderr.to_ascii_lowercase().contains("standby")
}

fn smart_commands(device: &str) -> Vec<(&'static str, Vec<String>)> {
    let mut commands = Vec::new();
    let sudo_available = program_exists("sudo") || std::path::Path::new(SUDO).is_file();
    let wrapper_available = std::path::Path::new(SMART_WRAPPER).is_file();
    let device_readable = std::fs::OpenOptions::new().read(true).open(device).is_ok();
    if program_exists("smartctl") && (device_readable || !(sudo_available && wrapper_available)) {
        commands.push(("smartctl", Vec::new()));
    }
    if sudo_available {
        commands.push((SUDO, vec!["-n".into(), SMART_WRAPPER.into()]));
    }
    commands
}

fn program_exists(program: &str) -> bool {
    if program.contains('/') {
        return std::path::Path::new(program).is_file();
    }
    std::env::var_os("PATH")
        .into_iter()
        .flat_map(|path| std::env::split_paths(&path).collect::<Vec<_>>())
        .any(|directory| directory.join(program).is_file())
}

fn run_bounded(
    program: &str,
    args: &[String],
    timeout: Duration,
) -> Result<std::process::Output, String> {
    let mut child = Command::new(program)
        .args(args)
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|err| format!("could not run {program}: {err}"))?;
    let start = Instant::now();
    loop {
        match child.try_wait() {
            Ok(Some(_)) => {
                return child
                    .wait_with_output()
                    .map_err(|err| format!("could not collect {program} output: {err}"))
            }
            Ok(None) if start.elapsed() < timeout => thread::sleep(Duration::from_millis(50)),
            Ok(None) => {
                let _ = child.kill();
                let _ = child.wait();
                return Err(format!("{program} timed out after {}s", timeout.as_secs()));
            }
            Err(err) => {
                let _ = child.kill();
                let _ = child.wait();
                return Err(format!("could not wait for {program}: {err}"));
            }
        }
    }
}

fn parse_tbw_json(text: &str) -> Option<String> {
    let data: Value = serde_json::from_str(text).ok()?;
    if let Some(units) = data
        .get("nvme_smart_health_information_log")
        .and_then(|nvme| nvme.get("data_units_written"))
        .and_then(Value::as_u64)
    {
        return Some(format_tib(units.saturating_mul(512_000)));
    }
    let attributes = data.get("ata_smart_attributes")?.get("table")?.as_array()?;
    for attribute in attributes {
        let name = attribute
            .get("name")
            .and_then(Value::as_str)
            .unwrap_or_default()
            .to_ascii_lowercase();
        let id = attribute.get("id").and_then(Value::as_u64);
        let raw = attribute.get("raw")?.get("value").and_then(Value::as_u64)?;
        if id == Some(241) || name.contains("lbas_written") {
            return Some(format_tib(raw.saturating_mul(512)));
        }
        if name.contains("lifetime_writes_gib") {
            return Some(format!("{:.1} TiB", raw as f64 / 1024.0));
        }
    }
    None
}

fn parse_tbw_text(text: &str) -> Option<String> {
    for line in text.lines() {
        if let Some((_, value)) = line.split_once("Data Units Written:") {
            // smartctl appends a bracketed human-readable size (e.g. `[1.0 TB]`)
            // after the raw unit count, so parse only the first numeric token.
            let digits = value
                .split_whitespace()
                .next()
                .unwrap_or_default()
                .replace([',', '.'], "");
            if let Ok(units) = digits.parse::<u64>() {
                return Some(format_tib(units.saturating_mul(512_000)));
            }
        }
        if line.contains("Total_LBAs_Written") {
            if let Some(value) = line
                .split_whitespace()
                .last()
                .map(|value| value.replace([',', '.'], ""))
                .and_then(|value| value.parse::<u64>().ok())
            {
                return Some(format_tib(value.saturating_mul(512)));
            }
        }
    }
    None
}

fn format_tib(bytes: u64) -> String {
    format!("{:.1} TiB", bytes as f64 / 1024_f64.powi(4))
}

fn udisks_smart_failing(device: &str) -> Option<bool> {
    let output = run_bounded(
        "udisksctl",
        &["info".into(), "-b".into(), device.into()],
        COMMAND_TIMEOUT,
    )
    .ok()?;
    let text = String::from_utf8_lossy(&output.stdout);
    text.lines().find_map(|line| {
        line.trim()
            .strip_prefix("SmartFailing:")
            .map(|value| value.trim().eq_ignore_ascii_case("true"))
    })
}

fn parse_health_error_map(summary: &str) -> HashMap<String, String> {
    let mut map = HashMap::new();
    let mut last_key: Option<String> = None;
    for part in summary.split("; ") {
        if let Some(rest) = part.strip_prefix("/dev/") {
            if let Some((name, detail)) = rest.split_once(": ") {
                if !name.is_empty()
                    && name
                        .bytes()
                        .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'-' | b'.'))
                {
                    map.insert(name.to_string(), detail.to_string());
                    last_key = Some(name.to_string());
                    continue;
                }
            }
        }
        if let Some(key) = &last_key {
            if let Some(existing) = map.get_mut(key) {
                existing.push_str("; ");
                existing.push_str(part);
            }
        }
    }
    map
}

fn now_ms() -> u64 {
    rust_common::time::now_epoch_ms()
}

#[cfg(test)]
mod tests {
    use super::{
        format_tib, health_wrapper_arguments, parse_tbw_json, parse_tbw_text, standby_was_skipped,
        tbw_arguments, SmartCache, SmartData, SMART_WRAPPER,
    };
    use std::collections::{BTreeMap, HashMap, HashSet};

    #[test]
    fn parses_nvme_and_ata_write_counters() {
        assert_eq!(
            parse_tbw_json(
                r#"{"nvme_smart_health_information_log":{"data_units_written":2147484}}"#
            )
            .as_deref(),
            Some("1.0 TiB")
        );
        assert_eq!(parse_tbw_json(r#"{"ata_smart_attributes":{"table":[{"id":241,"name":"Total_LBAs_Written","raw":{"value":2147483648}}]}}"#).as_deref(), Some("1.0 TiB"));
        assert_eq!(
            parse_tbw_text("Data Units Written: 2,147,484"),
            Some("1.0 TiB".into())
        );
        assert_eq!(
            parse_tbw_text("Data Units Written:                 2,147,484 [1.09 TB]"),
            Some("1.0 TiB".into())
        );
        assert_eq!(
            parse_tbw_text(
                "  241 Total_LBAs_Written      0x0032   100   100   000    Old_age   Always       -       2,147,483,648"
            ),
            Some("1.0 TiB".into())
        );
        assert_eq!(format_tib(0), "0.0 TiB");
    }

    #[test]
    fn smart_wrapper_arguments_match_its_allowlist() {
        let device = "/dev/nvme0n1";
        assert_eq!(
            health_wrapper_arguments(device),
            ["-n", SMART_WRAPPER, "-n", "standby", "-j", "-H", device].map(str::to_string)
        );
        assert_eq!(
            tbw_arguments(device, true, false),
            ["--json=c", "-a", device].map(str::to_string)
        );
        assert_eq!(
            tbw_arguments(device, false, false),
            ["-a", device].map(str::to_string)
        );
        assert_eq!(
            tbw_arguments(device, true, true),
            ["-n", "standby", "--json=c", "-a", device].map(str::to_string)
        );
    }

    #[test]
    fn standby_smartctl_skip_is_not_reported_as_a_parse_failure() {
        assert!(standby_was_skipped(Some(2), "Device is in STANDBY mode"));
        assert!(!standby_was_skipped(Some(1), "Device is in STANDBY mode"));
        assert!(!standby_was_skipped(Some(2), "permission denied"));
    }

    #[test]
    fn prune_excluded_clears_external_errors_while_preserving_internal_errors() {
        let mut cache = SmartCache::default();
        cache.restore(SmartData {
            tbw: HashMap::from([("sda".into(), "12.0 TiB".into()), ("sdb".into(), "0.1 TiB".into())]),
            smart_errors: HashMap::from([
                ("sda".into(), "unsupported".into()),
                ("sdb".into(), "Drive does not report a supported lifetime write counter".into()),
            ]),
            health_alerts: vec![
                "🚨 /dev/sda SMART FAILING!".into(),
                "🚨 /dev/sdb SMART FAILING!".into(),
            ],
            last_health_check_ms: Some(123),
            health_error: Some("/dev/sda: No such device; /dev/sdb: No such device".into()),
            health_errors: HashMap::new(),
            device_knames: BTreeMap::from([
                ("partuuid:int".into(), vec!["sda".into()]),
                ("partuuid:ext".into(), vec!["sdb".into()]),
            ]),
        });

        let excluded = cache.excluded_knames(
            &[],
            &HashSet::from(["partuuid:ext".into()]),
            &["sda".into()],
            &BTreeMap::new(),
        );
        assert!(excluded.contains("sdb"));
        assert!(!excluded.contains("sda"));

        assert!(cache.prune_excluded(&excluded, &["sda".into()]));
        assert!(!cache.data().tbw.contains_key("sdb"));
        assert!(!cache.data().smart_errors.contains_key("sdb"));
        assert_eq!(cache.data().smart_errors.get("sda").map(String::as_str), Some("unsupported"));
        assert_eq!(cache.data().health_alerts, vec!["🚨 /dev/sda SMART FAILING!".to_string()]);
        assert_eq!(cache.data().health_error.as_deref(), Some("/dev/sda: No such device"));

        // When an internal drive reuses an old external kernel name, it stays monitored.
        let reused = cache.excluded_knames(
            &[],
            &HashSet::from(["partuuid:ext".into()]),
            &["sda".into(), "sdb".into()],
            &BTreeMap::new(),
        );
        assert!(!reused.contains("sdb"));
    }
}
