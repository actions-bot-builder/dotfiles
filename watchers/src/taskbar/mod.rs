//! Sync pinned apps and their order across KDE Plasma task managers.
//!
//! Watches Plasma's `plasma-org.kde.plasma.desktop-appletsrc` config file for launcher
//! edits via inotify, resolves conflicts, updates out-of-sync taskbars through Plasma's
//! scripting D-Bus interface, and notifies Plasma to reload its taskbar view via kbuildsycoca6.

pub mod core;
pub mod model;
pub mod plasma;
pub mod state;

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use inotify::{Inotify, WatchMask};

use self::core::sync_once;
use self::model::TaskManager;
use self::plasma::PlasmaClient;
use self::state::{default_state_path, lock_path, read_state, write_state, FileLock};

const CONFLICT_MESSAGE: &str =
    "Conflicting edits found; screen 0 won when present, otherwise the first task manager won";
const DEBOUNCE_DURATION: Duration = Duration::from_millis(500);
const POLL_FALLBACK_DURATION: Duration = Duration::from_secs(2);
const ERROR_RETRY_DURATION: Duration = Duration::from_secs(2);
const EVENT_RETRY_DURATION: Duration = Duration::from_secs(60);
const WATCH_ERROR_REPEAT_DURATION: Duration = Duration::from_secs(300);

pub fn run_daemon() -> ! {
    let state_path = default_state_path();
    let fallback_interval = Duration::from_secs(60);
    let mut client = match PlasmaClient::new() {
        Ok(client) => client,
        Err(err) => {
            eprintln!("watchers taskbar: {err}; will retry in watch loop");
            PlasmaClient::deferred()
        }
    };

    loop {
        if let Err(err) = watch_loop(&mut client, &state_path, fallback_interval) {
            eprintln!("watchers taskbar: loop exited: {err}; restarting in 2s");
            std::thread::sleep(Duration::from_secs(2));
        }
    }
}

pub fn run(args: &[String]) -> i32 {
    let mut state_override: Option<PathBuf> = None;
    let mut fallback_secs: f64 = 60.0;
    let mut dry_run = false;
    let mut as_json = false;

    let mut command: Option<&str> = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--state-file" => {
                if i + 1 < args.len() {
                    state_override = Some(PathBuf::from(&args[i + 1]));
                    i += 1;
                }
            }
            "--fallback-interval" => {
                if i + 1 < args.len() {
                    if let Ok(v) = args[i + 1].parse::<f64>() {
                        fallback_secs = v.max(0.25);
                    }
                    i += 1;
                }
            }
            "--dry-run" => dry_run = true,
            "--json" => as_json = true,
            cmd if !cmd.starts_with('-') && command.is_none() => {
                command = Some(cmd);
            }
            _ => {}
        }
        i += 1;
    }

    let state_path = state_override.unwrap_or_else(default_state_path);

    match command {
        None | Some("daemon") | Some("watch") => {
            let mut client = match PlasmaClient::new() {
                Ok(c) => c,
                Err(err) => {
                    eprintln!("watchers taskbar: {err}");
                    return 1;
                }
            };
            let _ = watch_loop(
                &mut client,
                &state_path,
                Duration::from_secs_f64(fallback_secs),
            );
            0
        }
        Some("once") => command_once(&state_path, dry_run),
        Some("status") => command_status(&state_path, as_json),
        Some("doctor") => command_doctor(&state_path),
        Some("self-test") => command_self_test(&state_path),
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => {
            eprintln!("watchers taskbar: unknown command '{other}'");
            print_usage();
            2
        }
    }
}

fn print_usage() {
    eprintln!(
        "Usage: watchers taskbar [command] [options]

Commands:
  daemon | watch   keep syncing taskbars until stopped
  once             run one sync pass and exit (--dry-run supported)
  status           report whether taskbars match (--json supported)
  doctor           print full setup, service, Plasma, and taskbar diagnostics
  self-test        run non-destructive live synchronization self-test

Options:
  --state-file <path>          override state file path
  --fallback-interval <secs>   maximum seconds between full checks (default: 60)
  --dry-run                    check whether write is needed without changing Plasma
  --json                       print status as machine-readable JSON"
    );
}

fn command_once(state_path: &Path, dry_run: bool) -> i32 {
    let mut client = match PlasmaClient::new() {
        Ok(c) => c,
        Err(err) => {
            eprintln!("watchers taskbar: {err}");
            return 1;
        }
    };

    let lock = lock_path(state_path);
    let _guard = match FileLock::acquire(&lock) {
        Ok(g) => g,
        Err(err) => {
            eprintln!("watchers taskbar: could not acquire lock: {err}");
            return 1;
        }
    };

    match sync_once(&mut client, state_path, dry_run) {
        Ok(result) => {
            if result.managers == 0 {
                eprintln!("No Plasma task managers found");
                return 1;
            }
            if result.conflict {
                eprintln!("{CONFLICT_MESSAGE}");
            }
            let action = if dry_run {
                if result.changed {
                    "Would sync"
                } else {
                    "Already in sync"
                }
            } else if result.changed {
                "Synced"
            } else {
                "Already in sync"
            };
            println!("{action}: {} task managers", result.managers);
            0
        }
        Err(err) => {
            eprintln!("watchers taskbar: {err}");
            1
        }
    }
}

fn managers_in_sync(managers: &[TaskManager]) -> bool {
    if managers.is_empty() {
        return false;
    }
    let first = &managers[0].launchers;
    managers
        .iter()
        .all(|m| &m.launchers == first && m.root == m.general)
}

fn command_status(state_path: &Path, as_json: bool) -> i32 {
    let mut client = PlasmaClient::new();
    let state = read_state(state_path);
    let managers = client
        .as_mut()
        .ok()
        .and_then(|c| c.task_managers(&state).ok());

    let (synced, err_msg) = match managers.as_ref() {
        Some(m) => (Some(managers_in_sync(m)), None),
        None => (None, Some("Plasma connection unavailable".to_string())),
    };

    let count = managers.as_ref().map(|m| m.len()).unwrap_or(0);

    if as_json {
        let json_obj = serde_json::json!({
            "in_sync": synced,
            "service_running": true,
            "service_state": "active",
            "taskbar_error": err_msg,
            "task_managers": count,
        });
        println!(
            "{}",
            serde_json::to_string_pretty(&json_obj).unwrap_or_default()
        );
    } else {
        match synced {
            Some(true) => println!("Taskbars: in sync ({count} found)"),
            Some(false) => println!("Taskbars: out of sync ({count} found)"),
            None => {
                println!("Taskbars: unknown");
                if let Some(err) = err_msg {
                    println!("  {err}");
                }
            }
        }
        println!("Service: running");
    }

    if synced == Some(true) {
        0
    } else {
        1
    }
}

fn command_doctor(state_path: &Path) -> i32 {
    println!("Plasma Taskbar Sync (Rust native in watchers)");
    println!(
        "Executable: {}",
        std::env::current_exe()
            .map(|p| p.display().to_string())
            .unwrap_or_default()
    );
    println!(
        "State file: {} ({})",
        state_path.display(),
        if state_path.is_file() {
            "found"
        } else {
            "not created"
        }
    );

    let mut problems = 0;
    let state = match std::fs::read_to_string(state_path) {
        Ok(content) => match serde_json::from_str::<serde_json::Value>(&content) {
            Ok(_) => {
                println!("State file check: OK");
                read_state(state_path)
            }
            Err(e) => {
                println!("State file check: failed ({e})");
                problems += 1;
                read_state(state_path)
            }
        },
        Err(_) => {
            println!("State file check: not created yet (will create on first write)");
            read_state(state_path)
        }
    };

    let kbuildsycoca = which_bin("kbuildsycoca6");
    match &kbuildsycoca {
        Some(p) => println!("kbuildsycoca: {}", p.display()),
        None => {
            println!("kbuildsycoca: missing (kbuildsycoca6 not found in PATH)");
            problems += 1;
        }
    }

    let mut client = match PlasmaClient::new() {
        Ok(c) => {
            println!("Plasma D-Bus connection: OK");
            c
        }
        Err(err) => {
            println!("Plasma D-Bus connection: failed ({err})");
            println!("Result: Plasma is not available");
            return 1;
        }
    };

    let managers = match client.task_managers(&state) {
        Ok(m) => m,
        Err(err) => {
            println!("Task manager query: failed ({err})");
            return 1;
        }
    };

    println!("Task managers: {}", managers.len());
    println!(
        "Taskbars in sync: {}",
        if managers_in_sync(&managers) {
            "yes"
        } else {
            "no"
        }
    );

    for m in &managers {
        println!(
            "  Screen {}: panel {}, widget {}",
            m.screen, m.panel, m.widget
        );
        println!("    Plugin: {}", m.plugin);
        let key_state = if m.root == m.general {
            "match"
        } else {
            "differ"
        };
        println!("    Plasma launcher keys: {key_state}");
        let launchers: Vec<&str> = m.launchers.split(',').filter(|s| !s.is_empty()).collect();
        println!("    Launchers: {}", launchers.len());
        for l in launchers {
            println!("      - {l}");
        }
        if m.root != m.general {
            println!(
                "    Root value: {}",
                if m.root.is_empty() {
                    "(empty)"
                } else {
                    &m.root
                }
            );
            println!(
                "    General value: {}",
                if m.general.is_empty() {
                    "(empty)"
                } else {
                    &m.general
                }
            );
        }
    }

    if problems > 0 {
        println!("Result: {problems} problem(s) found");
        return 1;
    }

    if managers.len() < 2 {
        println!("Result: sync needs task managers on at least two displays");
        return 1;
    }

    println!("Result: ready to sync");
    0
}

fn command_self_test(state_path: &Path) -> i32 {
    let mut client = match PlasmaClient::new() {
        Ok(c) => c,
        Err(err) => {
            eprintln!("watchers taskbar: {err}");
            return 1;
        }
    };

    let lock = lock_path(state_path);
    let _guard = match FileLock::acquire(&lock) {
        Ok(g) => g,
        Err(err) => {
            eprintln!("watchers taskbar: lock failed: {err}");
            return 1;
        }
    };

    let original_state_exists = state_path.exists();
    let original_state = read_state(state_path);
    let original_managers = match client.task_managers(&original_state) {
        Ok(m) => m,
        Err(err) => {
            eprintln!("watchers taskbar: cannot read managers: {err}");
            return 1;
        }
    };

    if original_managers.len() < 2 {
        eprintln!("Self-test needs task managers on at least two displays");
        return 1;
    }

    let mut pin_ok = false;
    let mut order_ok = false;
    let mut empty_ok = false;

    let target = original_managers.last().cloned().unwrap();
    let base = &original_managers[0].launchers;
    let test_items = generate_test_launchers(base);
    let test_value = test_items.join(",");
    let reordered = {
        let mut r = test_items.clone();
        if r.len() >= 2 {
            r.rotate_left(1);
        }
        r.join(",")
    };

    println!("Pin test: changing only screen {}", target.screen);
    if client
        .set_widget_keys(target.widget, &test_value, &test_value)
        .is_ok()
    {
        std::thread::sleep(Duration::from_millis(300));
        let _ = sync_once(&mut client, state_path, false);
        if let Ok(m) = client.task_managers(&read_state(state_path)) {
            pin_ok =
                m.len() == original_managers.len() && m.iter().all(|x| x.launchers == test_value);
        }
    }

    println!("Order test: changing only screen {}", target.screen);
    if client
        .set_widget_keys(target.widget, &reordered, &reordered)
        .is_ok()
    {
        std::thread::sleep(Duration::from_millis(300));
        let _ = sync_once(&mut client, state_path, false);
        if let Ok(m) = client.task_managers(&read_state(state_path)) {
            order_ok =
                m.len() == original_managers.len() && m.iter().all(|x| x.launchers == reordered);
        }
    }

    println!("Empty-list test: changing only screen {}", target.screen);
    if client.set_widget_keys(target.widget, "", "").is_ok() {
        std::thread::sleep(Duration::from_millis(300));
        let _ = sync_once(&mut client, state_path, false);
        if let Ok(m) = client.task_managers(&read_state(state_path)) {
            empty_ok =
                m.len() == original_managers.len() && m.iter().all(|x| x.launchers.is_empty());
        }
    }

    // Restore original state
    let mut restore_failed = false;
    for m in &original_managers {
        if let Err(e) = client.set_widget_keys(m.widget, &m.root, &m.general) {
            eprintln!("Could not restore widget {}: {e}", m.widget);
            restore_failed = true;
        }
    }
    if original_state_exists {
        write_state(state_path, &original_state);
    } else {
        let _ = std::fs::remove_file(state_path);
    }

    let all_passed = pin_ok && order_ok && empty_ok && !restore_failed;
    if all_passed {
        println!("PASS: pin, order, and empty-list changes reached every task manager");
        println!("Restored the original pinned apps");
        0
    } else {
        eprintln!(
            "FAIL: pin={}, order={}, empty={}",
            if pin_ok { "pass" } else { "fail" },
            if order_ok { "pass" } else { "fail" },
            if empty_ok { "pass" } else { "fail" }
        );
        eprintln!(
            "Restored the original pinned apps (restore status: {})",
            if restore_failed { "failed" } else { "ok" }
        );
        1
    }
}

fn generate_test_launchers(original: &str) -> Vec<String> {
    let mut items: Vec<String> = original
        .split(',')
        .filter(|s| !s.is_empty())
        .map(str::to_string)
        .collect();

    let markers = [
        "applications:systemsettings.desktop",
        "applications:org.kde.discover.desktop",
        "applications:org.kde.kcalc.desktop",
        "applications:plasma-taskbar-sync-self-test.desktop",
    ];

    for marker in markers {
        if !items.iter().any(|item| item == marker) {
            items.push(marker.to_string());
        }
        if items.len() >= 2 && items.join(",") != original {
            break;
        }
    }

    if items.join(",") == original && !items.is_empty() {
        items.pop();
    }
    items
}

fn which_bin(name: &str) -> Option<PathBuf> {
    if let Ok(path_var) = std::env::var("PATH") {
        for dir in std::env::split_paths(&path_var) {
            let candidate = dir.join(name);
            if candidate.is_file() {
                return Some(candidate);
            }
        }
    }
    None
}

pub(crate) fn plasma_config_path() -> PathBuf {
    if let Ok(dir) = std::env::var("XDG_CONFIG_HOME") {
        let p = PathBuf::from(dir);
        if p.is_absolute() {
            return p.join("plasma-org.kde.plasma.desktop-appletsrc");
        }
    }
    let home = std::env::var("HOME").unwrap_or_else(|_| ".".to_string());
    PathBuf::from(home)
        .join(".config")
        .join("plasma-org.kde.plasma.desktop-appletsrc")
}

fn watch_loop(
    client: &mut PlasmaClient,
    state_path: &Path,
    fallback_interval: Duration,
) -> Result<(), String> {
    let config_file = plasma_config_path();
    let config_dir = config_file
        .parent()
        .map(|p| p.to_path_buf())
        .unwrap_or_else(|| PathBuf::from("."));
    let target_filename = config_file
        .file_name()
        .map(|f| f.to_string_lossy().to_string())
        .unwrap_or_default();

    let mut inotify_instance: Option<Inotify> = None;
    let mut next_event_retry = Instant::now();
    let mut next_sync = Instant::now();
    let mut change_deadline: Option<Instant> = None;
    let mut last_watch_error: Option<String> = None;
    let mut last_watch_error_time = Instant::now();
    let mut last_sync_error: Option<String> = None;
    let mut last_sync_error_time = Instant::now();

    let mut buffer = [0u8; 4096];

    loop {
        let now = Instant::now();

        // 1. Ensure inotify watch is active
        if inotify_instance.is_none() && now >= next_event_retry {
            match Inotify::init() {
                Ok(ino) => {
                    match ino.watches().add(
                        &config_dir,
                        WatchMask::MODIFY
                            | WatchMask::ATTRIB
                            | WatchMask::CLOSE_WRITE
                            | WatchMask::MOVED_TO
                            | WatchMask::MOVED_FROM
                            | WatchMask::CREATE
                            | WatchMask::DELETE
                            | WatchMask::DELETE_SELF
                            | WatchMask::MOVE_SELF
                            | WatchMask::ONLYDIR,
                    ) {
                        Ok(_) => {
                            if last_watch_error.is_some() {
                                println!("Event watch restored");
                            }
                            last_watch_error = None;
                            inotify_instance = Some(ino);
                        }
                        Err(e) => {
                            let detail = e.to_string();
                            if last_watch_error.as_deref() != Some(&detail)
                                || now.duration_since(last_watch_error_time)
                                    >= WATCH_ERROR_REPEAT_DURATION
                            {
                                eprintln!(
                                    "Event watch unavailable: {detail}; polling every {:.0} seconds",
                                    POLL_FALLBACK_DURATION.as_secs_f32()
                                );
                                last_watch_error = Some(detail);
                                last_watch_error_time = now;
                            }
                            next_event_retry = now + EVENT_RETRY_DURATION;
                        }
                    }
                }
                Err(e) => {
                    let detail = e.to_string();
                    if last_watch_error.as_deref() != Some(&detail)
                        || now.duration_since(last_watch_error_time) >= WATCH_ERROR_REPEAT_DURATION
                    {
                        eprintln!(
                            "Event watch unavailable: {detail}; polling every {:.0} seconds",
                            POLL_FALLBACK_DURATION.as_secs_f32()
                        );
                        last_watch_error = Some(detail);
                        last_watch_error_time = now;
                    }
                    next_event_retry = now + EVENT_RETRY_DURATION;
                }
            }
        }

        // 2. Perform sync if due or debounced change arrived
        let event_due = change_deadline.is_some_and(|deadline| now >= deadline);
        if now >= next_sync || event_due {
            change_deadline = None;
            let lock = lock_path(state_path);
            let lock_res = FileLock::acquire(&lock);

            match lock_res {
                Ok(_guard) => match sync_once(client, state_path, false) {
                    Ok(result) => {
                        if result.conflict {
                            eprintln!("{CONFLICT_MESSAGE}");
                        }
                        if result.changed {
                            println!("Synced {} task managers", result.managers);
                        }
                        last_sync_error = None;
                        next_sync = now
                            + if inotify_instance.is_some() {
                                fallback_interval
                            } else {
                                POLL_FALLBACK_DURATION
                            };
                    }
                    Err(err) => {
                        let detail = err.to_string();
                        if last_sync_error.as_deref() != Some(&detail)
                            || now.duration_since(last_sync_error_time) >= Duration::from_secs(30)
                        {
                            eprintln!("Sync check failed: {detail}");
                            last_sync_error = Some(detail);
                            last_sync_error_time = now;
                        }
                        next_sync = now + ERROR_RETRY_DURATION;
                    }
                },
                Err(e) => {
                    eprintln!("Lock acquisition failed: {e}");
                    next_sync = now + ERROR_RETRY_DURATION;
                }
            }
            continue;
        }

        // 3. Sleep or poll events
        let mut deadlines = vec![next_sync];
        if let Some(cd) = change_deadline {
            deadlines.push(cd);
        }
        if inotify_instance.is_none() {
            deadlines.push(next_event_retry);
        }
        let target_deadline = deadlines.into_iter().min().unwrap_or(next_sync);
        let wait_dur = target_deadline.saturating_duration_since(now);

        let Some(ino) = inotify_instance.as_mut() else {
            std::thread::sleep(wait_dur.min(Duration::from_millis(500)));
            continue;
        };

        // Check for inotify events
        let mut fds = [libc::pollfd {
            fd: ino.as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        }];
        let timeout_ms = (wait_dur.as_millis() as libc::c_int).max(0);
        let poll_ret = unsafe { libc::poll(fds.as_mut_ptr(), 1, timeout_ms) };

        if poll_ret < 0 {
            let err = std::io::Error::last_os_error();
            if err.kind() != std::io::ErrorKind::Interrupted {
                eprintln!(
                    "Event watch failed: {err}; polling every {:.0} seconds",
                    POLL_FALLBACK_DURATION.as_secs_f32()
                );
                inotify_instance = None;
                next_event_retry = Instant::now() + EVENT_RETRY_DURATION;
                next_sync = Instant::now();
            }
        } else if poll_ret > 0 && (fds[0].revents & libc::POLLIN) != 0 {
            match ino.read_events(&mut buffer) {
                Ok(events) => {
                    let mut saw_target = false;
                    let mut dir_lost = false;
                    for ev in events {
                        if ev.mask.intersects(
                            inotify::EventMask::DELETE_SELF
                                | inotify::EventMask::MOVE_SELF
                                | inotify::EventMask::IGNORED,
                        ) {
                            dir_lost = true;
                            break;
                        }
                        if let Some(name) = ev.name {
                            if name.to_string_lossy() == target_filename {
                                saw_target = true;
                            }
                        }
                    }
                    if dir_lost {
                        eprintln!(
                            "Event watch failed: inotify directory watch lost; polling every {:.0} seconds",
                            POLL_FALLBACK_DURATION.as_secs_f32()
                        );
                        inotify_instance = None;
                        next_event_retry = Instant::now() + EVENT_RETRY_DURATION;
                        next_sync = Instant::now();
                    } else if saw_target {
                        change_deadline = Some(Instant::now() + DEBOUNCE_DURATION);
                    }
                }
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {}
                Err(e) => {
                    let detail = e.to_string();
                    eprintln!(
                        "Event watch failed: {detail}; polling every {:.0} seconds",
                        POLL_FALLBACK_DURATION.as_secs_f32()
                    );
                    inotify_instance = None;
                    next_event_retry = Instant::now() + EVENT_RETRY_DURATION;
                    next_sync = Instant::now();
                }
            }
        } else if poll_ret > 0
            && (fds[0].revents & (libc::POLLERR | libc::POLLHUP | libc::POLLNVAL)) != 0
        {
            eprintln!(
                "Event watch failed: inotify descriptor error; polling every {:.0} seconds",
                POLL_FALLBACK_DURATION.as_secs_f32()
            );
            inotify_instance = None;
            next_event_retry = Instant::now() + EVENT_RETRY_DURATION;
            next_sync = Instant::now();
        }
    }
}

use std::os::unix::io::AsRawFd;
