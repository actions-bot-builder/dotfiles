//! Deduplicate desktop mail notifications against recent KDE Connect phone notifications.
//!
//! On KDE Plasma (CachyOS), `kdeconnectd` exposes incoming Android notifications on the
//! session bus (`org.kde.kdeconnect`). This module listens for `notificationPosted`,
//! `notificationUpdated`, `notificationRemoved`, and `ready` signals from KDE Connect,
//! stores lightweight fingerprints (`subject` + first 20 normalized characters of body) for
//! 5 minutes, and suppresses duplicate `notify-send` alerts when the same mail was already
//! notified by KDE Connect.

use super::debug_log;
use super::store::Mail;
use futures_lite::future;
use futures_lite::stream::StreamExt;
use std::collections::{HashMap, HashSet};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant};
use zbus::message::Type;
use zbus::zvariant::{OwnedObjectPath, OwnedValue};
use zbus::{block_on, Connection, MatchRule, Message, MessageStream};

const DEDUP_WINDOW: Duration = Duration::from_secs(5 * 60);
const MAX_ENTRIES: usize = 256;
const MAX_KNOWN_PATHS: usize = 512;
const MAX_BODY_CHARS: usize = 20;
const DBUS_TIMEOUT: Duration = Duration::from_millis(500);
const RECONNECT_DELAY: Duration = Duration::from_secs(5);

const KDECONNECT_NAMES: [&str; 2] = ["org.kde.kdeconnect", "org.kde.kdeconnect.daemon"];
const DAEMON_PATH: &str = "/modules/kdeconnect";
const DAEMON_IFACE: &str = "org.kde.kdeconnect.daemon";
const NOTIFS_IFACE: &str = "org.kde.kdeconnect.device.notifications";
const NOTIF_IFACE: &str = "org.kde.kdeconnect.device.notifications.notification";

static LISTENER_STARTED: OnceLock<()> = OnceLock::new();
static KDECONNECT_PRESENT: AtomicBool = AtomicBool::new(false);
static KDECONNECT_INITIALIZED: AtomicBool = AtomicBool::new(false);
static RECENT: OnceLock<Mutex<Deduplicator>> = OnceLock::new();
static BLOCKING_BUS: OnceLock<Mutex<Option<zbus::blocking::Connection>>> = OnceLock::new();

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct MailFingerprint {
    pub subject_hash: u64,
    pub body_prefix_hash: u64,
}

#[derive(Clone, Debug)]
struct RecordedEntry {
    key: Option<String>,
    fingerprints: Vec<MailFingerprint>,
    seen_at: Instant,
}

pub struct Deduplicator {
    window: Duration,
    entries: Vec<RecordedEntry>,
    known_paths: HashMap<String, Instant>,
}

impl Default for Deduplicator {
    fn default() -> Self {
        Self::new(DEDUP_WINDOW)
    }
}

impl Deduplicator {
    pub fn new(window: Duration) -> Self {
        Self {
            window,
            entries: Vec::new(),
            known_paths: HashMap::new(),
        }
    }

    fn prune(&mut self, now: Instant) {
        self.entries
            .retain(|entry| now.saturating_duration_since(entry.seen_at) <= self.window);
        if self.entries.len() > MAX_ENTRIES {
            let excess = self.entries.len() - MAX_ENTRIES;
            self.entries.drain(..excess);
        }
        if self.known_paths.len() > MAX_KNOWN_PATHS {
            let cutoff = Duration::from_secs(24 * 60 * 60);
            self.known_paths
                .retain(|_, seen_at| now.saturating_duration_since(*seen_at) <= cutoff);
            while self.known_paths.len() > MAX_KNOWN_PATHS {
                if let Some(oldest_key) = self
                    .known_paths
                    .iter()
                    .min_by_key(|(_, seen_at)| *seen_at)
                    .map(|(key, _)| key.clone())
                {
                    self.known_paths.remove(&oldest_key);
                } else {
                    break;
                }
            }
        }
    }

    pub fn record_kdeconnect_notification(
        &mut self,
        key: Option<&str>,
        app_name: &str,
        title: &str,
        text: &str,
        ticker: &str,
        silent: bool,
        now: Instant,
    ) -> bool {
        self.prune(now);
        if silent || !is_gmail_app(app_name) {
            return false;
        }
        let fingerprints = extract_kdeconnect_fingerprints(title, text, ticker);
        if fingerprints.is_empty() {
            return false;
        }
        if let Some(key) = key {
            self.known_paths.insert(key.to_string(), now);
            self.entries
                .retain(|entry| entry.key.as_deref() != Some(key));
        }
        self.entries.push(RecordedEntry {
            key: key.map(str::to_string),
            fingerprints,
            seen_at: now,
        });
        if self.entries.len() > MAX_ENTRIES {
            let excess = self.entries.len() - MAX_ENTRIES;
            self.entries.drain(..excess);
        }
        true
    }

    pub fn record_active_if_unseen(
        &mut self,
        key: &str,
        app_name: &str,
        title: &str,
        text: &str,
        ticker: &str,
        silent: bool,
        now: Instant,
    ) -> bool {
        self.prune(now);
        if self.known_paths.contains_key(key) {
            return false;
        }
        self.known_paths.insert(key.to_string(), now);
        self.record_kdeconnect_notification(
            Some(key),
            app_name,
            title,
            text,
            ticker,
            silent,
            now,
        )
    }

    pub fn remove_key(&mut self, key: &str) {
        self.known_paths.remove(key);
    }

    pub fn is_duplicate(&mut self, mail: &Mail, now: Instant) -> bool {
        self.prune(now);
        let target = mail_fingerprint(mail);
        self.entries
            .iter()
            .any(|entry| entry.fingerprints.contains(&target))
    }
}

fn recent_store() -> &'static Mutex<Deduplicator> {
    RECENT.get_or_init(|| Mutex::new(Deduplicator::default()))
}

pub fn is_gmail_app(app_name: &str) -> bool {
    let lower = app_name.trim().to_ascii_lowercase();
    lower == "gmail" || lower == "com.google.android.gm"
}

fn is_invisible_format_char(ch: char) -> bool {
    matches!(
        ch,
        '\u{00AD}' | '\u{034F}' | '\u{200B}'..='\u{200F}' | '\u{FEFF}'
    )
}

fn normalize_collapsed(value: &str) -> String {
    let mut out = String::with_capacity(value.len());
    let mut need_space = false;
    for ch in value.chars() {
        if is_invisible_format_char(ch) {
            continue;
        }
        if ch.is_whitespace() {
            if !out.is_empty() {
                need_space = true;
            }
            continue;
        }
        if need_space {
            out.push(' ');
            need_space = false;
        }
        for lower in ch.to_lowercase() {
            out.push(lower);
        }
    }
    out
}

pub fn normalize_subject(value: &str) -> String {
    normalize_collapsed(value)
}

pub fn normalize_body_prefix_20(value: &str) -> String {
    let mut out = String::with_capacity(MAX_BODY_CHARS * 2);
    let mut count = 0usize;
    let mut need_space = false;
    for ch in value.chars() {
        if is_invisible_format_char(ch) {
            continue;
        }
        if ch.is_whitespace() {
            if !out.is_empty() {
                need_space = true;
            }
            continue;
        }
        if need_space {
            out.push(' ');
            count += 1;
            if count >= MAX_BODY_CHARS {
                break;
            }
            need_space = false;
        }
        for lower in ch.to_lowercase() {
            out.push(lower);
            count += 1;
            if count >= MAX_BODY_CHARS {
                return out;
            }
        }
    }
    out
}

fn fnv1a_64(bytes: &[u8]) -> u64 {
    let mut hash = 0xcbf29ce484222325_u64;
    for &byte in bytes {
        hash ^= u64::from(byte);
        hash = hash.wrapping_mul(0x100000001b3);
    }
    hash
}

pub fn fingerprint_parts(subject: &str, body: &str) -> MailFingerprint {
    let norm_subject = normalize_subject(subject);
    let norm_body = normalize_body_prefix_20(body);
    MailFingerprint {
        subject_hash: fnv1a_64(norm_subject.as_bytes()),
        body_prefix_hash: fnv1a_64(norm_body.as_bytes()),
    }
}

pub fn mail_fingerprint(mail: &Mail) -> MailFingerprint {
    let subject = if mail.subject.trim().is_empty() {
        "(no subject)"
    } else {
        mail.subject.as_str()
    };
    fingerprint_parts(subject, &mail.body)
}

fn push_unique_fingerprint(candidates: &mut Vec<MailFingerprint>, subject: &str, body: &str) {
    let norm_subj = normalize_subject(subject);
    if norm_subj.is_empty() {
        return;
    }
    let fp = fingerprint_parts(&norm_subj, body);
    if !candidates.contains(&fp) {
        candidates.push(fp);
    }
}

pub fn extract_kdeconnect_fingerprints(
    title: &str,
    text: &str,
    ticker: &str,
) -> Vec<MailFingerprint> {
    let mut candidates = Vec::new();

    // Gmail on Android typically uses BigTextStyle: title = sender, text = "Subject\nBody...".
    let lines: Vec<&str> = text
        .lines()
        .map(str::trim)
        .filter(|line| !line.is_empty())
        .collect();
    if lines.len() >= 2 {
        let rest = lines[1..].join(" ");
        push_unique_fingerprint(&mut candidates, lines[0], &rest);
    } else if lines.len() == 1 {
        let single = lines[0];
        for sep in [" \u{2014} ", " \u{00b7} ", " - "] {
            if let Some((left, right)) = single.split_once(sep) {
                push_unique_fingerprint(&mut candidates, left, right);
            }
        }
        // Empty-body emails when collapsed to subject-only text.
        push_unique_fingerprint(&mut candidates, single, "");
    }

    // Fallback for notifications where title = subject and text = body.
    if !title.trim().is_empty() {
        push_unique_fingerprint(&mut candidates, title, text);
    }

    // Fallback if ticker carries "Sender: Subject" or multiline text.
    if candidates.is_empty() && !ticker.trim().is_empty() {
        let ticker_lines: Vec<&str> = ticker
            .lines()
            .map(str::trim)
            .filter(|line| !line.is_empty())
            .collect();
        if ticker_lines.len() >= 2 {
            let rest = ticker_lines[1..].join(" ");
            push_unique_fingerprint(&mut candidates, ticker_lines[0], &rest);
        }
    }

    candidates
}

pub fn spawn_kdeconnect_listener(debug: bool) {
    LISTENER_STARTED.get_or_init(|| {
        let result = thread::Builder::new()
            .name("gmail-kdeconnect".to_string())
            .spawn(move || loop {
                if let Err(err) = block_on(watch_kdeconnect_async(debug)) {
                    debug_log(
                        debug,
                        format_args!("kdeconnect dedup watcher error: {err}; retrying"),
                    );
                }
                KDECONNECT_PRESENT.store(false, Ordering::Relaxed);
                thread::sleep(RECONNECT_DELAY);
            });
        if let Err(err) = result {
            eprintln!("watchers mail: could not start KDE Connect listener: {err}");
        }
    });
}

pub fn is_duplicate_of_kdeconnect(mail: &Mail, debug: bool) -> bool {
    let now = Instant::now();
    {
        let mut guard = recent_store()
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        if guard.is_duplicate(mail, now) {
            return true;
        }
    }

    if KDECONNECT_INITIALIZED.load(Ordering::Relaxed)
        && !KDECONNECT_PRESENT.load(Ordering::Relaxed)
    {
        return false;
    }

    sync_active_blocking(debug);
    let mut guard = recent_store()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    guard.is_duplicate(mail, Instant::now())
}

enum BusEvent {
    Posted(Option<zbus::Result<Message>>),
    Updated(Option<zbus::Result<Message>>),
    Removed(Option<zbus::Result<Message>>),
    Ready(Option<zbus::Result<Message>>),
    NameOwner(Option<zbus::Result<Message>>),
    Visibility(Option<zbus::Result<Message>>),
}

async fn watch_kdeconnect_async(debug: bool) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
    let connection = zbus::connection::Builder::session()?
        .method_timeout(DBUS_TIMEOUT)
        .build()
        .await?;

    let mut posted = MessageStream::for_match_rule(
        MatchRule::builder()
            .msg_type(Type::Signal)
            .interface(NOTIFS_IFACE)?
            .member("notificationPosted")?
            .build(),
        &connection,
        Some(32),
    )
    .await?;
    let mut updated = MessageStream::for_match_rule(
        MatchRule::builder()
            .msg_type(Type::Signal)
            .interface(NOTIFS_IFACE)?
            .member("notificationUpdated")?
            .build(),
        &connection,
        Some(32),
    )
    .await?;
    let mut removed = MessageStream::for_match_rule(
        MatchRule::builder()
            .msg_type(Type::Signal)
            .interface(NOTIFS_IFACE)?
            .member("notificationRemoved")?
            .build(),
        &connection,
        Some(32),
    )
    .await?;
    let mut ready = MessageStream::for_match_rule(
        MatchRule::builder()
            .msg_type(Type::Signal)
            .interface(NOTIF_IFACE)?
            .member("ready")?
            .build(),
        &connection,
        Some(32),
    )
    .await?;
    let mut name_owner = MessageStream::for_match_rule(
        MatchRule::builder()
            .msg_type(Type::Signal)
            .sender("org.freedesktop.DBus")?
            .interface("org.freedesktop.DBus")?
            .member("NameOwnerChanged")?
            .arg0ns("org.kde.kdeconnect")?
            .build(),
        &connection,
        Some(16),
    )
    .await?;
    let mut visibility = MessageStream::for_match_rule(
        MatchRule::builder()
            .msg_type(Type::Signal)
            .interface(DAEMON_IFACE)?
            .member("deviceVisibilityChanged")?
            .build(),
        &connection,
        Some(16),
    )
    .await?;

    let active_dest = resolve_kdeconnect_async(&connection).await;
    KDECONNECT_PRESENT.store(active_dest.is_some(), Ordering::Relaxed);
    KDECONNECT_INITIALIZED.store(true, Ordering::Relaxed);
    if let Some(dest) = active_dest.as_deref() {
        let _ = sweep_active_async(&connection, dest, debug).await;
    }

    loop {
        let event = future::or(
            async { BusEvent::Posted(posted.next().await) },
            future::or(
                async { BusEvent::Updated(updated.next().await) },
                future::or(
                    async { BusEvent::Removed(removed.next().await) },
                    future::or(
                        async { BusEvent::Ready(ready.next().await) },
                        future::or(
                            async { BusEvent::NameOwner(name_owner.next().await) },
                            async { BusEvent::Visibility(visibility.next().await) },
                        ),
                    ),
                ),
            ),
        )
        .await;

        match event {
            BusEvent::Posted(Some(Ok(msg))) | BusEvent::Updated(Some(Ok(msg))) => {
                if let Some(notif_path) = notification_path_from_signal(&msg) {
                    if let Some(dest) = resolve_kdeconnect_async(&connection).await {
                        KDECONNECT_PRESENT.store(true, Ordering::Relaxed);
                        let _ = fetch_and_record_async(&connection, dest, &notif_path, false, debug)
                            .await;
                    }
                }
            }
            BusEvent::Removed(Some(Ok(msg))) => {
                if let Some(notif_path) = notification_path_from_signal(&msg) {
                    let mut guard = recent_store()
                        .lock()
                        .unwrap_or_else(|poisoned| poisoned.into_inner());
                    guard.remove_key(&notif_path);
                }
            }
            BusEvent::Ready(Some(Ok(msg))) => {
                let path = {
                    let header = msg.header();
                    header.path().map(|path| path.as_str().to_string())
                };
                if let Some(path) = path {
                    if let Some(dest) = resolve_kdeconnect_async(&connection).await {
                        KDECONNECT_PRESENT.store(true, Ordering::Relaxed);
                        let _ = fetch_and_record_async(&connection, dest, &path, false, debug).await;
                    }
                }
            }
            BusEvent::NameOwner(Some(Ok(msg))) => {
                if let Ok((name, _old_owner, new_owner)) =
                    msg.body().deserialize::<(String, String, String)>()
                {
                    if KDECONNECT_NAMES.contains(&name.as_str()) {
                        let present = !new_owner.is_empty();
                        KDECONNECT_PRESENT.store(present, Ordering::Relaxed);
                        if present {
                            let _ = sweep_active_async(&connection, &name, debug).await;
                        }
                    }
                }
            }
            BusEvent::Visibility(Some(Ok(_))) => {
                if let Some(dest) = resolve_kdeconnect_async(&connection).await {
                    KDECONNECT_PRESENT.store(true, Ordering::Relaxed);
                    let _ = sweep_active_async(&connection, dest, debug).await;
                }
            }
            BusEvent::Posted(Some(Err(err)))
            | BusEvent::Updated(Some(Err(err)))
            | BusEvent::Removed(Some(Err(err)))
            | BusEvent::Ready(Some(Err(err)))
            | BusEvent::NameOwner(Some(Err(err)))
            | BusEvent::Visibility(Some(Err(err))) => {
                return Err(format!("KDE Connect D-Bus stream error: {err}").into());
            }
            BusEvent::Posted(None)
            | BusEvent::Updated(None)
            | BusEvent::Removed(None)
            | BusEvent::Ready(None)
            | BusEvent::NameOwner(None)
            | BusEvent::Visibility(None) => {
                return Err("KDE Connect D-Bus stream ended".into());
            }
        }
    }
}

fn notification_path_from_signal(msg: &Message) -> Option<String> {
    let header = msg.header();
    let base_path = header.path()?.as_str();
    let public_id: String = msg.body().deserialize().ok()?;
    let trimmed = public_id.trim();
    if trimmed.is_empty() {
        return None;
    }
    let full = format!("{}/{}", base_path.trim_end_matches('/'), trimmed);
    OwnedObjectPath::try_from(full.as_str()).ok().map(|_| full)
}

async fn resolve_kdeconnect_async(connection: &Connection) -> Option<&'static str> {
    for name in KDECONNECT_NAMES {
        let Ok(reply) = connection
            .call_method(
                Some("org.freedesktop.DBus"),
                "/org/freedesktop/DBus",
                Some("org.freedesktop.DBus"),
                "NameHasOwner",
                &(name,),
            )
            .await
        else {
            continue;
        };
        if reply.body().deserialize::<bool>().unwrap_or(false) {
            return Some(name);
        }
    }
    None
}

async fn sweep_active_async(
    connection: &Connection,
    dest: &str,
    debug: bool,
) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
    let reply = connection
        .call_method(
            Some(dest),
            DAEMON_PATH,
            Some(DAEMON_IFACE),
            "devices",
            &(true, true),
        )
        .await?;
    let devices: Vec<String> = reply.body().deserialize()?;
    for device_id in devices {
        let notifs_path = format!("/modules/kdeconnect/devices/{device_id}/notifications");
        let Ok(reply) = connection
            .call_method(
                Some(dest),
                notifs_path.as_str(),
                Some(NOTIFS_IFACE),
                "activeNotifications",
                &(),
            )
            .await
        else {
            continue;
        };
        let ids: Vec<String> = reply.body().deserialize().unwrap_or_default();
        for id in ids {
            let full = format!("{notifs_path}/{id}");
            if OwnedObjectPath::try_from(full.as_str()).is_ok() {
                let _ = fetch_and_record_async(connection, dest, &full, true, debug).await;
            }
        }
    }
    Ok(())
}

async fn fetch_and_record_async(
    connection: &Connection,
    dest: &str,
    notif_path: &str,
    only_if_unseen: bool,
    debug: bool,
) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
    if only_if_unseen {
        let mut guard = recent_store()
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        let now = Instant::now();
        guard.prune(now);
        if guard.known_paths.contains_key(notif_path) {
            return Ok(());
        }
    }
    let reply = connection
        .call_method(
            Some(dest),
            notif_path,
            Some("org.freedesktop.DBus.Properties"),
            "GetAll",
            &(NOTIF_IFACE,),
        )
        .await?;
    let props: HashMap<String, OwnedValue> = reply.body().deserialize()?;
    record_properties(notif_path, &props, only_if_unseen, debug);
    Ok(())
}

fn sync_active_blocking(debug: bool) {
    let cell = BLOCKING_BUS.get_or_init(|| Mutex::new(None));
    let mut bus_guard = cell.lock().unwrap_or_else(|p| p.into_inner());
    if bus_guard.is_none() {
        *bus_guard = zbus::blocking::connection::Builder::session()
            .ok()
            .and_then(|builder| builder.method_timeout(DBUS_TIMEOUT).build().ok());
    }
    let Some(connection) = bus_guard.as_ref() else {
        return;
    };
    let mut io_failed = false;
    let dest = KDECONNECT_NAMES.iter().copied().find(|name| {
        match connection.call_method(
            Some("org.freedesktop.DBus"),
            "/org/freedesktop/DBus",
            Some("org.freedesktop.DBus"),
            "NameHasOwner",
            &(name,),
        ) {
            Ok(reply) => reply.body().deserialize::<bool>().unwrap_or(false),
            Err(zbus::Error::InputOutput(_)) => {
                io_failed = true;
                false
            }
            Err(_) => false,
        }
    });
    if io_failed {
        *bus_guard = None;
        return;
    }
    let Some(dest) = dest else {
        KDECONNECT_PRESENT.store(false, Ordering::Relaxed);
        return;
    };
    KDECONNECT_PRESENT.store(true, Ordering::Relaxed);

    let Ok(reply) = connection.call_method(
        Some(dest),
        DAEMON_PATH,
        Some(DAEMON_IFACE),
        "devices",
        &(true, true),
    ) else {
        return;
    };
    let devices: Vec<String> = reply.body().deserialize().unwrap_or_default();
    let seen_paths: HashSet<String> = {
        let mut guard = recent_store()
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        guard.prune(Instant::now());
        guard.known_paths.keys().cloned().collect()
    };
    for device_id in devices {
        let notifs_path = format!("/modules/kdeconnect/devices/{device_id}/notifications");
        let Ok(reply) = connection.call_method(
            Some(dest),
            notifs_path.as_str(),
            Some(NOTIFS_IFACE),
            "activeNotifications",
            &(),
        ) else {
            continue;
        };
        let ids: Vec<String> = reply.body().deserialize().unwrap_or_default();
        for id in ids {
            let full = format!("{notifs_path}/{id}");
            if seen_paths.contains(&full) || OwnedObjectPath::try_from(full.as_str()).is_err() {
                continue;
            }
            if let Ok(reply) = connection.call_method(
                Some(dest),
                full.as_str(),
                Some("org.freedesktop.DBus.Properties"),
                "GetAll",
                &(NOTIF_IFACE,),
            ) {
                if let Ok(props) = reply.body().deserialize::<HashMap<String, OwnedValue>>() {
                    record_properties(&full, &props, true, debug);
                }
            }
        }
    }
}

fn record_properties(
    notif_path: &str,
    props: &HashMap<String, OwnedValue>,
    only_if_unseen: bool,
    debug: bool,
) {
    let app_name = prop_string(props, "appName");
    let title = prop_string(props, "title");
    let text = prop_string(props, "text");
    let ticker = prop_string(props, "ticker");
    let silent = prop_bool(props, "silent");

    let now = Instant::now();
    let recorded = {
        let mut guard = recent_store()
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        if only_if_unseen {
            guard.record_active_if_unseen(
                notif_path,
                &app_name,
                &title,
                &text,
                &ticker,
                silent,
                now,
            )
        } else {
            guard.record_kdeconnect_notification(
                Some(notif_path),
                &app_name,
                &title,
                &text,
                &ticker,
                silent,
                now,
            )
        }
    };
    if recorded {
        debug_log(
            debug,
            format_args!("kdeconnect: recorded Gmail notification at {notif_path}"),
        );
    }
}

fn prop_string(props: &HashMap<String, OwnedValue>, key: &str) -> String {
    props
        .get(key)
        .and_then(|value| String::try_from(value.clone()).ok())
        .unwrap_or_default()
}

fn prop_bool(props: &HashMap<String, OwnedValue>, key: &str) -> bool {
    props
        .get(key)
        .and_then(|value| bool::try_from(value.clone()).ok())
        .unwrap_or(false)
}

#[cfg(test)]
mod tests {
    use super::{normalize_body_prefix_20, Deduplicator, DEDUP_WINDOW};
    use crate::gmail::store::Mail;
    use std::time::{Duration, Instant};

    fn sample_mail(subject: &str, body: &str) -> Mail {
        Mail {
            id: "42-1".to_string(),
            uid: 1,
            uidvalidity: 42,
            subject: subject.to_string(),
            from: "Alice Smith <alice@example.com>".to_string(),
            body: body.to_string(),
            received_at: 100,
            ..Mail::default()
        }
    }

    #[test]
    fn deduplicates_gmail_android_big_text_notification_with_whitespace_differences() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();

        assert!(dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/1"),
            "Gmail",
            "Alice Smith",
            "Invoice ready\nHi, your December invoice is attached below.",
            "Alice Smith: Invoice ready",
            false,
            t0,
        ));

        // Our MIME parser may keep leading spaces, NBSP, zero-width preheader chars, and newlines.
        let mail = sample_mail(
            "  Invoice   ready ",
            "\u{200c}\u{00a0}\n  Hi,   your\nDecember\tinvoice has a different tail after 20 chars",
        );
        assert!(dedup.is_duplicate(&mail, t0 + Duration::from_secs(30)));
    }

    #[test]
    fn deduplicates_when_title_is_subject_and_text_is_body() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();
        assert!(dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/2"),
            "Gmail",
            "Security alert",
            "A new sign-in was detected on your account.",
            "",
            false,
            t0,
        ));

        let mail = sample_mail("Security alert", "A new sign-in was detected right now.");
        assert!(dedup.is_duplicate(&mail, t0 + Duration::from_secs(10)));
    }

    #[test]
    fn distinguishes_different_bodies_with_same_subject_within_first_20_chars() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();
        dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/3"),
            "Gmail",
            "Order update",
            "Order update\nOrder #101 has shipped today.",
            "",
            false,
            t0,
        );

        let same_subject_other_body =
            sample_mail("Order update", "Order #102 has shipped today.");
        assert!(!dedup.is_duplicate(&same_subject_other_body, t0 + Duration::from_secs(5)));
    }

    #[test]
    fn expires_entries_after_five_minutes_and_ignores_silent_or_other_apps() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();

        assert!(!dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/4"),
            "WhatsApp",
            "Alice",
            "Invoice ready\nHi, your December invoice",
            "",
            false,
            t0,
        ));
        assert!(!dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/5"),
            "Gmail",
            "Alice",
            "Invoice ready\nHi, your December invoice",
            "",
            true,
            t0,
        ));

        let mail = sample_mail("Invoice ready", "Hi, your December invoice");
        assert!(!dedup.is_duplicate(&mail, t0));

        assert!(dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/6"),
            "Gmail",
            "Alice",
            "Invoice ready\nHi, your December invoice",
            "",
            false,
            t0,
        ));
        assert!(dedup.is_duplicate(&mail, t0 + Duration::from_secs(299)));
        assert!(!dedup.is_duplicate(&mail, t0 + Duration::from_secs(301)));
    }

    #[test]
    fn active_sweep_does_not_refresh_expired_unseen_marker() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();
        let key = "/modules/kdeconnect/devices/dev1/notifications/7";
        let mail = sample_mail("Daily digest", "First twenty chars!!");

        assert!(dedup.record_active_if_unseen(
            key,
            "Gmail",
            "Digest",
            "Daily digest\nFirst twenty chars!!",
            "",
            false,
            t0,
        ));
        let after_expiry = t0 + Duration::from_secs(301);
        assert!(!dedup.is_duplicate(&mail, after_expiry));
        assert!(!dedup.record_active_if_unseen(
            key,
            "Gmail",
            "Digest",
            "Daily digest\nFirst twenty chars!!",
            "",
            false,
            after_expiry,
        ));
        assert!(!dedup.is_duplicate(&mail, after_expiry));
    }

    #[test]
    fn body_prefix_normalizes_up_to_twenty_characters() {
        assert_eq!(
            normalize_body_prefix_20("  \u{200b}Hello\u{00a0}world!\nMore text here"),
            "hello world! more te"
        );
        assert_eq!(normalize_body_prefix_20("  Short  "), "short");
    }
}
