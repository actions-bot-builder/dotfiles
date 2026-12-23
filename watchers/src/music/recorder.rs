//! Records plays from the MPRIS player that is making sound.
//!
//! The Spicetify extension sees plays inside Spotify's renderer. A client-less
//! setup has no such hook, but every Spotify player still publishes what it
//! plays on MPRIS: title, artists and the track URL. This module turns that
//! stream into the same history records the extension enqueues, so both
//! producers share the `spotify:<title>::<artist>` key and one store.
//!
//! The player is watched through MPRIS `PropertiesChanged` and
//! `NameOwnerChanged` signals instead of polling. The only timer runs for the
//! remaining listen threshold of the current track. A play is recorded after
//! the track has been listened to for `LISTEN_THRESHOLD_MS` while playing,
//! which matches the extension's threshold, so skipping through a track does
//! not record it.

use super::{PlayRecord, Store};
use std::collections::HashMap;
use std::sync::Arc;
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use async_io::Timer;
use futures_lite::future;
use futures_lite::stream::StreamExt;
use zbus::message::Type;
use zbus::zvariant::OwnedValue;
use zbus::{block_on, Connection, MatchRule, Message, MessageStream};

const PLAYER_PREFIX: &str = "org.mpris.MediaPlayer2.";
const PLAYER_PATH: &str = "/org/mpris/MediaPlayer2";
const PLAYER_IFACE: &str = "org.mpris.MediaPlayer2.Player";
const METADATA_IFACE: &str = "org.freedesktop.DBus.Properties";

/// Only Spotify tracks are recorded: other MPRIS players (mpv, browsers playing
/// local media) publish metadata that the Spotify history cannot match.
const SPOTIFY_TRACK_URL: &str = "open.spotify.com/track/";
const SPOTIFY_TRACK_ID_PREFIX: &str = "/com/spotify/track/";

const RETRY_DELAY: Duration = Duration::from_millis(1_000);
const RECONNECT_DELAY: Duration = Duration::from_secs(5);
const LISTEN_THRESHOLD_MS: i64 = 3_000;

/// The track a player reports, and whether it is producing sound.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct NowPlaying {
    pub title: String,
    pub artist: String,
    pub playing: bool,
}

impl NowPlaying {
    /// Canonical play key shared with the Spicetify extension.
    fn track_id(&self) -> String {
        format!(
            "spotify:{}::{}",
            self.title.trim().to_lowercase(),
            self.artist.trim().to_lowercase()
        )
    }
}

/// Listened time for one track, and whether it has been recorded already.
#[derive(Default)]
pub(crate) struct ListenClock {
    key: String,
    listened_ms: i64,
    playing_since_ms: Option<i64>,
    recorded: bool,
}

impl ListenClock {
    /// Advances the clock; returns the track id once that track has been heard.
    ///
    /// Paused time does not count. A new track (or a vanished player) starts a
    /// fresh clock, so each track is recorded at most once per listen.
    pub(crate) fn observe(&mut self, now_ms: i64, track: Option<&NowPlaying>) -> Option<String> {
        let Some(track) = track.filter(|track| !track.title.is_empty() && !track.artist.is_empty())
        else {
            self.reset();
            return None;
        };

        let key = track.track_id();
        if self.key != key {
            self.reset();
            self.key = key.clone();
        }

        if !track.playing {
            if let Some(since) = self.playing_since_ms.take() {
                self.listened_ms += now_ms.saturating_sub(since);
            }
            return None;
        }

        let since = *self.playing_since_ms.get_or_insert(now_ms);
        if self.recorded {
            return None;
        }
        if self
            .listened_ms
            .saturating_add(now_ms.saturating_sub(since))
            >= LISTEN_THRESHOLD_MS
        {
            self.recorded = true;
            return Some(key);
        }
        None
    }

    /// Milliseconds until this track's listen threshold can be reached.
    ///
    /// `None` while idle, paused, or already recorded: the recorder then waits
    /// for an MPRIS signal without a timer.
    pub(crate) fn time_until_due_ms(&self, now_ms: i64) -> Option<i64> {
        if self.recorded {
            return None;
        }
        let since = self.playing_since_ms?;
        let elapsed = self
            .listened_ms
            .saturating_add(now_ms.saturating_sub(since));
        Some((LISTEN_THRESHOLD_MS - elapsed).max(0))
    }

    /// Lets the next evaluation retry a play whose write failed.
    pub(crate) fn retry(&mut self) {
        self.recorded = false;
    }

    fn reset(&mut self) {
        self.key.clear();
        self.listened_ms = 0;
        self.playing_since_ms = None;
        self.recorded = false;
    }
}

/// Starts the recorder on its own thread; failures never stop the API server.
pub(crate) fn spawn(store: Arc<Store>) {
    let builder = thread::Builder::new().name("music-recorder".to_string());
    if let Err(err) = builder.spawn(move || run(store)) {
        eprintln!("watchers music: could not start the MPRIS recorder: {err}");
    }
}

fn run(store: Arc<Store>) {
    loop {
        if let Err(err) = watch(&store) {
            eprintln!("watchers music: MPRIS recorder: {err}; retrying");
        }
        thread::sleep(RECONNECT_DELAY);
    }
}

fn watch(store: &Store) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
    block_on(watch_async(store))
}

enum Wake {
    Properties(Option<zbus::Result<Message>>),
    Names(Option<zbus::Result<Message>>),
    Timeout,
}

async fn watch_async(store: &Store) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
    let connection = zbus::connection::Builder::session()?
        .method_timeout(Duration::from_millis(500))
        .build()
        .await?;

    let properties_rule = MatchRule::builder()
        .msg_type(Type::Signal)
        .interface("org.freedesktop.DBus.Properties")?
        .member("PropertiesChanged")?
        .path(PLAYER_PATH)?
        .add_arg(PLAYER_IFACE)?
        .build();
    // Leave room for bursts while a property query is in flight; the stream is
    // only polled between evaluations.
    let mut properties =
        MessageStream::for_match_rule(properties_rule, &connection, Some(64)).await?;

    let names_rule = MatchRule::builder()
        .msg_type(Type::Signal)
        .sender("org.freedesktop.DBus")?
        .interface("org.freedesktop.DBus")?
        .member("NameOwnerChanged")?
        .arg0ns("org.mpris.MediaPlayer2")?
        .build();
    let mut names = MessageStream::for_match_rule(names_rule, &connection, Some(8)).await?;

    let mut clock = ListenClock::default();
    let mut sequence: u64 = 0;

    loop {
        let now = now_ms();
        let track = match spotify_player(&connection).await? {
            Some(player) => now_playing(&connection, &player).await?,
            None => None,
        };
        let due = clock.observe(now, track.as_ref());
        let mut wait_ms = clock.time_until_due_ms(now);

        if let Some(track_id) = due {
            sequence += 1;
            let record = PlayRecord {
                request_id: format!("mpris-{now}-{sequence}"),
                track_id,
                day: local_day(SystemTime::now()),
            };
            match store.record_plays(&[record]) {
                Ok(_) => {
                    if let Err(err) = store.flush_if_due(false) {
                        eprintln!("watchers music: could not schedule a history flush: {err}");
                    }
                    wait_ms = clock.time_until_due_ms(now_ms());
                }
                Err(err) => {
                    eprintln!("watchers music: could not record a play from MPRIS: {err}");
                    clock.retry();
                    wait_ms = Some(RETRY_DELAY.as_millis() as i64);
                }
            }
        }

        let timer = async {
            match wait_ms {
                Some(ms) => {
                    Timer::after(Duration::from_millis(ms.max(1) as u64)).await;
                    Wake::Timeout
                }
                None => future::pending::<Wake>().await,
            }
        };
        let properties_wake = async { Wake::Properties(properties.next().await) };
        let names_wake = async { Wake::Names(names.next().await) };
        let wake = future::or(properties_wake, future::or(names_wake, timer)).await;

        match wake {
            Wake::Properties(message) | Wake::Names(message) => match message {
                Some(Ok(_)) => {}
                Some(Err(err)) => return Err(format!("MPRIS signal stream failed: {err}").into()),
                None => return Err("MPRIS signal stream ended".into()),
            },
            Wake::Timeout => {}
        }
    }
}

/// The bus name of the player currently holding a Spotify track.
async fn spotify_player(
    connection: &Connection,
) -> Result<Option<String>, Box<dyn std::error::Error + Send + Sync>> {
    let reply = connection
        .call_method(
            Some("org.freedesktop.DBus"),
            "/org/freedesktop/DBus",
            Some("org.freedesktop.DBus"),
            "ListNames",
            &(),
        )
        .await?;
    let names: Vec<String> = reply.body().deserialize()?;

    for name in names {
        if !name.starts_with(PLAYER_PREFIX) {
            continue;
        }
        let metadata = match metadata(connection, &name).await {
            Ok(metadata) => metadata,
            // A player can disappear between listing and reading it.
            Err(_) => continue,
        };
        if is_spotify_metadata(&metadata) {
            return Ok(Some(name));
        }
    }
    Ok(None)
}

async fn now_playing(
    connection: &Connection,
    player: &str,
) -> Result<Option<NowPlaying>, Box<dyn std::error::Error + Send + Sync>> {
    let status: String = property(connection, player, "PlaybackStatus").await?;
    let metadata = metadata(connection, player).await?;
    let title = string_value(&metadata, "xesam:title").unwrap_or_default();
    let artist = string_values(&metadata, "xesam:artist").join(", ");

    Ok(Some(NowPlaying {
        title,
        artist,
        playing: status.eq_ignore_ascii_case("playing"),
    }))
}

async fn metadata(
    connection: &Connection,
    player: &str,
) -> Result<HashMap<String, OwnedValue>, Box<dyn std::error::Error + Send + Sync>> {
    property(connection, player, "Metadata").await
}

async fn property<T: TryFrom<OwnedValue>>(
    connection: &Connection,
    player: &str,
    name: &str,
) -> Result<T, Box<dyn std::error::Error + Send + Sync>>
where
    T::Error: std::fmt::Display,
{
    let reply = connection
        .call_method(
            Some(player),
            PLAYER_PATH,
            Some(METADATA_IFACE),
            "Get",
            &(PLAYER_IFACE, name),
        )
        .await?;
    let value: OwnedValue = reply.body().deserialize()?;
    T::try_from(value).map_err(|err| format!("could not read {name}: {err}").into())
}

fn is_spotify_metadata(metadata: &HashMap<String, OwnedValue>) -> bool {
    spotify_track(
        string_value(metadata, "xesam:url").as_deref(),
        string_value(metadata, "mpris:trackid").as_deref(),
    )
}

/// Whether MPRIS metadata describes a Spotify catalogue track.
fn spotify_track(url: Option<&str>, track_id: Option<&str>) -> bool {
    url.is_some_and(|url| url.contains(SPOTIFY_TRACK_URL))
        || track_id.is_some_and(|id| id.starts_with(SPOTIFY_TRACK_ID_PREFIX))
}

fn string_value(metadata: &HashMap<String, OwnedValue>, key: &str) -> Option<String> {
    let value = metadata.get(key)?.clone();
    let value = String::try_from(value).ok()?;
    let value = value.trim().to_string();
    (!value.is_empty()).then_some(value)
}

fn string_values(metadata: &HashMap<String, OwnedValue>, key: &str) -> Vec<String> {
    let Some(value) = metadata.get(key).cloned() else {
        return Vec::new();
    };
    if let Ok(values) = Vec::<String>::try_from(value.clone()) {
        return values
            .into_iter()
            .map(|value| value.trim().to_string())
            .filter(|value| !value.is_empty())
            .collect();
    }
    // Some players publish a single string where the spec asks for an array.
    string_value(metadata, key).into_iter().collect()
}

fn now_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as i64
}

/// Local calendar day as days since the epoch, matching `localDay` in
/// `userscripts/libs/watchers-music.js`.
fn local_day(now: SystemTime) -> i64 {
    let seconds = now.duration_since(UNIX_EPOCH).unwrap_or_default().as_secs() as libc::time_t;
    let mut local = std::mem::MaybeUninit::<libc::tm>::uninit();
    // SAFETY: localtime_r writes one `tm` through the pointer and returns null on
    // failure; the pointer is valid for writes and the result is checked.
    let filled = unsafe { libc::localtime_r(&seconds, local.as_mut_ptr()) };
    if filled.is_null() {
        return 0;
    }
    // SAFETY: localtime_r succeeded, so it initialised the whole `tm`.
    let local = unsafe { local.assume_init() };
    days_from_civil(
        i64::from(local.tm_year + 1_900),
        i64::from(local.tm_mon + 1),
        i64::from(local.tm_mday),
    )
}

/// Days since 1970-01-01 for a proleptic Gregorian date.
fn days_from_civil(year: i64, month: i64, day: i64) -> i64 {
    let year = year - i64::from(month <= 2);
    let era = if year >= 0 { year } else { year - 399 } / 400;
    let year_of_era = year - era * 400;
    let month_index = (month + 9) % 12;
    let day_of_year = (153 * month_index + 2) / 5 + day - 1;
    let day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    era * 146_097 + day_of_era - 719_468
}

#[cfg(test)]
mod tests {
    use super::*;

    fn playing(title: &str, artist: &str) -> NowPlaying {
        NowPlaying {
            title: title.to_string(),
            artist: artist.to_string(),
            playing: true,
        }
    }

    fn paused(title: &str, artist: &str) -> NowPlaying {
        NowPlaying {
            playing: false,
            ..playing(title, artist)
        }
    }

    #[test]
    fn a_play_is_recorded_after_the_listen_threshold() {
        let mut clock = ListenClock::default();
        let track = playing("Blue Monday", "New Order");

        assert_eq!(clock.observe(0, Some(&track)), None);
        assert_eq!(clock.observe(2_999, Some(&track)), None);
        assert_eq!(
            clock.observe(3_000, Some(&track)),
            Some("spotify:blue monday::new order".to_string())
        );
        // A track is recorded once per listen, however long it keeps playing.
        assert_eq!(clock.observe(90_000, Some(&track)), None);
    }

    #[test]
    fn paused_time_does_not_count_towards_a_play() {
        let mut clock = ListenClock::default();
        let track = playing("Blue Monday", "New Order");

        assert_eq!(clock.observe(0, Some(&track)), None);
        assert_eq!(
            clock.observe(1_000, Some(&paused("Blue Monday", "New Order"))),
            None
        );
        assert_eq!(clock.observe(1_000, Some(&track)), None);
        assert_eq!(clock.observe(2_000, Some(&track)), None);
        // 1 s listened before the pause plus 2 s after it is still under 3 s.
        assert_eq!(clock.observe(2_999, Some(&track)), None);
        assert_eq!(
            clock.observe(3_001, Some(&track)),
            Some("spotify:blue monday::new order".to_string())
        );
    }

    #[test]
    fn due_time_is_only_armed_while_playing_before_recording() {
        let mut clock = ListenClock::default();
        let track = playing("Blue Monday", "New Order");

        assert_eq!(clock.time_until_due_ms(0), None);
        assert_eq!(clock.observe(0, Some(&track)), None);
        assert_eq!(clock.time_until_due_ms(0), Some(3_000));
        assert_eq!(clock.time_until_due_ms(1_250), Some(1_750));

        assert_eq!(
            clock.observe(1_000, Some(&paused("Blue Monday", "New Order"))),
            None
        );
        assert_eq!(clock.time_until_due_ms(1_000), None);

        assert_eq!(clock.observe(2_000, Some(&track)), None);
        assert_eq!(clock.time_until_due_ms(2_000), Some(2_000));
        assert!(clock.observe(4_000, Some(&track)).is_some());
        assert_eq!(clock.time_until_due_ms(4_000), None);
    }

    #[test]
    fn a_new_track_starts_its_own_clock() {
        let mut clock = ListenClock::default();
        let first = playing("Blue Monday", "New Order");
        let second = playing("Ceremony", "New Order");

        assert_eq!(clock.observe(0, Some(&first)), None);
        assert_eq!(clock.observe(2_500, Some(&second)), None);
        assert_eq!(clock.observe(3_000, Some(&second)), None);
        assert_eq!(
            clock.observe(5_600, Some(&second)),
            Some("spotify:ceremony::new order".to_string())
        );
    }

    #[test]
    fn a_vanished_player_resets_the_clock() {
        let mut clock = ListenClock::default();
        let track = playing("Blue Monday", "New Order");

        assert_eq!(clock.observe(0, Some(&track)), None);
        assert_eq!(clock.observe(1_000, None), None);
        assert_eq!(clock.observe(1_500, Some(&track)), None);
        assert_eq!(clock.observe(3_000, Some(&track)), None);
        assert_eq!(
            clock.observe(4_500, Some(&track)),
            Some("spotify:blue monday::new order".to_string())
        );
    }

    #[test]
    fn a_retry_records_the_play_again() {
        let mut clock = ListenClock::default();
        let track = playing("Blue Monday", "New Order");

        assert_eq!(clock.observe(0, Some(&track)), None);
        assert!(clock.observe(3_000, Some(&track)).is_some());
        clock.retry();
        assert!(clock.observe(4_000, Some(&track)).is_some());
    }

    #[test]
    fn the_track_key_matches_the_shared_extensions_key() {
        let track = NowPlaying {
            title: "  Blue Monday ".to_string(),
            artist: "New Order, Someone ".to_string(),
            playing: true,
        };
        assert_eq!(track.track_id(), "spotify:blue monday::new order, someone");
    }

    #[test]
    fn only_spotify_tracks_are_recorded() {
        assert!(spotify_track(
            Some("https://open.spotify.com/track/7wxLY963X8LwEJ7QxqVTcn"),
            None
        ));
        assert!(spotify_track(
            None,
            Some("/com/spotify/track/7wxLY963X8LwEJ7QxqVTcn")
        ));
        assert!(!spotify_track(
            Some("https://www.youtube.com/watch?v=abc"),
            None
        ));
        assert!(!spotify_track(None, Some("/org/mpv")))
    }

    #[test]
    fn calendar_days_match_the_shared_extensions_local_day() {
        assert_eq!(days_from_civil(1970, 1, 1), 0);
        assert_eq!(days_from_civil(2026, 12, 10), 20_797);
        assert_eq!(days_from_civil(2024, 2, 29), 19_782);
    }
}
