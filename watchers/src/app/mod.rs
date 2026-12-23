//! Focus-aware audio manager for KDE Plasma (`watchers app`, part of `watchers daemon`).
//!
//! Subcommands, also reachable from the top level for the Kanata bindings:
//!   daemon (default)  run the event-driven audio focus manager (systemd user service)
//!   toggle            mute/unmute the focused window's audio (with mute lock)
//!   vol+ / vol-       raise/lower the focused window's audio by one volume step
//!
//! The daemon listens to PulseAudio's native subscription API plus inotify on the FocusNotifier
//! state, so it never forks `pactl`, `ps`, `cat` or a shell.
//!
//! It also switches the EasyEffects mode while a configured application (mpv, a browser, ...)
//! is actively playing sound, and back to the default mode when playback stops. Which
//! applications do that, and which mode they request, lives in `audio_modes` in the same
//! `watchers/app-watcher.json`.

mod actions;
pub mod config;
pub mod daemon;
mod focus;
mod modes;
mod mpris;
mod pulse;

fn print_usage() {
    eprintln!(
        "Usage:
  watchers app [daemon]          run the focus-aware audio manager (systemd: watchers.service)
  watchers app toggle            mute/unmute the focused window's audio (with mute lock)
  watchers app vol+ | vol-       raise/lower the focused window's audio by one volume step
  watchers toggle | vol+ | vol-  same actions without the `app` prefix (Kanata bindings)"
    );
}

pub fn run(args: &[String]) -> i32 {
    // Rules come from ~/.config/watchers/app-watcher.json. A malformed file is fatal: silently
    // falling back would mean muting the wrong apps, which is worse than not starting.
    if let Err(err) = config::init() {
        eprintln!("watchers: {err}");
        std::process::exit(1);
    }

    match args.first().map(String::as_str) {
        None | Some("daemon") => daemon::run(),
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => match actions::Action::from_arg(other) {
            Some(action) => actions::run(action),
            None => {
                eprintln!("watchers: unknown app command '{other}'");
                print_usage();
                2
            }
        },
    }
}
