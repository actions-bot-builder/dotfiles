//! One-shot commands for the focused window's audio streams (Kanata keybindings).

use libpulse_binding::mainloop::standard::Mainloop;

use super::focus;
use super::pulse::{self, Sink};
use crate::osd;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Action {
    Toggle,
    VolumeUp,
    VolumeDown,
}

impl Action {
    pub fn from_arg(arg: &str) -> Option<Self> {
        match arg {
            "toggle" => Some(Self::Toggle),
            "vol+" | "vol-up" => Some(Self::VolumeUp),
            "vol-" | "vol-down" => Some(Self::VolumeDown),
            _ => None,
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::Toggle => "toggle",
            Self::VolumeUp => "vol+",
            Self::VolumeDown => "vol-",
        }
    }
}

pub fn run(action: Action) -> i32 {
    match run_inner(action) {
        Ok(()) => 0,
        Err(err) => {
            eprintln!("watchers: {err}");
            1
        }
    }
}

fn run_inner(action: Action) -> Result<(), String> {
    let mut mainloop = Mainloop::new().ok_or_else(|| "could not create PulseAudio main loop".to_string())?;
    let mut context = pulse::connect(&mut mainloop, "watchers")?;
    let sinks = pulse::collect_sinks(&mut mainloop, &mut context)?;

    let mut focus = focus::read_focus();
    let active_pid = focus::resolve_active_pid(&focus);
    if focus.pname.is_empty() {
        focus.pname = active_pid.and_then(focus::proc_comm).unwrap_or_default();
    }

    let target_pids = active_pid.map(focus::descendants).unwrap_or_default();
    let names = focus::match_names(&focus);

    let matched: Vec<Sink> = sinks
        .iter()
        .filter(|sink| focus::sink_matches(&sink.info, &target_pids, &names))
        .cloned()
        .collect();

    if matched.is_empty() {
        println!("No matching streams found.");
        return Ok(());
    }

    let mut changed: Vec<(u32, bool, u8)> = Vec::with_capacity(matched.len());
    let mut operations = Vec::with_capacity(matched.len());
    for sink in &matched {
        match action {
            Action::Toggle => {
                let muted = !sink.muted;
                operations.push(context.introspect().set_sink_input_mute(sink.index, muted, None));
                changed.push((sink.index, muted, sink.percent()));
            }
            Action::VolumeUp | Action::VolumeDown => {
                let percent = pulse::stepped_percent(sink.percent(), action == Action::VolumeUp);
                let volumes = pulse::channel_volumes(sink.channel_count(), percent);
                operations.push(context.introspect().set_sink_input_volume(
                    sink.index,
                    &volumes,
                    None,
                ));
                changed.push((sink.index, sink.muted, percent));
            }
        }
    }

    // The process exits right after this, so make sure the server actually received the change.
    for operation in &operations {
        pulse::wait_operation(&mut mainloop, operation)?;
    }

    let label = matched[0].label();
    if let Some((_index, muted, percent)) = changed.first().copied() {
        // The requested state is authoritative; reading it back races the server applying it.
        match action {
            Action::Toggle => {
                focus::set_mute_lock(&focus.pname, muted);
                osd::show_text("audio-headphones", "Toggling mute");
            }
            Action::VolumeUp | Action::VolumeDown => {
                osd::player_volume_changed(percent, &label, "audio-volume-high");
            }
        }
    }

    println!("{} {} stream(s).", action.name(), matched.len());
    Ok(())
}
