//! Playback-driven EasyEffects mode switching.
//!
//! The daemon already tracks every sink input and refreshes on PulseAudio's `Changed` events.
//! That is exactly the signal needed here: the server sets a stream's *corked* flag when the
//! application pauses it and clears it again on resume, so "mpv is playing" and "mpv is paused"
//! arrive as events instead of being polled for.
//!
//! The decision itself is pure: [`desired_mode`] takes the current streams plus the focus
//! snapshot and returns the mode the rules ask for. Applying it is the only part that leaves the
//! process, through the same `toggle_easyeffects.sh` the keybinding uses, with an explicit mode
//! argument so the result never depends on which mode the session happened to be in.

use std::fs;
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

use super::config::{config, Config};
use super::focus::{self, Focus};
use super::pulse::Sink;

/// Applying a mode is the shell script's job: it owns the gain matrix and the OSD. It is on
/// PATH next to the watcher binary (`bin/` is symlinked into `~/.local/bin`).
const SWITCH_COMMAND: &str = "toggle_easyeffects.sh";

/// A sink input reduced to what the rules look at.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Stream {
    pub pid: Option<u32>,
    /// `/proc/<pid>/comm`, resolved once when the snapshot is taken.
    pub pname: String,
    pub app_name: String,
    pub binary: String,
    pub corked: bool,
    pub muted: bool,
}

impl Stream {
    pub fn from_sink(sink: &Sink) -> Self {
        Self {
            pid: sink.info.pid,
            pname: sink.info.pid.and_then(focus::proc_comm).unwrap_or_default(),
            app_name: sink.info.app_name.clone(),
            binary: sink.info.binary.clone(),
            corked: sink.corked,
            muted: sink.muted,
        }
    }

    /// Actually pushing audio: not paused, not muted.
    pub fn is_playing(&self) -> bool {
        !self.corked && !self.muted
    }
}

/// Whether the focused window belongs to the same application as `stream`.
///
/// A missing PID on both sides must not count as a match: PipeWire streams can omit
/// `application.process.id`, and FocusNotifier can report an unknown PID while still exposing
/// the focused window class/name.
pub fn stream_is_focused(stream: &Stream, focus: &Focus) -> bool {
    matches!(
        (focus.pid, stream.pid),
        (Some(focus_pid), Some(stream_pid)) if focus_pid == stream_pid
    ) || (!stream.pname.is_empty() && stream.pname == focus.pname)
}

/// The mode the rules ask for, or `None` when playback-driven switching is disabled (in which
/// case the daemon must not touch the mode at all).
pub fn desired_mode(streams: &[Stream], focus: &Focus, config: &Config) -> Option<String> {
    let audio = &config.audio_modes;
    if !audio.enabled {
        return None;
    }

    // Rules in file order win, regardless of the order the streams arrived in: the snapshot is a
    // `HashMap`, so iterating streams first would make the choice between two simultaneously
    // playing applications depend on hash order.
    for rule in &audio.rules {
        for stream in streams.iter().filter(|stream| stream.is_playing()) {
            // Window class/name only exist for the application holding focus; a background player
            // has none here, so those matchers simply stay empty for it.
            let focused = stream_is_focused(stream, focus);
            let (wclass, wname) = if focused {
                (focus.wclass.as_str(), focus.wname.as_str())
            } else {
                ("", "")
            };

            if rule.matches(
                &stream.pname,
                &stream.binary,
                &stream.app_name,
                wclass,
                wname,
            ) {
                return Some(rule.mode.clone());
            }
        }
    }

    Some(audio.default.clone())
}

/// The mode EasyEffects is in right now, as published by `toggle_easyeffects.sh`. Empty when the
/// file does not exist yet.
pub fn current_mode() -> String {
    fs::read_to_string(&config().easyeffects_state_file)
        .map(|mode| mode.trim().to_string())
        .unwrap_or_default()
}

/// Applies mode changes after a settle delay, and only the most recent request survives.
///
/// A pause followed by an immediate resume, or a seek that briefly closes the stream, must not
/// bounce the DSP chain, so the request is delayed; a newer request supersedes the older one.
#[derive(Default)]
pub struct Switcher {
    pending: Mutex<Option<(String, u64)>>,
    generation: AtomicU64,
}

impl Switcher {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn request(self: &Arc<Self>, target: String) {
        if target.is_empty() {
            return;
        }

        let generation = self.generation.fetch_add(1, Ordering::SeqCst) + 1;
        {
            let mut pending = self.pending.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
            if pending.as_ref().is_some_and(|(mode, _)| *mode == target) {
                return;
            }
            *pending = Some((target.clone(), generation));
        }

        let this = Arc::clone(self);
        thread::spawn(move || this.commit(target, generation));
    }

    /// Drops any scheduled change. Used when the desired mode is already active (or no rule has
    /// an opinion), so an in-flight switch does not override it.
    pub fn cancel(&self) {
        self.generation.fetch_add(1, Ordering::SeqCst);
        let mut pending = self.pending.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
        *pending = None;
    }

    fn commit(&self, target: String, generation: u64) {
        // Engaging a playback profile (e.g. MEDIA/GAMING) happens immediately with no delay.
        // Falling back to default (e.g. OFF on pause/stop) waits for settle_ms so seeks or
        // brief pauses do not bounce the DSP chain.
        let delay_ms = if target == config().audio_modes.default {
            config().audio_modes.settle_ms
        } else {
            0
        };
        if delay_ms > 0 {
            thread::sleep(Duration::from_millis(delay_ms));
        }

        if !self.is_current(&target, generation) {
            return;
        }
        // Re-check the published mode: a manual toggle during the settle delay wins.
        if current_mode() == target {
            self.clear(generation);
            return;
        }

        match Command::new(SWITCH_COMMAND).arg(&target).status() {
            Ok(status) if status.success() => {}
            Ok(status) => eprintln!(
                "watchers: {SWITCH_COMMAND} {target} exited with {status}"
            ),
            Err(err) => eprintln!("watchers: could not run {SWITCH_COMMAND}: {err}"),
        }

        self.clear(generation);
    }

    fn is_current(&self, target: &str, generation: u64) -> bool {
        let pending = self.pending.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
        pending
            .as_ref()
            .is_some_and(|(mode, current)| mode == target && *current == generation)
    }

    fn clear(&self, generation: u64) {
        let mut pending = self.pending.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
        if pending.as_ref().is_some_and(|(_, current)| *current == generation) {
            *pending = None;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::config::AudioModeRule;

    fn stream(pname: &str, app_name: &str, binary: &str) -> Stream {
        Stream {
            pid: Some(100),
            pname: pname.to_string(),
            app_name: app_name.to_string(),
            binary: binary.to_string(),
            corked: false,
            muted: false,
        }
    }

    fn focus(pname: &str, wclass: &str, wname: &str) -> Focus {
        Focus {
            pid: Some(100),
            pname: pname.to_string(),
            wclass: wclass.to_string(),
            wname: wname.to_string(),
        }
    }

    fn rule(mode: &str, pname_in: &[&str]) -> AudioModeRule {
        AudioModeRule {
            mode: mode.to_string(),
            pname_in: pname_in.iter().map(|name| name.to_string()).collect(),
            ..AudioModeRule::default()
        }
    }

    fn config_with(rules: Vec<AudioModeRule>) -> Config {
        let mut config = Config::default();
        config.audio_modes.enabled = true;
        config.audio_modes.rules = rules;
        config
    }

    #[test]
    fn nothing_playing_falls_back_to_the_default_mode() {
        let config = config_with(vec![rule("MEDIA", &["mpv"])]);
        assert_eq!(
            desired_mode(&[], &focus("konsole", "konsole", "zsh"), &config),
            Some("OFF".to_string())
        );
    }

    #[test]
    fn a_playing_stream_picks_its_rule() {
        let config = config_with(vec![rule("MEDIA", &["mpv"])]);
        let streams = [stream("mpv", "mpv", "mpv")];
        assert_eq!(
            desired_mode(&streams, &focus("konsole", "konsole", "zsh"), &config),
            Some("MEDIA".to_string())
        );
    }

    #[test]
    fn paused_and_muted_streams_do_not_count() {
        let config = config_with(vec![rule("MEDIA", &["mpv"])]);

        let mut paused = stream("mpv", "mpv", "mpv");
        paused.corked = true;
        assert_eq!(
            desired_mode(&[paused], &Focus::default(), &config),
            Some("OFF".to_string())
        );

        let mut muted = stream("mpv", "mpv", "mpv");
        muted.muted = true;
        assert_eq!(
            desired_mode(&[muted], &Focus::default(), &config),
            Some("OFF".to_string())
        );
    }

    #[test]
    fn rules_are_tried_in_file_order() {
        let config = config_with(vec![
            rule("GAMING", &["SquadGame"]),
            rule("MEDIA", &["mpv"]),
        ]);
        let streams = [stream("SquadGame", "SquadGame", "SquadGame"), stream("mpv", "mpv", "mpv")];
        assert_eq!(
            desired_mode(&streams, &Focus::default(), &config),
            Some("GAMING".to_string())
        );
    }

    #[test]
    fn rule_priority_does_not_depend_on_stream_order() {
        let config = config_with(vec![
            rule("GAMING", &["SquadGame"]),
            rule("MEDIA", &["mpv"]),
        ]);
        let gaming = stream("SquadGame", "SquadGame", "SquadGame");
        let media = stream("mpv", "mpv", "mpv");

        // The snapshot is a HashMap, so both arrival orders must pick the earlier rule.
        for streams in [
            vec![media.clone(), gaming.clone()],
            vec![gaming.clone(), media.clone()],
        ] {
            assert_eq!(
                desired_mode(&streams, &Focus::default(), &config),
                Some("GAMING".to_string())
            );
        }
    }

    #[test]
    fn binary_and_app_name_matchers_work() {
        let mut by_binary = AudioModeRule {
            mode: "MEDIA".to_string(),
            binary_contains: vec!["chrom".to_string()],
            ..AudioModeRule::default()
        };
        let chrome = [stream("chrome", "Google Chrome", "chrome")];
        assert_eq!(
            desired_mode(&chrome, &Focus::default(), &config_with(vec![by_binary.clone()])),
            Some("MEDIA".to_string())
        );

        by_binary.binary_contains.clear();
        by_binary.app_name_contains = vec!["Google".to_string()];
        assert_eq!(
            desired_mode(&chrome, &Focus::default(), &config_with(vec![by_binary])),
            Some("MEDIA".to_string())
        );
    }

    #[test]
    fn class_rules_only_see_the_focused_window() {
        let config = config_with(vec![AudioModeRule {
            mode: "MEDIA".to_string(),
            class_in: vec!["mpv".to_string()],
            ..AudioModeRule::default()
        }]);
        let streams = [stream("mpv", "mpv", "mpv")];

        assert_eq!(
            desired_mode(&streams, &focus("mpv", "mpv", "video"), &config),
            Some("MEDIA".to_string())
        );
        // Same stream, but the focused window belongs to something else: no window state to
        // match against, so the rule must not fire.
        assert_eq!(
            desired_mode(&streams, &focus("konsole", "konsole", "zsh"), &config),
            Some("OFF".to_string())
        );
    }

    #[test]
    fn a_stream_without_a_pid_does_not_borrow_an_unknown_focus_window() {
        let config = config_with(vec![AudioModeRule {
            mode: "MEDIA".to_string(),
            class_in: vec!["mpv".to_string()],
            ..AudioModeRule::default()
        }]);
        let mut stream = stream("", "mpv", "");
        stream.pid = None;
        let focus = Focus {
            pid: None,
            pname: "konsole".to_string(),
            wclass: "mpv".to_string(),
            wname: "video".to_string(),
        };

        assert!(!super::stream_is_focused(&stream, &focus));
        assert_eq!(
            desired_mode(&[stream], &focus, &config),
            Some("OFF".to_string())
        );
    }

    /// mpv on PipeWire publishes no `application.process.id`, so the process-name matcher never
    /// fires and the rule has to catch it through `application.name`.
    #[test]
    fn a_stream_without_a_pid_matches_through_its_app_name() {
        let config = config_with(vec![AudioModeRule {
            mode: "MEDIA".to_string(),
            pname_in: vec!["mpv".to_string()],
            app_name_in: vec!["mpv".to_string()],
            ..AudioModeRule::default()
        }]);
        let mut stream = stream("", "mpv", "");
        stream.pid = None;

        assert_eq!(
            desired_mode(&[stream], &Focus::default(), &config),
            Some("MEDIA".to_string())
        );
    }

    #[test]
    fn disabled_switching_has_no_opinion() {
        let mut config = config_with(vec![rule("MEDIA", &["mpv"])]);
        config.audio_modes.enabled = false;
        assert_eq!(
            desired_mode(&[stream("mpv", "mpv", "mpv")], &Focus::default(), &config),
            None
        );
    }

    #[test]
    fn a_rule_without_matchers_is_rejected() {
        let err = crate::app::config::parse(
            r#"{ "mute_targets": ["java"], "audio_modes": { "rules": [ { "mode": "MEDIA" } ] } }"#,
        )
        .unwrap_err();
        assert!(err.contains("no matchers"), "unexpected error: {err}");
    }
}
