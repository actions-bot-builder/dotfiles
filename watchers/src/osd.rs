//! KDE Plasma OSD notifications over D-Bus.
//!
//! These replace the `qdbus6 org.kde.plasmashell /org/kde/osdService ...` calls (and the process
//! spawn that came with them). Shared by the focus, app-audio and audio-health watchers.

use crate::dbus::{clear_session, session};

const DESTINATION: &str = "org.kde.plasmashell";
const PATH: &str = "/org/kde/osdService";
const INTERFACE: &str = "org.kde.osdService";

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
