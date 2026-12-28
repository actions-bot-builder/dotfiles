//! Window-focus watcher for KDE Plasma (`watchers focus`, part of `watchers daemon`).
//!
//! The FocusNotifier KWin script calls `scot.massie.FocusNotifier.notifyOfFocus` on every
//! window activation. Historically that message was picked up by a bash listener that forked
//! `dbus-monitor`, `ps` and a shell per focus change before finally poking Kanata. This module
//! owns the same D-Bus name, so the compositor talks to us directly:
//!
//! * `/tmp/FocusNotifier/*.txt` is published for consumers that still read it,
//! * Kanata's layer is switched over its TCP control port,
//! * no process is spawned per focus change.

mod config;
mod kanata;
mod rules;

use std::env;
use std::fs;
use std::path::Path;
use std::sync::Arc;
use std::time::Duration;

use zbus::blocking::Connection;
use zbus::interface;

use self::config::{Config, ConfigStore};

const DESTINATION: &str = "scot.massie.FocusNotifier";
const OBJECT_PATH: &str = "/scot/massie/FocusNotifier";

/// Directory FocusNotifier state is published to. The environment variable wins so the daemon
/// can be exercised without touching a live session; otherwise the config file decides.
fn state_dir(config: &Config) -> String {
    env::var("FOCUS_WATCHER_STATE_DIR").unwrap_or_else(|_| config.state_dir.clone())
}

struct FocusService {
    osd_enabled: bool,
    config: Arc<ConfigStore>,
}

#[interface(name = "scot.massie.FocusNotifier")]
impl FocusService {
    #[zbus(name = "notifyOfFocus")]
    fn notify_of_focus(&self, payload: &str) {
        // Snapshot per event so a live reload can swap the rules mid-session.
        let config = self.config.snapshot();
        handle_focus(payload, self.osd_enabled, &config);
    }
}

/// Applies one focus update: publish state, switch the Kanata layer, emit warnings.
fn handle_focus(payload: &str, osd_enabled: bool, config: &Config) {
    let mut state = rules::parse_payload(payload);

    // The PID is the authoritative source for the process name; recomputing it in-process
    // replaces the old `ps -p <pid> -o comm=` fork.
    if let Some(pid) = state.pid {
        if let Some(comm) = rules::process_comm(pid) {
            state.pname = comm;
        }
    }

    if let Err(err) = publish_state(&state, config) {
        eprintln!("watchers: could not publish focus state: {err}");
    }

    let layer = config.layer_for(&state);
    if let Err(err) = kanata::send_layer(&config.kanata_addr, layer) {
        eprintln!("watchers: could not apply layer '{layer}': {err}");
    }

    if osd_enabled {
        if let Some(warning) = config.warning_for(&state, &read_ee_mode(config)) {
            let icon = warning.icon.clone();
            let text = warning.message.clone();
            // Off the D-Bus service thread: the OSD is nice-to-have and must never delay
            // the next focus event.
            std::thread::spawn(move || {
                crate::osd::show_text(&icon, &text);
            });
        }
    }
}

fn publish_state(state: &rules::FocusState, config: &Config) -> std::io::Result<()> {
    publish_state_in(Path::new(&state_dir(config)), state)
}

fn publish_state_in(dir: &Path, state: &rules::FocusState) -> std::io::Result<()> {
    fs::create_dir_all(dir)?;

    let pid = state.pid.map(|pid| pid.to_string()).unwrap_or_else(|| "unknown".to_string());
    // Write-then-rename so readers never observe a half-written value.
    for (name, value) in [
        ("pid.txt", pid.as_str()),
        ("pname.txt", state.pname.as_str()),
        ("wname.txt", state.wname.as_str()),
        ("wclass.txt", state.wclass.as_str()),
        ("wcaption.txt", state.wcaption.as_str()),
    ] {
        let target = dir.join(name);
        let temporary = dir.join(format!(".{name}.tmp"));
        fs::write(&temporary, value)?;
        fs::rename(&temporary, &target)?;
    }
    Ok(())
}

fn read_ee_mode(config: &Config) -> String {
    fs::read_to_string(&config.easyeffects_state_file)
        .map(|mode| mode.trim().to_string())
        .unwrap_or_default()
}



pub fn run_daemon() -> ! {
    // A broken config at startup must be loud instead of being silently replaced, because the
    // whole point of the file is that it decides where keystrokes go.
    let config = match Config::load() {
        Ok(config) => ConfigStore::new(config),
        Err(err) => {
            eprintln!("watchers: {err}");
            std::process::exit(1);
        }
    };
    let config = Arc::new(config);
    config::spawn_reload_watcher(config.clone());

    loop {
        match daemon_once(config.clone()) {
            Ok(()) => std::process::exit(0),
            Err(err) => {
                eprintln!("watchers: {err}; retrying in 2s");
                std::thread::sleep(Duration::from_secs(2));
            }
        }
    }
}

fn daemon_once(config: Arc<ConfigStore>) -> Result<(), Box<dyn std::error::Error>> {
    let connection = Connection::session()?;
    connection.object_server().at(
        OBJECT_PATH,
        FocusService {
            osd_enabled: true,
            config,
        },
    )?;
    connection.request_name(DESTINATION)?;

    eprintln!("watchers: focus listening on {DESTINATION}");
    loop {
        std::thread::park();
    }
}

fn print_usage() {
    eprintln!(
        "Usage:
  watchers focus [daemon]        run the focus daemon (systemd: watchers.service)
  watchers focus notify <block>  process a single §-formatted FocusNotifier block
  watchers focus decide [opts]   print the layer for a window without touching the session
                                 --class <wclass> --pname <pname> --caption <wcaption>
                                 --name <wname> --pid <pid>"
    );
}

fn one_shot_notify(args: &[String]) -> i32 {
    if args.is_empty() {
        print_usage();
        return 2;
    }
    let config = load_config_or_exit();
    handle_focus(&args.join(" "), false, &config);
    0
}

fn load_config_or_exit() -> Config {
    match Config::load() {
        Ok(config) => config,
        Err(err) => {
            eprintln!("watchers: {err}");
            std::process::exit(1);
        }
    }
}

fn one_shot_decide(args: &[String]) -> i32 {
    let config = load_config_or_exit();
    let mut state = rules::FocusState::default();
    let mut iter = args.iter();
    while let Some(flag) = iter.next() {
        let Some(value) = iter.next() else {
            eprintln!("watchers: {flag} needs a value");
            return 2;
        };
        match flag.as_str() {
            "--class" => state.wclass = value.clone(),
            "--pname" => state.pname = value.clone(),
            "--caption" => state.wcaption = value.clone(),
            "--name" => state.wname = value.clone(),
            "--pid" => state.pid = value.parse().ok(),
            other => {
                eprintln!("watchers: unknown option '{other}'");
                return 2;
            }
        }
    }
    println!("{}", config.layer_for(&state));
    0
}

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        None | Some("daemon") => run_daemon(),
        Some("--help" | "-h" | "help") => {
            print_usage();
            0
        }
        Some("notify") => one_shot_notify(&args[1..]),
        Some("decide") => one_shot_decide(&args[1..]),
        Some(other) => {
            eprintln!("watchers: unknown focus command '{other}'");
            print_usage();
            2
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-focus-state-{}-{}",
                std::process::id(),
                NEXT_DIR.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn publish_state_writes_all_files_and_replaces_them_atomically() {
        let dir = TestDir::new();
        let target = dir.0.join("nested/focus");
        let mut state = rules::FocusState {
            pid: Some(1234),
            pname: "firefox".to_owned(),
            wname: "Mozilla Firefox".to_owned(),
            wclass: "firefox".to_owned(),
            wcaption: "Title: with colon".to_owned(),
        };
        publish_state_in(&target, &state).unwrap();
        assert_eq!(fs::read_to_string(target.join("pid.txt")).unwrap(), "1234");
        assert_eq!(fs::read_to_string(target.join("pname.txt")).unwrap(), "firefox");
        assert_eq!(
            fs::read_to_string(target.join("wname.txt")).unwrap(),
            "Mozilla Firefox"
        );
        assert_eq!(fs::read_to_string(target.join("wclass.txt")).unwrap(), "firefox");
        assert_eq!(
            fs::read_to_string(target.join("wcaption.txt")).unwrap(),
            "Title: with colon"
        );
        let mut names = fs::read_dir(&target)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
            .collect::<Vec<_>>();
        names.sort();
        assert_eq!(
            names.iter().map(String::as_str).collect::<Vec<_>>(),
            vec!["pid.txt", "pname.txt", "wcaption.txt", "wclass.txt", "wname.txt"]
        );

        state.pid = None;
        state.wcaption = "Short".to_owned();
        publish_state_in(&target, &state).unwrap();
        assert_eq!(fs::read_to_string(target.join("pid.txt")).unwrap(), "unknown");
        assert_eq!(fs::read_to_string(target.join("wcaption.txt")).unwrap(), "Short");
        let mut after = fs::read_dir(&target)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
            .collect::<Vec<_>>();
        after.sort();
        assert_eq!(after, names);
    }

    #[test]
    fn publish_state_reports_directory_creation_failure() {
        let dir = TestDir::new();
        let blocked = dir.0.join("not-a-directory");
        fs::write(&blocked, b"x").unwrap();
        assert!(publish_state_in(&blocked, &rules::FocusState::default()).is_err());
    }
}
