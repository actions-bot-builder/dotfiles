//! Runtime rules for the audio daemon, loaded from `~/.config/watchers/app-watcher.json`.
//!
//! Which applications get auto-muted, which ones are exempt, the volume step and the timing
//! constants all live here, so tuning them never needs a rebuild — the daemon reloads the file
//! when it is saved (JSONC: `//` and `/* */` comments and trailing commas are allowed).
//!
//! Names are matched the way the bash daemon did it: `mute_targets` and `exceptions` are
//! substrings of the process/window name, which is why short entries like `java` still catch
//! `java_pacat`.

use std::env;
use std::fs;
use std::io::ErrorKind;
use std::path::{Path, PathBuf};
use std::sync::{Arc, OnceLock, RwLock};
use std::time::Duration;

use inotify::{Inotify, WatchMask};
use serde::Deserialize;

use super::focus::Focus;

/// Directory under `$XDG_CONFIG_HOME` (or `~/.config`) that holds `config.json`.
pub const CONFIG_DIR: &str = "watchers";
const DATA_DIR: &str = "watchers";
const CONFIG_FILE: &str = "app-watcher.json";

#[derive(Debug, Clone, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct Config {
    /// Where app-watcher reads the FocusNotifier state; overridable with FOCUS_WATCHER_STATE_DIR.
    pub state_dir: String,
    /// Where per-app mute locks live; overridable with APP_WATCHER_LOCK_DIR.
    pub mute_lock_dir: String,
    /// Streams whose process name contains any of these are muted while unfocused. Missing in
    /// the file is a validation error rather than a silent fallback to the shipped list.
    #[serde(default)]
    pub mute_targets: Vec<String>,
    #[serde(default)]
    pub exceptions: Exceptions,
    /// Volume step in percent for `vol+`/`vol-`.
    pub volume_step: u8,
    /// How long a target must stay unfocused before it is muted.
    pub mute_grace_ms: u64,
    /// How long a mute/unmute command is trusted before reacting to the server again.
    pub issue_guard_ms: u64,
    /// How long rofi may take to take focus before it is treated as abandoned.
    pub rofi_timeout_ms: u64,
    /// Delays for the retried "turn off Do Not Disturb" calls when a fullscreen game is focused;
    /// an empty list disables those retries.
    #[serde(default)]
    pub dnd_retry_delays_ms: Vec<u64>,
    /// EasyEffects tri-state file. Read so the playback rules never re-apply a mode that is
    /// already active (a manual toggle is not overridden on the next stream event).
    pub easyeffects_state_file: String,
    /// Playback-driven mode switching; see [`AudioModes`].
    pub audio_modes: AudioModes,
    /// Periodic hydration reminder configuration.
    #[serde(default)]
    pub hydration: HydrationConfig,
}

/// Periodic hydration reminder settings.
#[derive(Debug, Clone, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct HydrationConfig {
    /// Interval in minutes between hydration reminders.
    pub interval_min: u64,
    /// File path to the hydration icon for the system tray.
    pub icon_path: String,
}

fn default_hydration_icon_path() -> String {
    let runtime_override = env::var_os("WATCHERS_HYDRATION_ICON").map(PathBuf::from);
    let xdg_data_home = env::var_os("XDG_DATA_HOME").map(PathBuf::from);
    let home = env::var_os("HOME").map(PathBuf::from);
    hydration_icon_path(
        runtime_override.as_deref(),
        xdg_data_home.as_deref(),
        home.as_deref(),
    )
    .to_string_lossy()
    .into_owned()
}

fn hydration_icon_path(
    runtime_override: Option<&Path>,
    xdg_data_home: Option<&Path>,
    home: Option<&Path>,
) -> PathBuf {
    if let Some(path) = runtime_override.filter(|path| !path.as_os_str().is_empty()) {
        return path.to_path_buf();
    }

    let data_home = xdg_data_home
        .filter(|path| path.is_absolute())
        .map(Path::to_path_buf)
        .or_else(|| home.map(|path| path.join(".local/share")))
        .unwrap_or_else(|| PathBuf::from(".local/share"));
    data_home.join(DATA_DIR).join("water-bottle.svg")
}

impl Default for HydrationConfig {
    fn default() -> Self {
        Self {
            interval_min: 30,
            icon_path: default_hydration_icon_path(),
        }
    }
}

/// Switches the EasyEffects mode while a matching application is playing sound.
///
/// A stream counts as playing when the server reports it un-corked and un-muted, so "mpv is
/// paused" needs no per-application knowledge: mpv corks its stream on pause and PulseAudio
/// reports that as a `Changed` event.
#[derive(Debug, Clone, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct AudioModes {
    /// `false` leaves the mode alone entirely, including while something is playing.
    pub enabled: bool,
    /// Mode applied when nothing matches ("regular mode").
    pub default: String,
    /// How long the desired mode must stay put before it is applied, so pausing for a second or
    /// seeking does not bounce the DSP chain.
    pub settle_ms: u64,
    /// When multiple streams are playing and would select different modes, do not switch.
    /// Keep the current mode until only one stream (or streams mapping to the same mode) remains.
    #[serde(default)]
    pub wait_for_single_source: bool,
    /// Tried in file order; the first rule that matches an actively playing stream wins.
    #[serde(default)]
    pub rules: Vec<AudioModeRule>,
}

/// One playback rule. All matchers are OR-ed, like the focus rules: the rule fires when any
/// populated list matches, so `{ "mode": "MEDIA", "pname_in": ["mpv"] }` reads as
/// "mpv is playing". Listing several fields is how a player is caught whether or not it reports
/// its PID (`app_name` still says `mpv`).
#[derive(Debug, Clone, Default, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct AudioModeRule {
    /// EasyEffects mode to apply, as defined by `toggle_easyeffects.sh`.
    pub mode: String,
    /// Process name (`/proc/<pid>/comm`) of the stream's owner.
    pub pname_in: Vec<String>,
    pub pname_contains: Vec<String>,
    /// `application.process.binary` from the stream.
    pub binary_in: Vec<String>,
    pub binary_contains: Vec<String>,
    /// `application.name` from the stream.
    pub app_name_in: Vec<String>,
    pub app_name_contains: Vec<String>,
    /// Window class of the focused window, only known when the playing application is the one
    /// holding focus (a background player has no window state here).
    pub class_in: Vec<String>,
    pub class_contains: Vec<String>,
    /// Window name, same visibility rule as `class_in`.
    pub name_in: Vec<String>,
    pub name_contains: Vec<String>,
}

#[derive(Debug, Clone, Default, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct Exceptions {
    /// Substrings of the process name that disable mute handling entirely.
    pub pname: Vec<String>,
    /// Substrings of the window class that disable mute handling entirely.
    pub wclass: Vec<String>,
}

impl Default for Config {
    /// Mirrors the shipped `watchers/app-watcher.json`; a unit test keeps the two in sync.
    fn default() -> Self {
        Self {
            state_dir: "/tmp/FocusNotifier".to_string(),
            mute_lock_dir: "/tmp/AppMuted".to_string(),
            mute_targets: [
                "hl2_linux",
                "Left 4 Dead 2",
                "java",
                "Minecraft",
                "call_to_arms.ex",
            ]
            .map(str::to_string)
            .to_vec(),
            exceptions: Exceptions {
                pname: ["hl2_linux", "gamescope"].map(str::to_string).to_vec(),
                wclass: ["Left 4 Dead 2", "Europa Universalis IV", "gamescope"]
                    .map(str::to_string)
                    .to_vec(),
            },
            volume_step: 15,
            mute_grace_ms: 0,
            issue_guard_ms: 500,
            rofi_timeout_ms: 2000,
            dnd_retry_delays_ms: vec![200, 1000, 3000],
            easyeffects_state_file: "/tmp/ee_tristate_mode".to_string(),
            audio_modes: AudioModes::default(),
            hydration: HydrationConfig::default(),
        }
    }
}

impl Default for AudioModes {
    /// Mirrors the shipped `watchers/app-watcher.json`; `#[serde(default)]` fills a section that
    /// only overrides some keys from here.
    fn default() -> Self {
        Self {
            enabled: false,
            default: "OFF".to_string(),
            settle_ms: 250,
            wait_for_single_source: false,
            rules: vec![
                AudioModeRule {
                    mode: "MEDIA".to_string(),
                    pname_in: ["mpv", "mpv-browser"].map(str::to_string).to_vec(),
                    app_name_in: ["mpv"].map(str::to_string).to_vec(),
                    ..AudioModeRule::default()
                },
                AudioModeRule {
                    mode: "MEDIA".to_string(),
                    pname_in: ["chrome", "chromium", "firefox", "google-chrome-stable"]
                        .map(str::to_string)
                        .to_vec(),
                    app_name_in: [
                        "Google Chrome",
                        "Chrome",
                        "Chromium",
                        "Firefox",
                        "chrome",
                        "chromium",
                        "firefox",
                    ]
                    .map(str::to_string)
                    .to_vec(),
                    binary_in: ["chrome", "chromium", "firefox"]
                        .map(str::to_string)
                        .to_vec(),
                    ..AudioModeRule::default()
                },
            ],
        }
    }
}

impl Config {
    pub fn validate(&self) -> Result<(), String> {
        if self.volume_step == 0 || self.volume_step > 100 {
            return Err(format!(
                "volume_step must be between 1 and 100 (got {})",
                self.volume_step
            ));
        }
        if self
            .mute_targets
            .iter()
            .all(|target| target.trim().is_empty())
        {
            return Err("mute_targets must name at least one application".to_string());
        }
        if self.dnd_retry_delays_ms.contains(&0) {
            return Err("dnd_retry_delays_ms entries must be greater than 0".to_string());
        }
        if self.state_dir.trim().is_empty() || self.mute_lock_dir.trim().is_empty() {
            return Err("state_dir and mute_lock_dir must not be empty".to_string());
        }
        if self.easyeffects_state_file.trim().is_empty() {
            return Err("easyeffects_state_file must not be empty".to_string());
        }
        if self.hydration.interval_min == 0 {
            return Err("hydration.interval_min must be greater than 0".to_string());
        }
        if self.hydration.icon_path.trim().is_empty() {
            return Err("hydration.icon_path must not be empty".to_string());
        }
        self.audio_modes.validate()
    }

    pub fn is_mute_target(&self, comm: &str) -> bool {
        self.mute_targets
            .iter()
            .any(|target| !target.is_empty() && comm.contains(target.as_str()))
    }

    pub fn is_exception(&self, focus: &Focus) -> bool {
        self.exceptions
            .pname
            .iter()
            .any(|name| !name.is_empty() && focus.pname.contains(name.as_str()))
            || self
                .exceptions
                .wclass
                .iter()
                .any(|name| !name.is_empty() && focus.wclass.contains(name.as_str()))
    }
}

impl AudioModes {
    fn validate(&self) -> Result<(), String> {
        if self.default.trim().is_empty() {
            return Err("audio_modes.default must name the mode to fall back to".to_string());
        }
        if self.settle_ms > 5000 {
            return Err(format!(
                "audio_modes.settle_ms must be at most 5000 (got {})",
                self.settle_ms
            ));
        }
        for (index, rule) in self.rules.iter().enumerate() {
            if rule.mode.trim().is_empty() {
                return Err(format!("audio_modes.rules[{index}] has no mode"));
            }
            if !rule.has_matcher() {
                return Err(format!(
                    "audio_modes.rules[{index}] ('{}') has no matchers, so it would match every stream",
                    rule.mode
                ));
            }
        }
        Ok(())
    }
}

impl AudioModeRule {
    /// Matches the stream's identity plus the focused window's class/name, which are empty when
    /// the playing application is not the one holding focus.
    ///
    /// Every matcher is OR-ed, mirroring the focus rules: a stream that reports no PID still
    /// matches through `app_name`.
    pub fn matches(
        &self,
        pname: &str,
        binary: &str,
        app_name: &str,
        wclass: &str,
        wname: &str,
    ) -> bool {
        equals_any(&self.pname_in, pname)
            || contains_any(&self.pname_contains, pname)
            || equals_any(&self.binary_in, binary)
            || contains_any(&self.binary_contains, binary)
            || equals_any(&self.app_name_in, app_name)
            || contains_any(&self.app_name_contains, app_name)
            || equals_any(&self.class_in, wclass)
            || contains_any(&self.class_contains, wclass)
            || equals_any(&self.name_in, wname)
            || contains_any(&self.name_contains, wname)
    }

    fn has_matcher(&self) -> bool {
        !(self.pname_in.is_empty()
            && self.pname_contains.is_empty()
            && self.binary_in.is_empty()
            && self.binary_contains.is_empty()
            && self.app_name_in.is_empty()
            && self.app_name_contains.is_empty()
            && self.class_in.is_empty()
            && self.class_contains.is_empty()
            && self.name_in.is_empty()
            && self.name_contains.is_empty())
    }
}

fn equals_any(candidates: &[String], value: &str) -> bool {
    !value.is_empty() && candidates.iter().any(|candidate| candidate == value)
}

fn contains_any(candidates: &[String], value: &str) -> bool {
    !value.is_empty()
        && candidates
            .iter()
            .any(|candidate| !candidate.is_empty() && value.contains(candidate.as_str()))
}

/// `$APP_WATCHER_CONFIG`, else `$XDG_CONFIG_HOME/watchers/app-watcher.json`,
/// else `~/.config/watchers/app-watcher.json`.
pub fn config_path() -> PathBuf {
    if let Ok(path) = env::var("APP_WATCHER_CONFIG") {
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

/// JSONC: comments and trailing commas are allowed, and syntax/serde errors carry line/column.
pub fn parse(text: &str) -> Result<Config, String> {
    let config: Config = jsonc_parser::parse_to_serde_value(text, &Default::default())
        .map_err(|err| err.to_string())?;
    config.validate()?;
    Ok(config)
}

/// Loaded once per process: both the daemon and the one-shot CLI commands consult the same rules.
pub fn init() -> Result<(), String> {
    let config = load()?;
    let _ = CONFIG.set(RwLock::new(Arc::new(config)));
    Ok(())
}

/// The rules currently in use. Cheap to call: it clones an `Arc`, never holds a lock across work,
/// and the daemon swaps in a new set when the file changes.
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
            eprintln!("watchers: app config watcher stopped: {err}");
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
/// in use untouched: a half-saved or briefly missing file must never unmute/mute the wrong app.
fn reload_into(path: &Path) {
    let text = match fs::read_to_string(path) {
        Ok(text) => text,
        Err(err) if err.kind() == ErrorKind::NotFound => {
            eprintln!(
                "watchers: {} is missing, keeping previous rules",
                path.display()
            );
            return;
        }
        Err(err) => {
            eprintln!(
                "watchers: could not read {}: {err}; keeping previous rules",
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
            "watchers: {}: {err}; keeping previous rules",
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

    fn focus(pname: &str, wclass: &str) -> Focus {
        Focus {
            pid: Some(100),
            pname: pname.to_string(),
            wclass: wclass.to_string(),
            wname: String::new(),
        }
    }

    #[test]
    fn accepts_jsonc_comments_and_trailing_commas() {
        let config = parse(
            r#"
            // apps that get muted when they lose focus
            {
                "mute_targets": ["java", /* Minecraft */ "hl2_linux",],
                "volume_step": 7, // smaller steps
            }
            "#,
        )
        .expect("JSONC must be accepted");

        assert_eq!(config.volume_step, 7);
        assert!(config.is_mute_target("java_pacat"));
        assert_eq!(config.mute_lock_dir, "/tmp/AppMuted");
        assert_eq!(config.hydration.interval_min, 30);
    }

    #[test]
    fn syntax_errors_report_a_line_and_column() {
        let err = parse("{\n  \"volume_step\": ,\n}").unwrap_err();
        assert!(err.contains("line 2"), "unexpected error: {err}");
        assert!(err.contains("column"), "unexpected error: {err}");
    }

    #[test]
    fn mute_targets_match_substrings_like_the_shell_glob() {
        let config = Config::default();
        assert!(config.is_mute_target("hl2_linux"));
        assert!(config.is_mute_target("java"));
        assert!(config.is_mute_target("Left 4 Dead 2"));
        assert!(config.is_mute_target("call_to_arms.exe"));
        assert!(!config.is_mute_target("firefox"));
        assert!(!config.is_mute_target("plasmashell"));
    }

    #[test]
    fn exceptions_cover_fullscreen_games() {
        let config = Config::default();
        assert!(config.is_exception(&focus("hl2_linux", "")));
        assert!(config.is_exception(&focus("x", "Left 4 Dead 2")));
        assert!(config.is_exception(&focus("gamescope", "")));
        assert!(!config.is_exception(&focus("konsole", "konsole")));
    }

    #[test]
    fn a_custom_config_replaces_the_rules_entirely() {
        let config = parse(
            r#"{
                "mute_targets": ["osu", "wine"],
                "exceptions": { "wclass": ["osu-launcher"] },
                "volume_step": 5
            }"#,
        )
        .expect("minimal config should parse");

        assert!(config.is_mute_target("osu!"));
        assert!(!config.is_mute_target("java"));
        assert!(config.is_exception(&focus("", "osu-launcher")));
        assert!(!config.is_exception(&focus("hl2_linux", "")));
        assert_eq!(config.volume_step, 5);
        // Omitted scalars fall back to the defaults, omitted lists do not.
        assert_eq!(config.mute_lock_dir, "/tmp/AppMuted");
        assert!(config.dnd_retry_delays_ms.is_empty());
        assert_eq!(config.hydration.interval_min, 30);
    }

    #[test]
    fn parses_custom_hydration_interval() {
        let config = parse(
            r#"{
                "mute_targets": ["hl2_linux"],
                "hydration": {
                    "interval_min": 45
                }
            }"#,
        )
        .expect("hydration interval config should parse");

        assert_eq!(config.hydration.interval_min, 45);
        assert_eq!(config.hydration.icon_path, default_hydration_icon_path());
    }

    #[test]
    fn hydration_icon_path_uses_xdg_data_home_or_home_fallback() {
        assert_eq!(
            hydration_icon_path(
                None,
                Some(Path::new("/tmp/test-xdg-data")),
                Some(Path::new("/tmp/test-home")),
            ),
            PathBuf::from("/tmp/test-xdg-data/watchers/water-bottle.svg")
        );
        assert_eq!(
            hydration_icon_path(None, None, Some(Path::new("/tmp/test-home"))),
            PathBuf::from("/tmp/test-home/.local/share/watchers/water-bottle.svg")
        );
    }

    #[test]
    fn hydration_icon_runtime_override_selects_staged_asset() {
        assert_eq!(
            hydration_icon_path(
                Some(Path::new("/tmp/staged/watchers/water-bottle.svg")),
                Some(Path::new("/tmp/test-xdg-data")),
                Some(Path::new("/tmp/test-home")),
            ),
            PathBuf::from("/tmp/staged/watchers/water-bottle.svg")
        );
    }

    #[test]
    fn invalid_values_are_rejected() {
        assert!(parse(r#"{ "volume_step": 0 }"#).is_err());
        assert!(parse(r#"{ "volume_step": 150 }"#).is_err());
        assert!(parse(r#"{ "mute_targets": [] }"#).is_err());
        assert!(
            parse(r#"{ "mute_targets": ["java"], "hydration": { "interval_min": 0 } }"#).is_err()
        );
    }

    #[test]
    fn unknown_keys_are_an_error_instead_of_being_ignored() {
        let err = parse(r#"{ "mute_target": ["java"] }"#).unwrap_err();
        assert!(err.contains("mute_target"), "unexpected error: {err}");
    }

    #[test]
    fn config_path_defaults_to_the_xdg_config_home() {
        let path = config_path();
        assert!(
            path.ends_with("watchers/app-watcher.json"),
            "{}",
            path.display()
        );
    }
}
