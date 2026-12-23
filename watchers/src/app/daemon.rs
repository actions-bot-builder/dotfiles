//! Focus-aware audio manager.
//!
//! Two native event sources drive everything; there is no `sleep 1` and no polling:
//!
//! * PulseAudio's subscription callback tells us when sink inputs appear, change or vanish.
//! * inotify on `/tmp/FocusNotifier` tells us when the focused window changes.
//!
//! Both are folded into the PulseAudio main loop (inotify as an io-event source), so the process
//! sleeps at 0% CPU until something actually happens.

use std::cell::RefCell;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::io::Read;
use std::os::unix::io::AsRawFd;
use std::os::unix::net::UnixStream;
use std::rc::Rc;
use std::sync::Arc;
use std::time::{Duration, Instant};

use inotify::{Inotify, WatchMask};
use libpulse_binding::context::subscribe::{Facility, InterestMaskSet, Operation};
use libpulse_binding::context::{Context, FlagSet, State};
use libpulse_binding::mainloop::api::Mainloop as MainloopApi;
use libpulse_binding::mainloop::events::io::FlagSet as IoFlagSet;
use libpulse_binding::mainloop::standard::Mainloop;

use super::config::{config, Config};
use super::focus::{self, Focus};
use super::modes::{self, Stream, Switcher};
use super::pulse::{self, Sink};

/// How long a target must stay unfocused before it is muted (config: `mute_grace_ms`).
fn mute_grace() -> Duration {
    Duration::from_millis(config().mute_grace_ms)
}

/// After asking the server to change a stream's mute state, ignore the resulting subscribe
/// event for a moment so the daemon does not fight its own change (config: `issue_guard_ms`).
fn issue_guard() -> Duration {
    Duration::from_millis(config().issue_guard_ms)
}

struct RofiWatch {
    pid: u32,
    seen_focus: bool,
}

/// Identifies a player by its stream properties. Used to detect when the "same player" is
/// still the one playing, so a manual mode override isn't cleared by pause/resume.
#[derive(Debug, Clone, PartialEq, Eq)]
struct PlayerSignature {
    pname: String,
    binary: String,
    app_name: String,
}

impl PlayerSignature {
    fn from_stream(stream: &Stream) -> Self {
        Self {
            pname: stream.pname.clone(),
            binary: stream.binary.clone(),
            app_name: stream.app_name.clone(),
        }
    }

    /// True if this signature matches the stream (any non-empty field matches).
    fn matches(&self, stream: &Stream) -> bool {
        (!self.pname.is_empty() && self.pname == stream.pname)
            || (!self.binary.is_empty() && self.binary == stream.binary)
            || (!self.app_name.is_empty() && self.app_name == stream.app_name)
    }
}

/// Tracks a manual mode override: the mode the user set and the player that was active at that time.
/// As long as that player (or no player) is the one playing, we don't auto-switch away.
#[derive(Debug, Clone)]
struct ManualOverride {
    mode: String,
    player_signatures: Vec<PlayerSignature>,
}

struct Shared {
    focus: Focus,
    sinks: HashMap<u32, Sink>,
    unfocused_since: HashMap<u32, Instant>,
    issued: HashMap<u32, (bool, Instant)>,
    pending_refresh: bool,
    pending_focus: bool,
    pending_apply: bool,
    initialized: bool,
    exception_active: bool,
    rofi: Option<RofiWatch>,
    switcher: Arc<Switcher>,
    /// The mode we last requested via the switcher. Used to detect manual overrides.
    last_requested_mode: Option<String>,
    /// Active manual override, if any. Cleared when a different player starts.
    manual_override: Option<ManualOverride>,
}

pub fn run() -> ! {
    // Rules live in ~/.config/watchers/app-watcher.json and are swapped in on save.
    super::config::spawn_reload_watcher();

    // MPRIS play/pause changes wake the PulseAudio main loop through this socket pair. Without
    // it a browser that pauses keeps its sink input un-corked for several seconds and the audio
    // mode would only follow the next PulseAudio event.
    let wake = match UnixStream::pair() {
        Ok((read, write)) => {
            let _ = read.set_nonblocking(true);
            super::mpris::spawn_signal_watcher(write);
            Some(read)
        }
        Err(err) => {
            eprintln!("watchers: could not create MPRIS wakeup socket: {err}");
            None
        }
    };

    loop {
        match run_once(wake.as_ref()) {
            Ok(()) => std::process::exit(0),
            Err(err) => {
                eprintln!("watchers: {err}; retrying in 2s");
                std::thread::sleep(Duration::from_secs(2));
            }
        }
    }
}

fn run_once(wake: Option<&UnixStream>) -> Result<(), String> {
    let dir = focus::state_dir();
    fs::create_dir_all(&dir).map_err(|err| format!("could not create {}: {err}", dir.display()))?;

    let inotify = Inotify::init().map_err(|err| format!("could not start inotify: {err}"))?;
    install_watches(&inotify, &dir)?;
    let inotify = Rc::new(RefCell::new(inotify));

    let focus_now = focus::read_focus_at(&dir);
    let shared = Rc::new(RefCell::new(Shared {
        exception_active: focus::is_exception(&focus_now),
        focus: focus_now,
        sinks: HashMap::new(),
        unfocused_since: HashMap::new(),
        issued: HashMap::new(),
        pending_refresh: false,
        pending_focus: false,
        pending_apply: false,
        initialized: false,
        rofi: None,
        switcher: Arc::new(Switcher::new()),
        last_requested_mode: None,
        manual_override: None,
    }));

    let mut mainloop =
        Mainloop::new().ok_or_else(|| "could not create PulseAudio main loop".to_string())?;
    let mut context = pulse::new_context(&mainloop, "watchers")
        .ok_or_else(|| "could not create PulseAudio context".to_string())?;

    context.set_state_callback(Some(Box::new({
        let state = shared.clone();
        move || state.borrow_mut().pending_refresh = true
    })));
    context.set_subscribe_callback(Some(Box::new({
        let state_handle = shared.clone();
        move |facility, operation, index| {
            if facility != Some(Facility::SinkInput) {
                return;
            }
            let mut state = state_handle.borrow_mut();
            match operation {
                Some(Operation::Removed) => {
                    state.sinks.remove(&index);
                    state.unfocused_since.remove(&index);
                }
                Some(Operation::Changed) => state.pending_refresh = true,
                // A new stream needs the current focus policy applied to it; mute changes made
                // here must not re-trigger application, or the daemon would fight itself.
                _ => {
                    state.pending_refresh = true;
                    state.pending_apply = true;
                }
            }
        }
    })));
    {
        let io_state = shared.clone();
        let inotify = inotify.clone();
        let fd = inotify.borrow().as_raw_fd();
        let _io_event = mainloop
            .new_io_event(
                fd,
                IoFlagSet::INPUT,
                Box::new(move |_event, _fd, _flags| {
                    let dir = focus::state_dir();
                    let dir_name = dir
                        .file_name()
                        .map(|name| name.to_string_lossy().into_owned())
                        .unwrap_or_default();

                    let mut changed = false;
                    let mut rewatch = false;
                    let mut buffer = [0u8; 4096];

                    loop {
                        let mut inotify = inotify.borrow_mut();
                        let mut got_events = false;
                        match inotify.read_events(&mut buffer) {
                            Ok(events) => {
                                for event in events {
                                    got_events = true;
                                    let terminal = inotify::EventMask::DELETE_SELF
                                        | inotify::EventMask::MOVE_SELF
                                        | inotify::EventMask::IGNORED;
                                    if event.mask.intersects(terminal) {
                                        rewatch = true;
                                        continue;
                                    }

                                    let name = event
                                        .name
                                        .map(|name| name.to_string_lossy().into_owned())
                                        .unwrap_or_default();
                                    if name == dir_name {
                                        // The state directory itself (re)appeared under its parent.
                                        rewatch = true;
                                    } else if STATE_FILES.iter().any(|file| *file == name)
                                        || name.ends_with(".tmp")
                                    {
                                        changed = true;
                                    }
                                }
                            }
                            Err(err) if err.kind() == std::io::ErrorKind::WouldBlock => break,
                            Err(_) => break,
                        }
                        if !got_events {
                            break;
                        }
                    }

                    // /tmp can be swept at runtime: recreate the watch and re-read the files, so a
                    // focus update written while no watch existed is not lost.
                    if rewatch {
                        if let Err(err) = install_watches(&inotify.borrow(), &dir) {
                            eprintln!(
                                "watchers: could not restore watch on {}: {err}",
                                dir.display()
                            );
                        }
                        changed = true;
                    }

                    if changed {
                        io_state.borrow_mut().pending_focus = true;
                    }
                }),
            )
            .ok_or_else(|| "could not register inotify with the main loop".to_string())?;

        let wake_reader = match wake {
            Some(wake) => Some(
                wake.try_clone()
                    .map_err(|err| format!("could not clone the MPRIS wakeup socket: {err}"))?,
            ),
            None => None,
        };
        // Keep the event alive for as long as the main loop runs; dropping it unregisters the
        // source. This is why it lives next to `_io_event` instead of inside a nested block.
        let _wake_event = match wake_reader {
            Some(mut wake) => {
                let fd = wake.as_raw_fd();
                Some(
                    mainloop
                        .new_io_event(
                            fd,
                            IoFlagSet::INPUT,
                            Box::new(move |_event, _fd, _flags| {
                                // Drain every wakeup that queued up while the loop was busy.
                                let mut buffer = [0u8; 64];
                                loop {
                                    match wake.read(&mut buffer) {
                                        Ok(0) => break,
                                        Ok(_) => {}
                                        Err(err)
                                            if err.kind() == std::io::ErrorKind::WouldBlock =>
                                        {
                                            break;
                                        }
                                        Err(_) => break,
                                    }
                                }
                            }),
                        )
                        .ok_or_else(|| {
                            "could not register the MPRIS wakeup socket with the main loop"
                                .to_string()
                        })?,
                )
            }
            None => None,
        };

        context
            .connect(None, FlagSet::NOFLAGS, None)
            .map_err(|err| format!("could not connect to PulseAudio: {err}"))?;

        let mut subscribed = false;
        loop {
            let ready = context.get_state() == State::Ready;
            if ready && !subscribed {
                context.subscribe(InterestMaskSet::SINK_INPUT, |_| {});
                subscribed = true;
            }

            let refresh = std::mem::take(&mut shared.borrow_mut().pending_refresh);
            let focus_dirty = std::mem::take(&mut shared.borrow_mut().pending_focus);

            if refresh && ready {
                if let Err(err) = refresh_sinks(&mut mainloop, &mut context, &shared) {
                    eprintln!("watchers: {err}");
                }
            }
            if focus_dirty {
                handle_focus_change(&shared);
            }

            // Read after handling focus: that may have requested application of the policy.
            let apply = std::mem::take(&mut shared.borrow_mut().pending_apply);
            if apply && ready && shared.borrow().initialized {
                apply_mutes(&mut context, &shared);
            }

            // Playback-driven mode switching is pure bookkeeping over the snapshot that was
            // just refreshed; only an actual change ever spawns a process.
            if ready && shared.borrow().initialized {
                request_audio_mode(&shared);
            }

            pulse::next_event(&mut mainloop)?;

            if matches!(context.get_state(), State::Failed | State::Terminated) {
                return Err("PulseAudio connection lost".to_string());
            }
        }
    }
}

const STATE_FILES: [&str; 5] = [
    "pid.txt",
    "pname.txt",
    "wclass.txt",
    "wname.txt",
    "wcaption.txt",
];

/// Watches the focus state directory and, separately, its parent so the watch survives the
/// directory being swept from `/tmp` at runtime.
fn install_watches(inotify: &Inotify, dir: &std::path::Path) -> Result<(), String> {
    let _ = fs::create_dir_all(dir);

    inotify
        .watches()
        .add(
            dir,
            WatchMask::CLOSE_WRITE
                | WatchMask::MODIFY
                | WatchMask::CREATE
                | WatchMask::DELETE
                | WatchMask::MOVED_TO
                | WatchMask::DELETE_SELF
                | WatchMask::MOVE_SELF
                | WatchMask::ONLYDIR,
        )
        .map_err(|err| format!("could not watch {}: {err}", dir.display()))?;

    if let Some(parent) = dir.parent() {
        inotify
            .watches()
            .add(
                parent,
                WatchMask::CREATE | WatchMask::MOVED_TO | WatchMask::ONLYDIR,
            )
            .map_err(|err| format!("could not watch {}: {err}", parent.display()))?;
    }

    Ok(())
}

fn refresh_sinks(
    mainloop: &mut Mainloop,
    context: &mut Context,
    shared: &Rc<RefCell<Shared>>,
) -> Result<(), String> {
    let sinks = pulse::collect_sinks(mainloop, context)?;
    let state = &mut *shared.borrow_mut();
    state.sinks = sinks.into_iter().map(|sink| (sink.index, sink)).collect();
    state.initialized = true;

    // Drop guard entries the server has caught up with, then enforce the policy for any stream
    // whose mute state changed underneath us (for example via pavucontrol).
    let current = &state.sinks;
    state.issued.retain(|index, (desired, _)| {
        current
            .get(index)
            .is_some_and(|sink| sink.muted != *desired)
    });
    state.pending_apply = true;
    Ok(())
}

fn debug(message: impl AsRef<str>) {
    if std::env::var("DEBUG").as_deref() == Ok("1") {
        eprintln!("[DEBUG] {}", message.as_ref());
    }
}

fn handle_focus_change(shared: &Rc<RefCell<Shared>>) {
    let focus_state = focus::read_focus();
    let mut state = shared.borrow_mut();
    if state.focus == focus_state {
        return;
    }
    debug(format!(
        "focus pid={:?} pname='{}' wclass='{}'",
        focus_state.pid, focus_state.pname, focus_state.wclass
    ));
    state.focus = focus_state.clone();

    update_rofi_guard(&mut state, &focus_state);

    let exception = focus::is_exception(&focus_state);
    if exception && !state.exception_active {
        schedule_dnd_disable();
    } else if !exception && state.exception_active {
        dnd_disable();
    }
    state.exception_active = exception;

    state.pending_apply = true;
}

fn update_rofi_guard(state: &mut Shared, focus_state: &Focus) {
    if focus_state.wclass == "rofi" {
        if let Some(pid) = focus_state.pid {
            match state.rofi.as_mut() {
                Some(watch) if watch.pid == pid => watch.seen_focus = true,
                _ => {
                    state.rofi = Some(RofiWatch {
                        pid,
                        seen_focus: true,
                    });
                    spawn_rofi_deadline(pid);
                }
            }
        }
        return;
    }

    if let Some(watch) = state.rofi.take() {
        if watch.seen_focus {
            kill_if_rofi(watch.pid);
        }
    }
}

/// Rofi occasionally comes up without ever taking focus; kill it after the configured timeout
/// instead of polling the state files every 250 ms.
fn spawn_rofi_deadline(pid: u32) {
    let dir = focus::state_dir();
    let timeout = Duration::from_millis(config().rofi_timeout_ms.max(1));
    std::thread::spawn(move || {
        std::thread::sleep(timeout);
        let state = focus::read_focus_at(&dir);
        if state.wclass != "rofi" || state.pid != Some(pid) {
            kill_if_rofi(pid);
        }
    });
}

fn kill_if_rofi(pid: u32) {
    if focus::proc_comm(pid).as_deref() == Some("rofi") {
        unsafe {
            libc::kill(pid as libc::pid_t, libc::SIGTERM);
        }
    }
}

/// KDE re-enables its own auto-DND shortly after activation, hence the retried delays
/// (config: `dnd_retry_delays_ms`).
fn schedule_dnd_disable() {
    let delays = config().dnd_retry_delays_ms.clone();
    std::thread::spawn(move || {
        let mut waited = 0;
        for delay in delays {
            if delay > waited {
                std::thread::sleep(Duration::from_millis(delay - waited));
            }
            waited = waited.max(delay);
            dnd_disable();
        }
    });
}

fn dnd_disable() {
    let _ = std::process::Command::new("kwriteconfig6")
        .args([
            "--file",
            "plasmanotifyrc",
            "--group",
            "DoNotDisturb",
            "--key",
            "Until",
            "--notify",
            "--delete",
        ])
        .status();
}

/// Requests the mode the playback rules want, unless it is already the active one.
///
/// The published mode is the source of truth: a manual toggle during playback is left alone
/// until the streams actually change again.
fn request_audio_mode(shared: &Rc<RefCell<Shared>>) {
    let config = config();
    let (mut streams, focus, switcher, last_requested_mode, manual_override) = {
        let state = shared.borrow();
        (
            state
                .sinks
                .values()
                .map(Stream::from_sink)
                .collect::<Vec<_>>(),
            state.focus.clone(),
            Arc::clone(&state.switcher),
            state.last_requested_mode.clone(),
            state.manual_override.clone(),
        )
    };

    // Switching disabled (or nothing to say): drop anything still scheduled.
    let Some(desired) = modes::desired_mode(&streams, &focus, &config) else {
        switcher.cancel();
        return;
    };

    // A browser keeps its sink input un-corked for several seconds after a video is paused, so
    // the rules would keep seeing it as "playing" and mask a player that was just started. MPRIS
    // knows the real state; drop streams whose player says it is paused and decide again.
    let desired = if desired == config.audio_modes.default {
        desired
    } else {
        match super::mpris::instance() {
            Some(mpris) => {
                mpris.retain_playing(&mut streams);
                modes::desired_mode(&streams, &focus, &config).unwrap_or(desired)
            }
            None => desired,
        }
    };

    let current = modes::current_mode();

    // --- Manual override protection ---
    // If we have an active manual override for the current mode, check if the same player
    // is still the one playing. If yes, keep the manual mode. If a different player appears,
    // clear the override and let normal logic proceed.
    if let Some(override_state) = &manual_override {
        if current == override_state.mode {
            let playing_streams: Vec<&Stream> = streams.iter().filter(|s| s.is_playing()).collect();
            let same_player = playing_streams.is_empty()
                || playing_streams.iter().all(|s| {
                    override_state
                        .player_signatures
                        .iter()
                        .any(|sig| sig.matches(s))
                });
            if same_player {
                switcher.cancel();
                return;
            } else {
                // Different player started: clear override and proceed.
                shared.borrow_mut().manual_override = None;
            }
        }
    }

    // Detect manual override: current mode differs from what we last requested.
    // This happens when the user runs the toggle script manually.
    if let Some(last) = &last_requested_mode {
        if current != *last && current == desired {
            // Manual toggle to the mode we would have picked anyway: treat as manual override
            // with the current playing player(s).
            let playing_streams: Vec<&Stream> = streams.iter().filter(|s| s.is_playing()).collect();
            let sigs: Vec<PlayerSignature> = playing_streams
                .iter()
                .map(|s| PlayerSignature::from_stream(s))
                .collect();
            shared.borrow_mut().manual_override = Some(ManualOverride {
                mode: current.clone(),
                player_signatures: sigs,
            });
            switcher.cancel();
            return;
        }
        if current != *last && current != config.audio_modes.default {
            // Manual toggle to a non-default mode: capture the current player(s) and protect.
            let playing_streams: Vec<&Stream> = streams.iter().filter(|s| s.is_playing()).collect();
            let sigs: Vec<PlayerSignature> = playing_streams
                .iter()
                .map(|s| PlayerSignature::from_stream(s))
                .collect();
            shared.borrow_mut().manual_override = Some(ManualOverride {
                mode: current.clone(),
                player_signatures: sigs,
            });
            switcher.cancel();
            return;
        }
    }

    // --- Wait for single source ---
    // If enabled and multiple playing streams would select different modes, hold current mode.
    if config.audio_modes.wait_for_single_source && desired != config.audio_modes.default {
        let playing_streams: Vec<&Stream> = streams.iter().filter(|s| s.is_playing()).collect();
        if playing_streams.len() > 1 {
            // Compute the mode each stream would select in isolation.
            let mut modes = std::collections::HashSet::new();
            for stream in &playing_streams {
                if let Some(mode) = mode_for_stream(stream, &focus, &config) {
                    modes.insert(mode);
                }
            }
            if modes.len() > 1 {
                // Multiple modes in play: don't switch, keep current.
                switcher.cancel();
                return;
            }
        }
    }

    if desired == current {
        switcher.cancel();
        return;
    }
    // No mode has ever been applied: do not start driving EasyEffects just because the
    // configured default differs from an empty state. Playback still engages the rules.
    if current.is_empty() && desired == config.audio_modes.default {
        switcher.cancel();
        return;
    }

    debug(format!("audio mode '{current}' -> '{desired}'"));
    shared.borrow_mut().last_requested_mode = Some(desired.clone());
    switcher.request(desired);
}

/// Returns the mode a single stream would select, ignoring all other streams.
fn mode_for_stream(stream: &Stream, focus: &Focus, config: &Config) -> Option<String> {
    let audio = &config.audio_modes;
    if !audio.enabled {
        return None;
    }

    let focused =
        focus.pid == stream.pid || (!stream.pname.is_empty() && stream.pname == focus.pname);
    let (wclass, wname) = if focused {
        (focus.wclass.as_str(), focus.wname.as_str())
    } else {
        ("", "")
    };

    for rule in &audio.rules {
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
    None
}

fn apply_mutes(context: &mut Context, shared: &Rc<RefCell<Shared>>) {
    let actions = {
        let mut state = shared.borrow_mut();
        let active_pid = focus::resolve_active_pid(&state.focus);
        let active_comm = active_pid.and_then(focus::proc_comm);
        let active_is_target = active_comm.as_deref().is_some_and(focus::is_mute_target)
            || focus::is_mute_target(&state.focus.pname)
            || focus::is_mute_target(&state.focus.wclass)
            || focus::is_mute_target(&state.focus.wname);
        let active_pgid = active_pid.and_then(focus::proc_pgid);
        let mut names = focus::match_names(&state.focus);
        if let Some(comm) = &active_comm {
            if comm.chars().count() >= 2 {
                names.insert(comm.to_lowercase());
            }
        }
        let target_pids = active_pid.map(focus::descendants).unwrap_or_default();
        let now = Instant::now();

        let candidates: Vec<(u32, u32, bool, bool)> = state
            .sinks
            .iter()
            .filter_map(|(index, sink)| {
                Some((
                    *index,
                    sink.info.pid?,
                    sink.muted,
                    focus::sink_matches(&sink.info, &target_pids, &names),
                ))
            })
            .collect();

        let mut actions: Vec<(u32, bool)> = Vec::new();
        let mut seen: HashSet<u32> = HashSet::new();

        for (index, pid, muted, matches_focus) in candidates {
            let Some(comm) = focus::proc_comm(pid) else {
                continue;
            };
            if !focus::is_mute_target(&comm) {
                continue;
            }
            seen.insert(index);

            let focused = matches_focus
                || names.contains(&comm.to_lowercase())
                || (active_is_target
                    && active_pgid.is_some()
                    && focus::proc_pgid(pid) == active_pgid);

            let target = if focused {
                state.unfocused_since.remove(&index);
                (muted && !focus::is_mute_locked(&comm)).then_some(false)
            } else {
                let since = *state.unfocused_since.entry(index).or_insert(now);
                (now.duration_since(since) >= mute_grace() && !muted).then_some(true)
            };

            let Some(target) = target else {
                continue;
            };
            if state
                .issued
                .get(&index)
                .is_some_and(|(desired, at)| *desired == target && at.elapsed() < issue_guard())
            {
                continue;
            }
            actions.push((index, target));
        }

        state
            .unfocused_since
            .retain(|index, _| seen.contains(index));
        state.issued.retain(|index, _| seen.contains(index));
        for (index, muted) in &actions {
            if let Some(sink) = state.sinks.get_mut(index) {
                sink.muted = *muted;
            }
            state.issued.insert(*index, (*muted, now));
        }
        actions
    };

    for (index, muted) in actions {
        debug(format!("sink #{index} -> muted={muted}"));
        context.introspect().set_sink_input_mute(index, muted, None);
    }
}
