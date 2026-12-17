//! Runtime rules for the SSD write-churn watcher, loaded from
//! `~/.config/watchers/disk-io-watcher.json`.
//!
//! Which mounts are watched, the sustained write rate that counts as churn and the
//! recording cooldown all live here, so tuning them never needs a rebuild -- the daemon
//! reloads the file when it is saved (JSONC: `//` and `/* */` comments and trailing commas
//! are allowed).

use std::env;
use std::fs;
use std::io::ErrorKind;
use std::path::{Path, PathBuf};
use std::sync::{Arc, OnceLock, RwLock};
use std::time::Duration;

use inotify::{Inotify, WatchMask};
use serde::Deserialize;

/// Directory under `$XDG_CONFIG_HOME` (or `~/.config`) that holds watcher configs.
pub const CONFIG_DIR: &str = "watchers";
const CONFIG_FILE: &str = "disk-io-watcher.json";

#[derive(Debug, Clone, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct Config {
    /// Mount points whose backing block devices are watched (btrfs and ext4 alike).
    pub mounts: Vec<String>,
    /// Extra block devices to count, e.g. the other members of a multi-device btrfs.
    #[serde(default)]
    pub devices: Vec<String>,
    /// Seconds between io.stat samples. The thread sleeps in poll() between them.
    pub interval_secs: u64,
    /// Sliding window the sustained rate is measured over.
    pub window_secs: u64,
    /// Warn when one app sustains at least this many MiB/min over the window.
    pub warn_mb_per_min: u64,
    pub warn_min_mb: u64, // <-- Add: minimum total MB written before warning
    pub cooldown_secs: u64,
    /// Case-insensitive substrings or glob patterns (`*`, `?`) of the cgroup path (or unit
    /// name when the pattern has no `/`) that disable warnings (e.g. `"system.slice/docker"`,
    /// `"*qbittorrent*"`).
    pub ignore: Vec<String>,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            mounts: ["/"].map(str::to_string).to_vec(),
            devices: Vec::new(),
            interval_secs: 10,
            window_secs: 60,
            warn_mb_per_min: 300,
            warn_min_mb: 1000, // <-- e.g. 1000 MB (1 GB) threshold
            cooldown_secs: 600,
            ignore: ["qbittorrent"].map(str::to_string).to_vec(),
        }
    }
}

impl Config {
    pub fn validate(&self) -> Result<(), String> {
        if self.mounts.is_empty() && self.devices.is_empty() {
            return Err("mounts or devices must name at least one filesystem".to_string());
        }
        if self.mounts.iter().any(|mount| mount.trim().is_empty())
            || self.devices.iter().any(|device| device.trim().is_empty())
        {
            return Err("mounts and devices entries must not be empty".to_string());
        }
        if self.interval_secs == 0 || self.interval_secs > 3600 {
            return Err(format!(
                "interval_secs must be between 1 and 3600 (got {})",
                self.interval_secs
            ));
        }
        if self.window_secs < self.interval_secs {
            return Err(format!(
                "window_secs must be at least interval_secs ({} < {})",
                self.window_secs, self.interval_secs
            ));
        }
        if self.warn_mb_per_min == 0 {
            return Err("warn_mb_per_min must be greater than 0".to_string());
        }
        if self.cooldown_secs == 0 {
            return Err("cooldown_secs must be greater than 0".to_string());
        }
        Ok(())
    }

    pub fn is_ignored(&self, unit: &str) -> bool {
        self.ignore
            .iter()
            .any(|pattern| matches_ignore_pattern(unit, pattern))
    }
}

fn matches_ignore_pattern(unit: &str, pattern: &str) -> bool {
    if pattern.is_empty() {
        return false;
    }
    let unit_lower = unit.to_lowercase();
    let pat_lower = pattern.to_lowercase();
    if pat_lower.contains('*') || pat_lower.contains('?') {
        if glob_match(&pat_lower, &unit_lower) {
            return true;
        }
        if !pat_lower.contains('/') {
            if let Some(unit_name) = unit_lower.rsplit('/').next() {
                return glob_match(&pat_lower, unit_name);
            }
        }
        false
    } else {
        unit_lower.contains(&pat_lower)
    }
}

fn glob_match(pattern: &str, text: &str) -> bool {
    let pat: Vec<char> = pattern.chars().collect();
    let txt: Vec<char> = text.chars().collect();
    let (mut pi, mut ti) = (0usize, 0usize);
    let mut star_pi: Option<usize> = None;
    let mut star_ti = 0usize;

    while ti < txt.len() {
        if pi < pat.len() && (pat[pi] == '?' || pat[pi] == txt[ti]) {
            pi += 1;
            ti += 1;
        } else if pi < pat.len() && pat[pi] == '*' {
            star_pi = Some(pi);
            star_ti = ti;
            pi += 1;
        } else if let Some(sp) = star_pi {
            pi = sp + 1;
            star_ti += 1;
            ti = star_ti;
        } else {
            return false;
        }
    }

    while pi < pat.len() && pat[pi] == '*' {
        pi += 1;
    }
    pi == pat.len()
}

/// `$DISK_IO_WATCHER_CONFIG`, else `$XDG_CONFIG_HOME/watchers/disk-io-watcher.json`,
/// else `~/.config/watchers/disk-io-watcher.json`.
pub fn config_path() -> PathBuf {
    if let Ok(path) = env::var("DISK_IO_WATCHER_CONFIG") {
        if !path.is_empty() {
            return PathBuf::from(path);
        }
    }
    let base = env::var("XDG_CONFIG_HOME")
        .ok()
        .filter(|dir| !dir.is_empty())
        .map(PathBuf::from)
        .or_else(|| {
            env::var("HOME")
                .ok()
                .filter(|home| !home.is_empty())
                .map(|home| PathBuf::from(home).join(".config"))
        })
        .unwrap_or_else(|| PathBuf::from(".config"));
    base.join(CONFIG_DIR).join(CONFIG_FILE)
}

/// Reads and validates the config. A missing file falls back to the built-in defaults;
/// a malformed file is an error so the daemon refuses to guess.
pub fn load() -> Result<Config, String> {
    let path = config_path();
    let text = match fs::read_to_string(&path) {
        Ok(text) => text,
        Err(err) if err.kind() == ErrorKind::NotFound => {
            eprintln!(
                "watchers: {} not found; using built-in defaults",
                path.display()
            );
            return Ok(Config::default());
        }
        Err(err) => return Err(format!("{}: {err}", path.display())),
    };
    parse(&text).map_err(|err| format!("{}: {err}", path.display()))
}

/// JSONC: comments and trailing commas are allowed, and syntax/serde errors carry line/column.
pub fn parse(text: &str) -> Result<Config, String> {
    let config: Config = jsonc_parser::parse_to_serde_value(text, &Default::default())
        .map_err(|err| err.to_string())?;
    config.validate()?;
    Ok(config)
}

/// Loaded once per process: the daemon and the `once` CLI consult the same rules.
pub fn init() -> Result<(), String> {
    let config = load()?;
    let _ = CONFIG.set(RwLock::new(Arc::new(config)));
    Ok(())
}

/// The rules currently in use. Cheap to call: it clones an `Arc`, never holds a lock across
/// work, and the daemon swaps in a new set when the file changes.
pub fn config() -> Arc<Config> {
    CONFIG
        .get_or_init(|| {
            let config = load().unwrap_or_else(|err| {
                eprintln!("watchers: {err}; using built-in defaults");
                Config::default()
            });
            RwLock::new(Arc::new(config))
        })
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .clone()
}

fn replace(config: Config) {
    if let Some(lock) = CONFIG.get() {
        let mut current = lock
            .write()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        *current = Arc::new(config);
    }
}

/// Applies edits to the config file without restarting the daemon.
pub fn spawn_reload_watcher() {
    std::thread::spawn(|| {
        if let Err(err) = watch_and_reload() {
            eprintln!("watchers: diskio config watcher stopped: {err}");
        }
    });
}

fn watch_and_reload() -> Result<(), String> {
    let path = config_path();
    let file_name = path
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_else(|| "config.json".to_string());
    let dir = path
        .parent()
        .unwrap_or_else(|| Path::new("."))
        .to_path_buf();
    let mut inotify = Inotify::init().map_err(|err| format!("could not start inotify: {err}"))?;
    wait_for_watch(&inotify, &dir)?;
    // The directory may only have been created after config::init() (setup-symlinks.sh
    // starts the service in phase 1 and links ~/.config/watchers/disk-io-watcher.json in phase 2), so
    // load the rules now that a watch exists instead of waiting for the first edit.
    reload_into(&path);
    let mut buffer = [0u8; 4096];
    loop {
        {
            let events = inotify
                .read_events_blocking(&mut buffer)
                .map_err(|err| format!("could not read config events: {err}"))?;
            let mut reload = false;
            let mut directory_replaced = false;
            for event in events {
                if event.mask.intersects(
                    inotify::EventMask::IGNORED
                        | inotify::EventMask::DELETE_SELF
                        | inotify::EventMask::MOVE_SELF,
                ) {
                    directory_replaced = true;
                    continue;
                }
                let name = event
                    .name
                    .map(|name| name.to_string_lossy().into_owned())
                    .unwrap_or_default();
                if name.is_empty() || name == file_name {
                    reload = true;
                }
            }
            if directory_replaced {
                // ~/.config/watchers can be a symlink into the sync store; if it was
                // replaced, re-establish the watch instead of silently going deaf.
                std::thread::sleep(Duration::from_millis(250));
                wait_for_watch(&inotify, &dir)?;
                reload = true;
            }
            if !reload {
                continue;
            }
        }
        // Let the editor finish writing (most do a truncate/write/rename dance).
        std::thread::sleep(Duration::from_millis(120));
        reload_into(&path);
    }
}

/// Waits for the config directory to exist before installing the watch. A missing directory
/// is normal during setup (the service comes up before phase 2 links the config), so the
/// thread must not die; it sleeps at zero CPU until the directory appears.
fn wait_for_watch(inotify: &Inotify, dir: &Path) -> Result<(), String> {
    let mut waiting = false;
    loop {
        if dir.is_dir() {
            add_watch(inotify, dir)?;
            if waiting {
                eprintln!(
                    "watchers: {} is back; watching for diskio rule changes",
                    dir.display()
                );
            }
            return Ok(());
        }
        if !waiting {
            eprintln!(
                "watchers: waiting for {} to exist before watching diskio rules",
                dir.display()
            );
            waiting = true;
        }
        std::thread::sleep(Duration::from_secs(2));
    }
}

/// Reads the file again and swaps the rules in. Anything short of a valid file leaves the
/// rules in use untouched: a half-saved file must never change what counts as churn.
fn reload_into(path: &Path) {
    let text = match fs::read_to_string(path) {
        Ok(text) => text,
        Err(err) if err.kind() == ErrorKind::NotFound => {
            eprintln!(
                "watchers: {} is missing, keeping previous diskio rules",
                path.display()
            );
            return;
        }
        Err(err) => {
            eprintln!(
                "watchers: could not read {}: {err}; keeping previous diskio rules",
                path.display()
            );
            return;
        }
    };
    match parse(&text) {
        Ok(config) => {
            replace(config);
            eprintln!("watchers: reloaded {}", path.display());
        }
        Err(err) => eprintln!(
            "watchers: {}: {err}; keeping previous diskio rules",
            path.display()
        ),
    }
}

fn add_watch(inotify: &Inotify, dir: &Path) -> Result<(), String> {
    inotify
        .watches()
        .add(
            dir,
            WatchMask::MODIFY
                | WatchMask::CLOSE_WRITE
                | WatchMask::CREATE
                | WatchMask::DELETE
                | WatchMask::MOVED_TO
                | WatchMask::MOVED_FROM
                | WatchMask::DELETE_SELF
                | WatchMask::MOVE_SELF
                | WatchMask::ONLYDIR,
        )
        .map_err(|err| format!("could not watch {}: {err}", dir.display()))?;
    Ok(())
}

static CONFIG: OnceLock<RwLock<Arc<Config>>> = OnceLock::new();

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn accepts_jsonc_comments_and_trailing_commas() {
        let config = parse(
            r#"
// SSDs to watch
{
    "mounts": ["/", "/mnt/example-volume",], /* multiple filesystems */
    "warn_mb_per_min": 100, // stricter threshold
}
"#,
        )
        .expect("JSONC must be accepted");
        assert_eq!(config.warn_mb_per_min, 100);
        assert_eq!(config.interval_secs, 10);
        assert_eq!(config.window_secs, 60);
    }

    #[test]
    fn a_custom_config_replaces_the_lists_entirely() {
        let config = parse(
            r#"{
    "mounts": ["/scratch"],
    "ignore": ["system.slice/docker"],
    "warn_mb_per_min": 50
}"#,
        )
        .expect("minimal config should parse");
        assert_eq!(config.mounts, vec!["/scratch".to_string()]);
        assert_eq!(config.ignore, vec!["system.slice/docker".to_string()]);
        assert!(config.devices.is_empty());
        assert_eq!(config.cooldown_secs, 600);
    }

    #[test]
    fn invalid_values_are_rejected() {
        assert!(parse(r#"{ "mounts": [], "devices": [] }"#).is_err());
        assert!(parse(r#"{ "interval_secs": 0 }"#).is_err());
        assert!(parse(r#"{ "interval_secs": 7200 }"#).is_err());
        assert!(parse(r#"{ "window_secs": 5, "interval_secs": 10 }"#).is_err());
        assert!(parse(r#"{ "warn_mb_per_min": 0 }"#).is_err());
        assert!(parse(r#"{ "cooldown_secs": 0 }"#).is_err());
        assert!(parse(r#"{ "mounts": [""] }"#).is_err());
    }

    #[test]
    fn unknown_keys_are_an_error_instead_of_being_ignored() {
        let err = parse(r#"{ "mount": ["/"] }"#).unwrap_err();
        assert!(err.contains("mount"), "unexpected error: {err}");
    }

    #[test]
    fn syntax_errors_report_a_line_and_column() {
        let err = parse("{\n\"interval_secs\": ,\n}").unwrap_err();
        assert!(err.contains("line 2"), "unexpected error: {err}");
        assert!(err.contains("column"), "unexpected error: {err}");
    }

    #[test]
    fn config_path_defaults_to_the_xdg_config_home() {
        let path = config_path();
        assert!(
            path.ends_with("watchers/disk-io-watcher.json"),
            "{}",
            path.display()
        );
    }

    #[test]
    fn ignore_matches_case_insensitively_with_substrings_and_globs() {
        let qbit_unit = "user.slice/user-1000.slice/user@1000.service/app.slice/app-org.qbittorrent.qBittorrent@c67a6ed012f84cd2acb92594e38c0085.service";
        let firefox_unit =
            "user.slice/user-1000.slice/user@1000.service/app.slice/app-firefox-1234.scope";
        let docker_unit = "system.slice/docker.service";

        let defaults = Config::default();
        assert!(defaults.is_ignored(qbit_unit));
        assert!(!defaults.is_ignored(firefox_unit));

        let glob_cfg =
            parse(r#"{ "ignore": ["*qBittorrent*", "system.slice/docker*.service"] }"#).unwrap();
        assert!(glob_cfg.is_ignored(qbit_unit));
        assert!(glob_cfg.is_ignored(docker_unit));
        assert!(!glob_cfg.is_ignored(firefox_unit));

        let basename_glob_cfg =
            parse(r#"{ "ignore": ["app-org.qbittorrent.*", "app-?irefox-*.scope"] }"#).unwrap();
        assert!(basename_glob_cfg.is_ignored(qbit_unit));
        assert!(basename_glob_cfg.is_ignored(firefox_unit));
        assert!(!basename_glob_cfg.is_ignored(docker_unit));

        let substring_cfg = parse(r#"{ "ignore": ["QBITTORRENT", ""] }"#).unwrap();
        assert!(substring_cfg.is_ignored(qbit_unit));
        assert!(!substring_cfg.is_ignored(firefox_unit));

        let empty_override = parse(r#"{ "ignore": [] }"#).unwrap();
        assert!(!empty_override.is_ignored(qbit_unit));
    }
}
