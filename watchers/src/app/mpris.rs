//! MPRIS playback state, used to tell "paused" from "the server has not corked the stream yet".
//!
//! PulseAudio/PipeWire only marks a stream corked when the client stops feeding it. Browsers keep
//! feeding silence for a while after a video is paused (Chrome does for around ten seconds), so a
//! sink input that looks "playing" can be silent for long enough to mask a newly started player.
//! The MPRIS `PlaybackStatus` changes as soon as the user pauses, which is the signal the mode
//! switcher needs.
//!
//! A matching player can only *downgrade* a stream: when no player owns it (plain mpv, a game,
//! ...) the stream is left exactly as the server reported it, so this stays useful without a
//! desktop integration. Status changes also wake the audio main loop, so resuming a browser
//! switches back to its mode without waiting for the next PulseAudio event.

use std::io::Write;
use std::os::unix::net::UnixStream;
use std::sync::OnceLock;
use std::time::Duration;

use zbus::blocking::{Connection, MessageIterator};
use zbus::message::Type;
use zbus::MatchRule;

use super::modes::Stream;

const PLAYER_PREFIX: &str = "org.mpris.MediaPlayer2.";
const PLAYER_PATH: &str = "/org/mpris/MediaPlayer2";
const ROOT_IFACE: &str = "org.mpris.MediaPlayer2";
const PLAYER_IFACE: &str = "org.mpris.MediaPlayer2.Player";

#[derive(Debug, Clone, PartialEq, Eq)]
struct Player {
    identity: String,
    desktop_entry: String,
    bus: String,
    status: String,
}

impl Player {
    fn is_playing(&self) -> bool {
        self.status.eq_ignore_ascii_case("playing")
    }

    /// Whether this player is evidently the one behind `stream`.
    fn owns(&self, stream: &Stream) -> bool {
        let stream_names = [&stream.pname, &stream.binary, &stream.app_name];
        let player_names = [&self.identity, &self.desktop_entry, &self.bus];
        stream_names.iter().any(|stream_name| {
            player_names
                .iter()
                .any(|player_name| names_match(stream_name, player_name))
        })
    }
}

/// The session-bus client used to read MPRIS; created once, on first use.
pub fn instance() -> Option<&'static Mpris> {
    static MPRIS: OnceLock<Mpris> = OnceLock::new();
    Some(MPRIS.get_or_init(|| Mpris))
}

pub struct Mpris;

impl Mpris {
    /// Drops every stream whose owning MPRIS player says it is not playing. Streams without a
    /// matching player (mpv, games, ...) are left untouched.
    pub fn retain_playing(&self, streams: &mut Vec<Stream>) {
        let players = self.players().unwrap_or_default();
        streams.retain(|stream| stream_is_playing(&players, stream));
    }

    fn players(&self) -> zbus::Result<Vec<Player>> {
        let Some(connection) = crate::dbus::session() else {
            return Ok(Vec::new());
        };
        let reply = match connection.call_method(
            Some("org.freedesktop.DBus"),
            "/org/freedesktop/DBus",
            Some("org.freedesktop.DBus"),
            "ListNames",
            &(),
        ) {
            Ok(reply) => reply,
            Err(err @ zbus::Error::InputOutput(_)) => {
                crate::dbus::clear_session();
                return Err(err);
            }
            Err(err) => return Err(err),
        };
        let names: Vec<String> = reply.body().deserialize()?;
        let mut players = Vec::new();
        for name in names {
            let name = name.as_str();
            if !name.starts_with(PLAYER_PREFIX) {
                continue;
            }

            let identity = get_string_property(&connection, name, ROOT_IFACE, "Identity")
                .unwrap_or_default();
            let desktop_entry =
                get_string_property(&connection, name, ROOT_IFACE, "DesktopEntry")
                    .unwrap_or_default();
            let Ok(status) =
                get_string_property(&connection, name, PLAYER_IFACE, "PlaybackStatus")
            else {
                continue;
            };

            players.push(Player {
                identity,
                desktop_entry,
                bus: short_bus_name(name).to_string(),
                status,
            });
        }
        Ok(players)
    }
}

fn get_string_property(
    connection: &Connection,
    dest: &str,
    iface: &str,
    property: &str,
) -> zbus::Result<String> {
    let reply = connection.call_method(
        Some(dest),
        PLAYER_PATH,
        Some("org.freedesktop.DBus.Properties"),
        "Get",
        &(iface, property),
    )?;
    let value: zbus::zvariant::OwnedValue = reply.body().deserialize()?;
    String::try_from(value).map_err(Into::into)
}

fn short_bus_name(name: &str) -> &str {
    name.strip_prefix(PLAYER_PREFIX)
        .unwrap_or(name)
        .split('.')
        .next()
        .unwrap_or("")
}

/// A stream is kept when no player owns it, or when at least one owning player is playing. If
/// several players match (Chrome plus the Plasma browser integration), any of them playing is
/// enough; only when all of them report a pause/stop is the stream silent.
fn stream_is_playing(players: &[Player], stream: &Stream) -> bool {
    let mut owned = false;
    for player in players.iter().filter(|player| player.owns(stream)) {
        owned = true;
        if player.is_playing() {
            return true;
        }
    }
    !owned
}

/// Wakes the audio main loop whenever an MPRIS player changes a property. The write end of a
/// socket pair is registered by the daemon as an event source, so this costs nothing while the
/// user is not touching a player.
pub fn spawn_signal_watcher(mut wake: UnixStream) {
    let _ = wake.set_nonblocking(true);
    let result = std::thread::Builder::new()
        .name("mpris-signals".to_string())
        .spawn(move || loop {
            match watch_signals(&mut wake) {
                Ok(()) => eprintln!("watchers: MPRIS signal stream ended; reconnecting"),
                Err(err) => {
                    eprintln!("watchers: MPRIS signal watcher stopped: {err}; retrying in 2s")
                }
            }
            std::thread::sleep(Duration::from_secs(2));
        });
    if let Err(err) = result {
        eprintln!("watchers: could not start the MPRIS signal watcher: {err}");
    }
}

fn watch_signals(wake: &mut UnixStream) -> zbus::Result<()> {
    let connection = zbus::blocking::connection::Builder::session()?
        .method_timeout(Duration::from_millis(500))
        .build()?;
    let rule = MatchRule::builder()
        .msg_type(Type::Signal)
        .interface("org.freedesktop.DBus.Properties")?
        .member("PropertiesChanged")?
        .path(PLAYER_PATH)?
        .add_arg(PLAYER_IFACE)?
        .build();
    let messages = MessageIterator::for_match_rule(rule, &connection, Some(8))?;

    for message in messages {
        if message.is_err() {
            break;
        }
        match wake.write(&[1]) {
            Ok(_) => {}
            Err(err) if err.kind() == std::io::ErrorKind::WouldBlock => {}
            Err(_) => break,
        }
    }
    Ok(())
}

fn names_match(left: &str, right: &str) -> bool {
    let left = left.trim().to_lowercase();
    let right = right.trim().to_lowercase();
    if left.is_empty() || right.is_empty() {
        return false;
    }
    if left == right {
        return true;
    }
    // "Google Chrome" owns the "Chrome" player, and "google-chrome" owns a "chrome" stream.
    // Requiring a word boundary keeps a generic "player" identity from matching "musicplayer".
    left.len() >= 4
        && right.len() >= 4
        && (contains_word(&left, &right) || contains_word(&right, &left))
}

fn contains_word(haystack: &str, needle: &str) -> bool {
    let mut start = 0;
    while let Some(offset) = haystack[start..].find(needle) {
        let position = start + offset;
        let before = haystack[..position].chars().next_back();
        let after = haystack[position + needle.len()..].chars().next();
        let boundary_before = before.is_none_or(|character| !character.is_alphanumeric());
        let boundary_after = after.is_none_or(|character| !character.is_alphanumeric());
        if boundary_before && boundary_after {
            return true;
        }
        start = position + needle.len();
    }
    false
}

#[cfg(test)]
mod tests {
    use super::*;

    fn stream(pname: &str, binary: &str, app_name: &str) -> Stream {
        Stream {
            pname: pname.to_string(),
            binary: binary.to_string(),
            app_name: app_name.to_string(),
            ..Stream::default()
        }
    }

    fn player(identity: &str, desktop_entry: &str, bus: &str, status: &str) -> Player {
        Player {
            identity: identity.to_string(),
            desktop_entry: desktop_entry.to_string(),
            bus: bus.to_string(),
            status: status.to_string(),
        }
    }

    #[test]
    fn a_player_owns_a_stream_through_identity_or_desktop_entry() {
        let chrome = player("Chrome", "", "chromium", "Playing");
        assert!(chrome.owns(&stream("chrome", "chrome", "Google Chrome")));

        let music = player("Music Player", "musicplayer", "musicplayer", "Paused");
        assert!(music.owns(&stream("", "", "musicplayer")));
    }

    #[test]
    fn generic_player_names_do_not_match_substrings() {
        let generic = player("player", "", "player", "Playing");
        assert!(!generic.owns(&stream("musicplayer", "musicplayer", "musicplayer")));
    }

    #[test]
    fn streams_without_an_owner_are_not_claimed() {
        let chrome = player("Chrome", "google-chrome", "chromium", "Playing");
        assert!(!chrome.owns(&stream("mpv", "mpv", "mpv")));
    }

    #[test]
    fn a_paused_owner_makes_the_stream_silent() {
        let players = [player("Chrome", "", "chromium", "Paused")];
        assert!(!stream_is_playing(
            &players,
            &stream("chrome", "chrome", "Google Chrome")
        ));
    }

    #[test]
    fn any_playing_owner_keeps_the_stream() {
        let players = [
            player("Chrome", "", "chromium", "Paused"),
            player(
                "Google Chrome",
                "google-chrome",
                "plasma-browser-integration",
                "Playing",
            ),
        ];
        assert!(stream_is_playing(
            &players,
            &stream("chrome", "chrome", "Google Chrome")
        ));
    }

    #[test]
    fn unowned_streams_are_always_kept() {
        let players = [player("Chrome", "", "chromium", "Paused")];
        assert!(stream_is_playing(&players, &stream("mpv", "mpv", "mpv")));
    }

    #[test]
    fn playback_status_is_case_insensitive() {
        assert!(player("", "", "", "playing").is_playing());
        assert!(player("", "", "", "Playing").is_playing());
        assert!(!player("", "", "", "Paused").is_playing());
        assert!(!player("", "", "", "Stopped").is_playing());
    }

    #[test]
    fn bus_names_are_reduced_to_the_player_name() {
        assert_eq!(
            short_bus_name("org.mpris.MediaPlayer2.chromium.instance15571"),
            "chromium"
        );
        assert_eq!(
            short_bus_name("org.mpris.MediaPlayer2.musicplayer"),
            "musicplayer"
        );
    }
}
