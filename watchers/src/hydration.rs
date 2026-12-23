//! Low-overhead KDE Plasma StatusNotifierItem (SNI) tray reminder for hydration.
//!
//! Exposes an SNI interface on the session bus without pulling in any GUI toolkit to minimize
//! RAM usage. Every configured interval the tray icon reminds for a sip. A single click
//! (left, right or middle) acknowledges the whole reminder; the tray icon is removed 1 second
//! after that click.
//!
//! No DBusMenu is advertised (`ItemIsMenu = false`, `Menu = "/"`), so Plasma routes every click
//! straight to Activate/ContextMenu/SecondaryActivate. This matters because KDE's menu client
//! delivers menu activations via the batched `Events` method, not `Event` — a menu-based
//! dismissal would never fire here.

use std::path::{Path, PathBuf};
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::time::{Duration, Instant};

use zbus::blocking::connection::Builder;
use zbus::blocking::Connection;
use zbus::interface;
use zbus::object_server::SignalEmitter;
use zbus::zvariant::{ObjectPath, OwnedObjectPath};

use crate::app::config::config;

type ToolTipIconPixmap = (i32, i32, Vec<u8>);
type ToolTip = (String, Vec<ToolTipIconPixmap>, String, String);

const SNI_PATH: &str = "/StatusNotifierItem";
const WATCHER_DEST: &str = "org.kde.StatusNotifierWatcher";
const WATCHER_PATH: &str = "/StatusNotifierWatcher";

pub fn run_daemon() -> ! {
    let mut watcher = HydrationWatcher::new();
    loop {
        if let Err(err) = watcher.run() {
            eprintln!("watchers hydration: {err}; restarting in 2s");
            std::thread::sleep(Duration::from_secs(2));
        }
    }
}

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        None | Some("daemon") => run_daemon(),
        Some("status") => {
            let interval = config().hydration.interval_min;
            let icon = config().hydration.icon_path.clone();
            println!("Hydration: interval={interval}m, icon={icon}");
            0
        }
        Some("trigger") => {
            let mut watcher = HydrationWatcher::new();
            watcher.add_sips(1);
            if let Err(err) = watcher.run() {
                eprintln!("watchers hydration: {err}");
                return 1;
            }
            0
        }
        Some("-h" | "--help" | "help") => {
            eprintln!(
                "Usage: watchers hydration [command]
Commands:
  daemon (default)   run hydration reminder loop
  status             print hydration configuration
  trigger            force one sip immediately and show tray icon"
            );
            0
        }
        Some(other) => {
            eprintln!("watchers: unknown hydration command '{other}'");
            2
        }
    }
}

const REMOVE_DELAY: Duration = Duration::from_secs(1);

#[derive(Debug)]
struct SharedState {
    sips_needed: u32,
    last_click: Instant,
    last_required_click_at: Option<Instant>,
    remove_requested: bool,
}

impl SharedState {
    fn new() -> Self {
        Self {
            sips_needed: 0,
            last_click: Instant::now() - Duration::from_secs(10),
            last_required_click_at: None,
            remove_requested: false,
        }
    }

    fn sips_text(&self) -> String {
        match self.sips_needed {
            1 => "1 sip needed".to_string(),
            n => format!("{n} sips needed"),
        }
    }

    /// A single click acknowledges the whole reminder, however many intervals were missed.
    fn acknowledge(&mut self) -> bool {
        if self.sips_needed == 0 {
            return false;
        }
        self.sips_needed = 0;
        self.last_required_click_at = Some(Instant::now());
        self.remove_requested = true;
        true
    }
}

/// State shared with the D-Bus click handlers. The condition variable lets the
/// main loop sleep until a deadline or a click instead of polling.
struct Shared {
    state: Mutex<SharedState>,
    wake: Condvar,
}

impl Shared {
    fn new() -> Self {
        Self {
            state: Mutex::new(SharedState::new()),
            wake: Condvar::new(),
        }
    }

    fn lock(&self) -> MutexGuard<'_, SharedState> {
        self.state
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner())
    }

    fn notify(&self) {
        self.wake.notify_all();
    }
}

fn removal_deadline(state: &SharedState) -> Option<Instant> {
    if state.remove_requested && state.sips_needed == 0 {
        state.last_required_click_at.map(|at| at + REMOVE_DELAY)
    } else {
        None
    }
}

struct StatusNotifierItem {
    shared: Arc<Shared>,
    icon_theme_path: String,
    icon_name: String,
}

#[interface(name = "org.kde.StatusNotifierItem")]
impl StatusNotifierItem {
    #[zbus(property)]
    fn category(&self) -> &str {
        "ApplicationStatus"
    }

    #[zbus(property)]
    fn id(&self) -> &str {
        "hydration"
    }

    #[zbus(property)]
    fn title(&self) -> &str {
        "Hydration"
    }

    #[zbus(property)]
    fn status(&self) -> &str {
        "Active"
    }

    #[zbus(property)]
    fn window_id(&self) -> i32 {
        0
    }

    #[zbus(property)]
    fn icon_theme_path(&self) -> &str {
        &self.icon_theme_path
    }

    #[zbus(property)]
    fn icon_name(&self) -> &str {
        &self.icon_name
    }

    // Left click must call Activate, not open a menu.
    #[zbus(property)]
    fn item_is_menu(&self) -> bool {
        false
    }

    // "/" means "no menu". With no menu, Plasma calls ContextMenu on right click
    // instead of rendering a DBusMenu (whose clicks KDE sends via `Events`).
    #[zbus(property)]
    fn menu(&self) -> OwnedObjectPath {
        ObjectPath::try_from("/").unwrap().into()
    }

    #[zbus(property)]
    fn tool_tip(&self) -> ToolTip {
        let text = self.shared.lock().sips_text();
        (
            self.icon_name.clone(),
            Vec::new(),
            "Hydration".to_string(),
            text,
        )
    }

    #[zbus(name = "ContextMenu")]
    async fn context_menu(
        &self,
        #[zbus(signal_emitter)] emitter: SignalEmitter<'_>,
        _x: i32,
        _y: i32,
    ) {
        self.register_click(&emitter).await;
    }

    #[zbus(name = "Activate")]
    async fn activate(&self, #[zbus(signal_emitter)] emitter: SignalEmitter<'_>, _x: i32, _y: i32) {
        self.register_click(&emitter).await;
    }

    #[zbus(name = "SecondaryActivate")]
    async fn secondary_activate(
        &self,
        #[zbus(signal_emitter)] emitter: SignalEmitter<'_>,
        _x: i32,
        _y: i32,
    ) {
        self.register_click(&emitter).await;
    }

    #[zbus(name = "Scroll")]
    fn scroll(&self, _delta: i32, _orientation: &str) {}
}

impl StatusNotifierItem {
    async fn register_click(&self, emitter: &SignalEmitter<'_>) {
        let acknowledged = {
            let mut state = self.shared.lock();
            let now = Instant::now();
            if now.duration_since(state.last_click) < Duration::from_millis(150) {
                return;
            }
            state.last_click = now;
            state.acknowledge()
        };
        if !acknowledged {
            return;
        }

        self.shared.notify();
        let _ = emitter
            .emit("org.kde.StatusNotifierItem", "NewToolTip", &())
            .await;
    }
}

fn is_after_night_hour(hour: i32) -> bool {
    !(9..21).contains(&hour)
}

fn is_after_night_local() -> bool {
    unsafe {
        let now = libc::time(std::ptr::null_mut());
        let mut tm: libc::tm = std::mem::zeroed();
        if libc::localtime_r(&now, &mut tm).is_null() {
            return false;
        }
        is_after_night_hour(tm.tm_hour)
    }
}

pub struct HydrationWatcher {
    shared: Arc<Shared>,
    active_connection: Option<Connection>,
    service_name: String,
    next_check: Instant,
    last_shown_sips: u32,
}

fn interval_duration() -> Duration {
    let secs = config().hydration.interval_min.max(1).saturating_mul(60);
    Duration::from_secs(secs)
}

impl HydrationWatcher {
    pub fn new() -> Self {
        let shared = Arc::new(Shared::new());
        let next_check = Instant::now() + interval_duration();
        Self {
            shared,
            active_connection: None,
            service_name: format!(
                "org.kde.StatusNotifierItem-{}-hydration",
                std::process::id()
            ),
            next_check,
            last_shown_sips: 0,
        }
    }

    pub fn add_sips(&mut self, count: u32) {
        let mut state = self.shared.lock();
        state.sips_needed = state.sips_needed.saturating_add(count);
        state.last_required_click_at = None;
        state.remove_requested = false;
        drop(state);
        self.shared.notify();
    }

    fn resolve_icon_paths(&self) -> (String, String) {
        let raw_path = &config().hydration.icon_path;
        let expanded = if let Some(stripped) = raw_path.strip_prefix("~/") {
            if let Ok(home) = std::env::var("HOME") {
                PathBuf::from(home).join(stripped)
            } else {
                PathBuf::from(raw_path)
            }
        } else {
            PathBuf::from(raw_path)
        };
        let dir = expanded
            .parent()
            .unwrap_or_else(|| Path::new("."))
            .to_string_lossy()
            .to_string();
        let name = expanded
            .file_stem()
            .map(|s| s.to_string_lossy().to_string())
            .unwrap_or_else(|| "water-bottle".to_string());
        (dir, name)
    }

    fn show_tray(&mut self) -> Result<(), String> {
        if let Some(conn) = &self.active_connection {
            let _ = conn.emit_signal(
                None::<()>,
                SNI_PATH,
                "org.kde.StatusNotifierItem",
                "NewToolTip",
                &(),
            );
            return Ok(());
        }

        let (icon_theme_path, icon_name) = self.resolve_icon_paths();
        let conn = Builder::session()
            .map_err(|e| format!("session bus connection failed: {e}"))?
            .build()
            .map_err(|e| format!("session bus build failed: {e}"))?;

        let sni = StatusNotifierItem {
            shared: Arc::clone(&self.shared),
            icon_theme_path,
            icon_name,
        };
        conn.object_server()
            .at(SNI_PATH, sni)
            .map_err(|e| format!("could not export SNI: {e}"))?;
        conn.request_name(self.service_name.as_str())
            .map_err(|e| format!("could not request service name {}: {e}", self.service_name))?;

        let _ = conn.call_method(
            Some(WATCHER_DEST),
            WATCHER_PATH,
            Some(WATCHER_DEST),
            "RegisterStatusNotifierItem",
            &(self.service_name.as_str(),),
        );

        self.active_connection = Some(conn);
        Ok(())
    }

    fn hide_tray(&mut self) {
        self.last_shown_sips = 0;
        if let Some(conn) = self.active_connection.take() {
            let _ = conn.emit_signal(
                None::<()>,
                SNI_PATH,
                "org.kde.StatusNotifierItem",
                "NewStatus",
                &("Passive",),
            );
            let _ = conn.release_name(self.service_name.as_str());
            let _ = conn
                .object_server()
                .remove::<StatusNotifierItem, _>(SNI_PATH);
        }
    }

    pub fn run(&mut self) -> Result<(), String> {
        loop {
            let interval = interval_duration();
            let now = Instant::now();

            if now >= self.next_check {
                // One reminder per wake-up; a reminder due while a dismissal is in flight
                // is dropped so it cannot cancel the pending removal. Reminders are paused
                // from 21:00 to 09:00 local time.
                let should_remind = {
                    let state = self.shared.lock();
                    !state.remove_requested && !is_after_night_local()
                };
                if should_remind {
                    self.add_sips(1);
                }
                self.next_check = now + interval;
            }

            let (sips, removal_ready) = {
                let state = self.shared.lock();
                let removal_ready = state.remove_requested
                    && state.sips_needed == 0
                    && state
                        .last_required_click_at
                        .is_some_and(|at| at.elapsed() >= REMOVE_DELAY);
                (state.sips_needed, removal_ready)
            };

            if sips > 0 && (self.active_connection.is_none() || sips != self.last_shown_sips) {
                self.show_tray()?;
                self.last_shown_sips = sips;
            }

            if removal_ready {
                self.hide_tray();
                {
                    let mut state = self.shared.lock();
                    if state.sips_needed == 0 {
                        state.remove_requested = false;
                        state.last_required_click_at = None;
                    }
                }
                self.next_check = Instant::now() + interval;
            }

            // Sleep until the next reminder or dismissal deadline, waking early only for
            // clicks. This turns the idle loop into zero wakeups between reminders.
            let state = self.shared.lock();
            let mut deadline = self.next_check;
            if let Some(remove_at) = removal_deadline(&state) {
                deadline = deadline.min(remove_at);
            }
            let wait = deadline.saturating_duration_since(Instant::now());
            if !wait.is_zero() {
                let _ = self
                    .shared
                    .wake
                    .wait_timeout(state, wait)
                    .unwrap_or_else(|poisoned| poisoned.into_inner());
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sips_text_pluralization() {
        let mut state = SharedState::new();
        state.sips_needed = 0;
        assert_eq!(state.sips_text(), "0 sips needed");
        state.sips_needed = 1;
        assert_eq!(state.sips_text(), "1 sip needed");
        state.sips_needed = 4;
        assert_eq!(state.sips_text(), "4 sips needed");
    }

    #[test]
    fn acknowledge_clears_every_missed_reminder() {
        let mut state = SharedState::new();
        state.sips_needed = 4;
        state.last_required_click_at = None;
        assert!(state.acknowledge());
        assert_eq!(state.sips_needed, 0);
        assert!(state.remove_requested);
        assert!(state.last_required_click_at.is_some());
        assert_eq!(state.sips_text(), "0 sips needed");
    }

    #[test]
    fn acknowledge_without_a_reminder_does_nothing() {
        let mut state = SharedState::new();
        assert!(!state.acknowledge());
        assert!(!state.remove_requested);
        assert!(state.last_required_click_at.is_none());
    }

    #[test]
    fn removal_deadline_is_one_second_after_acknowledgement() {
        let mut state = SharedState::new();
        state.sips_needed = 2;
        assert!(state.acknowledge());
        let acknowledged_at = state.last_required_click_at.expect("acknowledged time");
        assert_eq!(
            removal_deadline(&state),
            Some(acknowledged_at + REMOVE_DELAY)
        );

        state.sips_needed = 1;
        assert_eq!(removal_deadline(&state), None);
        state.sips_needed = 0;
        state.remove_requested = false;
        assert_eq!(removal_deadline(&state), None);
    }

    #[test]
    fn cutoff_after_21_hour_test() {
        assert!(!is_after_night_hour(9));
        assert!(!is_after_night_hour(20));
        assert!(is_after_night_hour(21));
        assert!(is_after_night_hour(22));
        assert!(is_after_night_hour(23));
        assert!(is_after_night_hour(0));
        assert!(is_after_night_hour(8));
    }

    #[test]
    fn icon_path_resolver_parses_stem_and_dir() {
        let watcher = HydrationWatcher::new();
        let (dir, name) = watcher.resolve_icon_paths();
        assert_eq!(name, "water-bottle");
        assert!(std::path::Path::new(&dir).ends_with("watchers"));
    }
}
