//! Runtime rules for the focus daemon, loaded from `~/.config/watchers/focus-watcher.json`.
//!
//! Which Kanata layer a window maps to, and which focus combinations deserve a warning, are
//! data, not code: editing that file changes the behaviour without rebuilding anything, and the
//! file is reloaded on save (JSONC — `//` and `/* */` comments plus trailing commas are fine).
//!
//! Matching is case-sensitive and deliberately simple — the shell listener this replaced used
//! `==`, `=~ ^(a|b)$` and `*substring*`, all of which are expressible as "exactly this", "one of
//! these" or "contains this". Rule lists are OR-ed together; rules are tried in file order.

use std::env;
use std::fs;
use std::io::ErrorKind;
use std::path::{Path, PathBuf};
use std::sync::{Arc, RwLock};
use std::time::Duration;

use inotify::{Inotify, WatchMask};
use serde::Deserialize;

use super::rules::FocusState;

/// Directory under `$XDG_CONFIG_HOME` (or `~/.config`) that holds watcher configs.
pub const CONFIG_DIR: &str = "watchers";
const CONFIG_FILE: &str = "focus-watcher.json";

#[derive(Debug, Clone, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct Config {
    /// Kanata control port.
    pub kanata_addr: String,
    /// Where `/tmp/FocusNotifier/*.txt` is published; overridable with FOCUS_WATCHER_STATE_DIR.
    pub state_dir: String,
    /// EasyEffects tri-state file used by the Loud Guard warning.
    pub easyeffects_state_file: String,
    /// Layer used when no rule matches.
    pub default_layer: String,
    /// Tried in order; the first matching rule wins. Missing in the file means "no rules",
    /// not "inherit the shipped ones", so the file is the single source of truth.
    #[serde(default)]
    pub rules: Vec<Rule>,
    /// Independent of layer selection. Missing in the file means "no warnings".
    #[serde(default)]
    pub warnings: Vec<Warning>,
}

#[derive(Debug, Clone, Default, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct Rule {
    /// Layer name as defined in kanata.kbd (`(deflayer <name> ...)`).
    pub layer: String,
    pub caption_contains: Vec<String>,
    pub class_in: Vec<String>,
    pub class_contains: Vec<String>,
    pub pname_in: Vec<String>,
    pub pname_contains: Vec<String>,
}

#[derive(Debug, Clone, Default, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct Warning {
    pub icon: String,
    pub message: String,
    /// EasyEffects modes in which the warning is suppressed.
    pub allowed_easyeffects_modes: Vec<String>,
    pub class_in: Vec<String>,
    pub class_contains: Vec<String>,
    pub pname_in: Vec<String>,
    pub pname_contains: Vec<String>,
}

impl Default for Config {
    /// Mirrors the shipped `watchers/focus-watcher.json`; a unit test keeps the two in sync.
    fn default() -> Self {
        Self {
            kanata_addr: "127.0.0.1:7070".to_string(),
            state_dir: "/tmp/FocusNotifier".to_string(),
            easyeffects_state_file: "/tmp/ee_tristate_mode".to_string(),
            default_layer: "base".to_string(),
            rules: vec![
                Rule {
                    layer: "gaming_calltoarms".to_string(),
                    caption_contains: vec!["CALL TO ARMS".to_string()],
                    ..Rule::default()
                },
                Rule {
                    layer: "gamingnomousebuttons".to_string(),
                    class_in: [
                        "steam_app_393380",
                        "steam_app_2073850",
                        "steam_app_477160",
                        "steam_app_3949040",
                    ]
                    .map(str::to_string)
                    .to_vec(),
                    class_contains: vec!["steam_app_".to_string()],
                    pname_in: ["SquadGame", "ProjectZomboid6"]
                        .map(str::to_string)
                        .to_vec(),
                    ..Rule::default()
                },
                Rule {
                    layer: "gaming".to_string(),
                    class_in: ["Minecraft", "Project Zomboid"]
                        .map(str::to_string)
                        .to_vec(),
                    class_contains: vec!["gamescope".to_string()],
                    pname_in: ["java", "MainThread", "gamescope"]
                        .map(str::to_string)
                        .to_vec(),
                    ..Rule::default()
                },
            ],
            warnings: vec![Warning {
                icon: "audio-volume-high".to_string(),
                message: "DANGER: Loud Guard is OFF!".to_string(),
                allowed_easyeffects_modes: ["MEDIA", "GAMING"].map(str::to_string).to_vec(),
                class_in: vec!["steam_app_393380".to_string()],
                ..Warning::default()
            }],
        }
    }
}

impl Rule {
    pub fn matches(&self, state: &FocusState) -> bool {
        contains_any(&self.caption_contains, &state.wcaption)
            || equals_any(&self.class_in, &state.wclass)
            || contains_any(&self.class_contains, &state.wclass)
            || equals_any(&self.pname_in, &state.pname)
            || contains_any(&self.pname_contains, &state.pname)
    }

    fn has_matcher(&self) -> bool {
        !(self.caption_contains.is_empty()
            && self.class_in.is_empty()
            && self.class_contains.is_empty()
            && self.pname_in.is_empty()
            && self.pname_contains.is_empty())
    }
}

impl Warning {
    pub fn matches(&self, state: &FocusState) -> bool {
        equals_any(&self.class_in, &state.wclass)
            || contains_any(&self.class_contains, &state.wclass)
            || equals_any(&self.pname_in, &state.pname)
            || contains_any(&self.pname_contains, &state.pname)
    }

    pub fn is_suppressed_in(&self, ee_mode: &str) -> bool {
        self.allowed_easyeffects_modes
            .iter()
            .any(|mode| mode == ee_mode)
    }

    fn has_matcher(&self) -> bool {
        !(self.class_in.is_empty()
            && self.class_contains.is_empty()
            && self.pname_in.is_empty()
            && self.pname_contains.is_empty())
    }
}

impl Config {
    /// Reads and validates the config; see [`load`].
    pub fn load() -> Result<Config, String> {
        load()
    }

    /// First matching rule, else `default_layer`.
    pub fn layer_for(&self, state: &FocusState) -> &str {
        self.rules
            .iter()
            .find(|rule| rule.matches(state))
            .map(|rule| rule.layer.as_str())
            .unwrap_or(&self.default_layer)
    }

    /// First warning that applies to this window and is not suppressed by the EasyEffects mode.
    pub fn warning_for<'a>(&'a self, state: &FocusState, ee_mode: &str) -> Option<&'a Warning> {
        self.warnings
            .iter()
            .find(|warning| warning.matches(state) && !warning.is_suppressed_in(ee_mode))
    }

    pub fn validate(&self) -> Result<(), String> {
        if self.default_layer.trim().is_empty() {
            return Err("default_layer must not be empty".to_string());
        }
        for (index, rule) in self.rules.iter().enumerate() {
            if rule.layer.trim().is_empty() {
                return Err(format!("rules[{index}] has no layer"));
            }
            if !rule.has_matcher() {
                return Err(format!(
                    "rules[{index}] ('{}') has no matchers, so it would match every window",
                    rule.layer
                ));
            }
        }
        for (index, warning) in self.warnings.iter().enumerate() {
            if warning.message.trim().is_empty() {
                return Err(format!("warnings[{index}] has no message"));
            }
            if !warning.has_matcher() {
                return Err(format!(
                    "warnings[{index}] ('{}') has no matchers, so it would warn about every window",
                    warning.message
                ));
            }
        }
        Ok(())
    }
}

fn equals_any(candidates: &[String], value: &str) -> bool {
    candidates.iter().any(|candidate| candidate == value)
}

fn contains_any(candidates: &[String], value: &str) -> bool {
    candidates
        .iter()
        .any(|candidate| !candidate.is_empty() && value.contains(candidate.as_str()))
}

/// `$FOCUS_WATCHER_CONFIG`, else `$XDG_CONFIG_HOME/watchers/focus-watcher.json`,
/// else `~/.config/watchers/focus-watcher.json`.
pub fn config_path() -> PathBuf {
    if let Ok(path) = env::var("FOCUS_WATCHER_CONFIG") {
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

/// Reads and validates the config. A missing file falls back to the built-in defaults (which
/// are the shipped rules); a malformed file is an error so the daemon refuses to guess.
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

/// JSONC: `//` and `/* */` comments and trailing commas are allowed, so the rules can be
/// annotated with which game is which. Syntax and serde errors both carry line/column.
pub fn parse(text: &str) -> Result<Config, String> {
    let config: Config = jsonc_parser::parse_to_serde_value(text, &Default::default())
        .map_err(|err| err.to_string())?;
    config.validate()?;
    Ok(config)
}

/// Holds the rules in use. The daemon swaps in a new set when the file changes; every focus
/// event takes a cheap snapshot instead of holding a lock.
pub struct ConfigStore {
    current: RwLock<Arc<Config>>,
}

impl ConfigStore {
    pub fn new(config: Config) -> Self {
        Self {
            current: RwLock::new(Arc::new(config)),
        }
    }

    pub fn snapshot(&self) -> Arc<Config> {
        self.current
            .read()
            .unwrap_or_else(|poisoned| poisoned.into_inner())
            .clone()
    }

    fn replace(&self, config: Config) {
        let mut current = self
            .current
            .write()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        *current = Arc::new(config);
    }
}

/// Applies edits to the config file without restarting the daemon.
pub fn spawn_reload_watcher(store: Arc<ConfigStore>) {
    std::thread::spawn(move || {
        if let Err(err) = watch_and_reload(&store) {
            eprintln!("watchers: focus config watcher stopped: {err}");
        }
    });
}

fn watch_and_reload(store: &Arc<ConfigStore>) -> Result<(), String> {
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
    reload_into(store, &path);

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
        reload_into(store, &path);
    }
}

fn wait_for_watch(inotify: &Inotify, dir: &Path) -> Result<(), String> {
    loop {
        if dir.is_dir() {
            add_watch(inotify, dir)?;
            return Ok(());
        }
        std::thread::sleep(Duration::from_secs(2));
    }
}

/// Reads the file again and swaps the rules in. Anything short of a valid file leaves the rules
/// in use untouched: a half-saved or briefly missing file must never silently reset the layers.
fn reload_into(store: &ConfigStore, path: &Path) {
    let text = match fs::read_to_string(path) {
        Ok(text) => text,
        Err(err) if err.kind() == ErrorKind::NotFound => {
            eprintln!(
                "watchers: {} is missing, keeping previous focus rules",
                path.display()
            );
            return;
        }
        Err(err) => {
            eprintln!(
                "watchers: could not read {}: {err}; keeping previous focus rules",
                path.display()
            );
            return;
        }
    };

    match parse(&text) {
        Ok(config) => {
            store.replace(config);
            eprintln!("watchers: reloaded focus rules from {}", path.display());
        }
        Err(err) => eprintln!(
            "watchers: {}: {err}; keeping previous focus rules",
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

#[cfg(test)]
mod tests {
    use super::*;

    fn state(pname: &str, wclass: &str, wcaption: &str) -> FocusState {
        FocusState {
            pid: Some(42),
            pname: pname.to_string(),
            wclass: wclass.to_string(),
            wcaption: wcaption.to_string(),
            ..Default::default()
        }
    }

    #[test]
    fn accepts_jsonc_comments_and_trailing_commas() {
        let config = parse(
            r#"
            // which game is which
            {
                "default_layer": "base", /* base layer */
                "rules": [
                    {
                        "layer": "gaming_calltoarms",
                        "caption_contains": ["CALL TO ARMS"], // Call to Arms
                    },
                ],
            }
            "#,
        )
        .expect("JSONC must be accepted");

        assert_eq!(config.rules.len(), 1);
        assert_eq!(
            config.layer_for(&state("x", "y", "CALL TO ARMS - GATES OF HELL")),
            "gaming_calltoarms"
        );
        assert_eq!(config.layer_for(&state("konsole", "konsole", "")), "base");
    }

    #[test]
    fn syntax_errors_report_a_line_and_column() {
        let err = parse("{\n  \"rules\": [ { \"layer\": } ]\n}").unwrap_err();
        assert!(err.contains("line 2"), "unexpected error: {err}");
        assert!(err.contains("column"), "unexpected error: {err}");
    }

    #[test]
    fn call_to_arms_wins_over_everything() {
        let s = state("java", "steam_app_393380", "CALL TO ARMS - GATES OF HELL");
        assert_eq!(Config::default().layer_for(&s), "gaming_calltoarms");
    }

    #[test]
    fn squad_uses_raw_mouse_button_layer() {
        let config = Config::default();
        assert_eq!(
            config.layer_for(&state("SquadGame", "steam_app_393380", "Squad")),
            "gamingnomousebuttons"
        );
        assert_eq!(
            config.layer_for(&state("ProjectZomboid6", "", "")),
            "gamingnomousebuttons"
        );
        assert_eq!(
            config.layer_for(&state("anything", "steam_app_999", "")),
            "gamingnomousebuttons"
        );
    }

    #[test]
    fn java_and_gamescope_use_regular_gaming_layer() {
        let config = Config::default();
        assert_eq!(config.layer_for(&state("java", "Minecraft", "")), "gaming");
        assert_eq!(
            config.layer_for(&state("gamescope", "someclass", "")),
            "gaming"
        );
        assert_eq!(config.layer_for(&state("MainThread", "foo", "")), "gaming");
    }

    #[test]
    fn desktop_uses_base_layer() {
        let config = Config::default();
        assert_eq!(config.layer_for(&state("konsole", "konsole", "~")), "base");
        assert_eq!(config.layer_for(&state("", "", "")), "base");
    }

    #[test]
    fn loud_guard_warning_only_for_squad_without_media_profile() {
        let config = Config::default();
        let squad = state("SquadGame", "steam_app_393380", "Squad");
        assert!(config.warning_for(&squad, "OFF").is_some());
        assert!(config.warning_for(&squad, "").is_some());
        assert!(config.warning_for(&squad, "GAMING").is_none());
        assert!(config.warning_for(&squad, "MEDIA").is_none());
        assert!(config
            .warning_for(&state("x", "steam_app_1", ""), "OFF")
            .is_none());
    }

    #[test]
    fn warnings_are_reported_with_their_configured_text() {
        let config = Config::default();
        let warning = config
            .warning_for(&state("SquadGame", "steam_app_393380", ""), "OFF")
            .expect("Squad should warn");
        assert_eq!(warning.message, "DANGER: Loud Guard is OFF!");
        assert_eq!(warning.icon, "audio-volume-high");
    }

    #[test]
    fn a_custom_config_replaces_the_rules_entirely() {
        let config = parse(
            r#"{
                "default_layer": "base",
                "rules": [
                    { "layer": "gaming", "class_in": ["osu"], "pname_contains": ["wine"] }
                ]
            }"#,
        )
        .expect("minimal config should parse");

        assert_eq!(config.layer_for(&state("x", "osu", "")), "gaming");
        assert_eq!(
            config.layer_for(&state("wine64-preloader", "", "")),
            "gaming"
        );
        // The shipped Squad rule is gone: rules come from the file, not the binary.
        assert_eq!(
            config.layer_for(&state("SquadGame", "steam_app_393380", "")),
            "base"
        );
        assert!(config
            .warning_for(&state("SquadGame", "steam_app_393380", ""), "OFF")
            .is_none());
        assert_eq!(config.kanata_addr, "127.0.0.1:7070");
    }

    #[test]
    fn config_path_defaults_to_the_xdg_config_home() {
        // Only asserts the shape: the environment is shared with the rest of the test run.
        let path = config_path();
        assert!(
            path.ends_with("watchers/focus-watcher.json"),
            "{}",
            path.display()
        );
    }

    #[test]
    fn rejecting_rules_that_match_everything() {
        assert!(parse(r#"{ "rules": [ { "layer": "gaming" } ] }"#).is_err());
    }

    #[test]
    fn unknown_keys_are_an_error_instead_of_being_ignored() {
        let err = parse(r#"{ "rulez": [] }"#).unwrap_err();
        assert!(err.contains("rulez"), "unexpected error: {err}");
    }
}
