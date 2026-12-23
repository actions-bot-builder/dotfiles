//! KDE Plasma OSD notifications over D-Bus.
//!
//! These replace the `qdbus6 org.kde.plasmashell /org/kde/osdService ...` calls (and the process
//! spawn that came with them). Shared by the focus, app-audio and audio-health watchers.

use std::sync::{Mutex, OnceLock};
use std::time::Duration;

use zbus::blocking::connection::Builder;
use zbus::blocking::Connection;

const DESTINATION: &str = "org.kde.plasmashell";
const PATH: &str = "/org/kde/osdService";
const INTERFACE: &str = "org.kde.osdService";

static SESSION: OnceLock<Mutex<Option<Connection>>> = OnceLock::new();

fn session() -> Option<Connection> {
    let cell = SESSION.get_or_init(|| Mutex::new(None));
    let mut guard = cell.lock().unwrap_or_else(|p| p.into_inner());
    if guard.is_none() {
        *guard = Builder::session()
            .ok()?
            .method_timeout(Duration::from_millis(800))
            .build()
            .ok();
    }
    guard.clone()
}

fn clear_session() {
    if let Some(cell) = SESSION.get() {
        *cell.lock().unwrap_or_else(|p| p.into_inner()) = None;
    }
}

pub fn show_text(icon: &str, text: &str) {
    let Some(connection) = session() else {
        return;
    };
    if connection
        .call_method(
            Some(DESTINATION),
            PATH,
            Some(INTERFACE),
            "showText",
            &(icon, text),
        )
        .is_err()
    {
        clear_session();
    }
}

pub fn player_volume_changed(percent: u8, label: &str, icon: &str) {
    let Some(connection) = session() else {
        return;
    };
    if connection
        .call_method(
            Some(DESTINATION),
            PATH,
            Some(INTERFACE),
            "mediaPlayerVolumeChanged",
            &(i32::from(percent), label, icon),
        )
        .is_err()
    {
        clear_session();
    }
}
