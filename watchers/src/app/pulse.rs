//! PulseAudio plumbing: context setup, sink-input snapshots and volume math.
//!
//! Everything goes through the native client library. There is no `pactl` invocation and no
//! text parsing anywhere in this module.

use std::cell::Cell;
use std::rc::Rc;
use std::time::{Duration, Instant};

use libpulse_binding::callbacks::ListResult;
use libpulse_binding::context::introspect::SinkInputInfo;
use libpulse_binding::context::{Context, FlagSet, State};
use libpulse_binding::operation::{self, Operation};
use libpulse_binding::mainloop::standard::{IterateResult, Mainloop};
use libpulse_binding::time::MicroSeconds;
use libpulse_binding::volume::{ChannelVolumes, Volume};

use super::config::config;
use super::focus::SinkInfo;

const PUMP_TIMEOUT_US: u64 = 20_000;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Sink {
    pub index: u32,
    pub info: SinkInfo,
    pub muted: bool,
    /// Set by the server when the application pauses its stream; cleared when it resumes.
    pub corked: bool,
    pub volumes: Vec<Volume>,
}

impl Sink {
    pub fn from_info(info: &SinkInputInfo<'_>) -> Self {
        let prop = |key: &str| info.proplist.get_str(key).unwrap_or_default();
        let pid = prop("application.process.id").trim().parse().ok();
        Self {
            index: info.index,
            info: SinkInfo {
                pid,
                app_name: prop("application.name"),
                node_name: prop("node.name"),
                binary: prop("application.process.binary"),
            },
            muted: info.mute,
            corked: info.corked,
            volumes: info.volume.get().to_vec(),
        }
    }

    /// Percent of the first channel; this is the value `pactl` printed first and the old
    /// awk scraper picked up.
    pub fn percent(&self) -> u8 {
        percent_from_volume(self.volumes.first().copied().unwrap_or(Volume::MUTED))
    }

    pub fn channel_count(&self) -> u8 {
        self.volumes.len().max(1) as u8
    }

    pub fn label(&self) -> String {
        self.info.label()
    }
}

pub fn percent_from_volume(volume: Volume) -> u8 {
    let percent = (volume.0 as f64 / Volume::NORMAL.0 as f64) * 100.0;
    percent.round().clamp(0.0, 100.0) as u8
}

pub fn volume_from_percent(percent: u8) -> Volume {
    let percent = percent.min(100) as f64;
    Volume(((percent / 100.0) * Volume::NORMAL.0 as f64).round() as u32)
}

pub fn channel_volumes(channels: u8, percent: u8) -> ChannelVolumes {
    let mut volumes = ChannelVolumes::default();
    volumes.set(channels.max(1), volume_from_percent(percent));
    volumes
}

/// One `vol+`/`vol-` step, using the configured step size.
pub fn stepped_percent(current: u8, up: bool) -> u8 {
    stepped_percent_with(current, up, config().volume_step)
}

pub fn stepped_percent_with(current: u8, up: bool, step: u8) -> u8 {
    if up {
        current.saturating_add(step).min(100)
    } else {
        current.saturating_sub(step)
    }
}

pub fn new_context(mainloop: &Mainloop, name: &str) -> Option<Context> {
    Context::new(mainloop, name)
}

fn pump(mainloop: &mut Mainloop) -> Result<(), String> {
    mainloop
        .prepare(Some(MicroSeconds(PUMP_TIMEOUT_US)))
        .map_err(|err| format!("main loop prepare failed: {err}"))?;
    mainloop
        .poll()
        .map_err(|err| format!("main loop poll failed: {err}"))?;
    mainloop
        .dispatch()
        .map_err(|err| format!("main loop dispatch failed: {err}"))?;
    Ok(())
}

/// Pumps the main loop until `done` is set, with a hard deadline.
///
/// Only used for short-lived operations (startup and the one-shot CLI commands); the daemon
/// itself blocks on events instead.
pub fn wait_until(mainloop: &mut Mainloop, done: impl Fn() -> bool, timeout: Duration) -> Result<(), String> {
    let deadline = Instant::now() + timeout;
    while !done() {
        if Instant::now() >= deadline {
            return Err("timed out waiting for PulseAudio".to_string());
        }
        pump(mainloop)?;
    }
    Ok(())
}

/// Waits until the server has acknowledged a change.
///
/// Without this the process would exit before the request is flushed, silently dropping it.
pub fn wait_operation(
    mainloop: &mut Mainloop,
    operation: &Operation<dyn FnMut(bool)>,
) -> Result<(), String> {
    let deadline = Instant::now() + Duration::from_secs(2);
    while operation.get_state() == operation::State::Running {
        if Instant::now() >= deadline {
            return Err("timed out waiting for PulseAudio to apply the change".to_string());
        }
        pump(mainloop)?;
    }
    Ok(())
}

/// Connects and waits until the context is usable.
pub fn connect(mainloop: &mut Mainloop, name: &str) -> Result<Context, String> {
    let mut context = new_context(mainloop, name).ok_or_else(|| "could not create context".to_string())?;
    context
        .connect(None, FlagSet::NOFLAGS, None)
        .map_err(|err| format!("could not connect to PulseAudio: {err}"))?;

    wait_until(
        mainloop,
        || matches!(context.get_state(), State::Ready | State::Failed | State::Terminated),
        Duration::from_secs(3),
    )?;

    match context.get_state() {
        State::Ready => Ok(context),
        other => Err(format!("PulseAudio context ended in state {other:?}")),
    }
}

/// Collects every sink input currently known to the server.
pub fn collect_sinks(mainloop: &mut Mainloop, context: &mut Context) -> Result<Vec<Sink>, String> {
    let collected: Rc<std::cell::RefCell<Vec<Sink>>> = Rc::new(std::cell::RefCell::new(Vec::new()));
    let done = Rc::new(Cell::new(false));

    let sink_buf = collected.clone();
    let done_cb = done.clone();
    context
        .introspect()
        .get_sink_input_info_list(move |result| match result {
            ListResult::Item(info) => sink_buf.borrow_mut().push(Sink::from_info(info)),
            ListResult::End | ListResult::Error => done_cb.set(true),
        });

    wait_until(mainloop, || done.get(), Duration::from_secs(3))?;
    let sinks = collected.borrow().clone();
    Ok(sinks)
}

/// Drives one blocking iteration of the main loop.
pub fn next_event(mainloop: &mut Mainloop) -> Result<(), String> {
    match mainloop.iterate(true) {
        IterateResult::Success(_) => Ok(()),
        IterateResult::Quit(_) => Err("main loop quit".to_string()),
        IterateResult::Err(err) => Err(format!("main loop error: {err}")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn percent_round_trips() {
        for percent in [0u8, 1, 15, 42, 99, 100] {
            assert_eq!(percent_from_volume(volume_from_percent(percent)), percent);
        }
    }

    #[test]
    fn percent_is_clamped() {
        assert_eq!(percent_from_volume(Volume::NORMAL), 100);
        assert_eq!(percent_from_volume(Volume(u32::MAX)), 100);
        assert_eq!(percent_from_volume(Volume::MUTED), 0);
    }

    #[test]
    fn volume_steps_match_the_shell_arithmetic() {
        let step = 15;
        assert_eq!(stepped_percent_with(50, true, step), 65);
        assert_eq!(stepped_percent_with(50, false, step), 35);
        assert_eq!(stepped_percent_with(100, true, step), 100);
        assert_eq!(stepped_percent_with(0, false, step), 0);
        assert_eq!(stepped_percent_with(95, true, step), 100);
        assert_eq!(stepped_percent_with(5, false, step), 0);
        assert_eq!(stepped_percent_with(50, true, 5), 55);
    }

    #[test]
    fn channel_volumes_set_every_channel() {
        let volumes = channel_volumes(2, 50);
        assert_eq!(volumes.len(), 2);
        assert_eq!(volumes.avg(), volume_from_percent(50));
    }

    #[test]
    fn sink_labels_fall_back_to_the_binary() {
        let info = SinkInfo {
            pid: None,
            app_name: String::new(),
            node_name: String::new(),
            binary: "hl2_linux".to_string(),
        };
        assert_eq!(info.label(), "hl2_linux");
        assert_eq!(SinkInfo::default().label(), "unknown");
    }
}
