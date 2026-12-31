//! Deduplicate desktop mail notifications against recent KDE Connect phone notifications.
//!
//! On KDE Plasma, `kdeconnectd` exposes incoming Android notifications on the session
//! bus (`org.kde.kdeconnect`). This module listens for `notificationPosted`,
//! `notificationUpdated`, `notificationRemoved`, `allNotificationsRemoved`, and `ready`
//! signals from KDE Connect, stores lightweight fingerprints (`subject` + first 20
//! normalized characters of body) for 10 minutes, and suppresses duplicate `notify-send`
//! alerts when the same mail was already notified by KDE Connect. Dismissing a KDE Connect
//! notification or erasing it from Plasma's notification history does not drop its stored
//! fingerprint.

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

const DEDUP_WINDOW: Duration = Duration::from_secs(10 * 60);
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

#[derive(Clone, Debug, PartialEq, Eq)]
struct MailFingerprint {
    subject: String,
    body_prefix: String,
}

#[derive(Clone, Debug)]
struct RecordedEntry {
    key: Option<String>,
    fingerprints: Vec<MailFingerprint>,
    seen_at: Instant,
}

#[derive(Clone, Copy)]
pub struct NotificationFields<'a> {
    pub app_name: &'a str,
    pub title: &'a str,
    pub text: &'a str,
    pub ticker: &'a str,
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
        fields: NotificationFields<'_>,
        silent: bool,
        now: Instant,
    ) -> bool {
        let NotificationFields {
            app_name,
            title,
            text,
            ticker,
        } = fields;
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
        fields: NotificationFields<'_>,
        silent: bool,
        now: Instant,
    ) -> bool {
        self.prune(now);
        if self.known_paths.contains_key(key) {
            return false;
        }
        self.known_paths.insert(key.to_string(), now);
        self.record_kdeconnect_notification(Some(key), fields, silent, now)
    }

    /// Forget that a notification path was already swept, without dropping its
    /// fingerprint: mail can arrive after the KDE Connect notification was
    /// dismissed or erased from Plasma's notification history.
    pub fn remove_key(&mut self, key: &str) {
        self.known_paths.remove(key);
    }

    /// KDE Connect clears its active notifications (for example on reconnect or
    /// plugin reset), so active paths may be reused. Recorded fingerprints stay.
    pub fn clear_known_paths(&mut self) {
        self.known_paths.clear();
    }

    pub fn is_duplicate(&mut self, mail: &Mail, now: Instant) -> bool {
        self.prune(now);
        let target = mail_fingerprint(mail);
        self.entries.iter().any(|entry| {
            entry
                .fingerprints
                .iter()
                .any(|candidate| candidate.matches(&target))
        })
    }
}

fn recent_store() -> &'static Mutex<Deduplicator> {
    RECENT.get_or_init(|| Mutex::new(Deduplicator::default()))
}

pub fn is_gmail_app(app_name: &str) -> bool {
    let lower = app_name.trim().to_ascii_lowercase();
    lower.contains("gmail") || lower == "com.google.android.gm"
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

impl MailFingerprint {
    fn matches(&self, target: &MailFingerprint) -> bool {
        if self.subject != target.subject {
            return false;
        }
        // A notification collapsed to its subject has no body to compare, and a
        // short Gmail snippet may be a prefix of the full mail body.
        self.body_prefix.is_empty()
            || target.body_prefix.is_empty()
            || shared_prefix(&self.body_prefix, &target.body_prefix)
    }
}

fn shared_prefix(a: &str, b: &str) -> bool {
    let mut left = a.chars();
    let mut right = b.chars();
    loop {
        match (left.next(), right.next()) {
            (Some(x), Some(y)) if x == y => continue,
            (None, _) | (_, None) => return true,
            _ => return false,
        }
    }
}

fn mail_fingerprint(mail: &Mail) -> MailFingerprint {
    let subject = if mail.subject.trim().is_empty() {
        "(no subject)"
    } else {
        mail.subject.as_str()
    };
    MailFingerprint {
        subject: normalize_subject(subject),
        body_prefix: normalize_body_prefix_20(&mail.body),
    }
}

fn push_unique_fingerprint(candidates: &mut Vec<MailFingerprint>, subject: &str, body: &str) {
    let subject = normalize_subject(subject);
    if subject.is_empty() {
        return;
    }
    let fingerprint = MailFingerprint {
        subject,
        body_prefix: normalize_body_prefix_20(body),
    };
    if !candidates.contains(&fingerprint) {
        candidates.push(fingerprint);
    }
}

fn extract_kdeconnect_fingerprints(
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
        for sep in [" \u{2014} ", " \u{2013} ", " \u{00b7} ", " - "] {
            if let Some((left, right)) = single.split_once(sep) {
                push_unique_fingerprint(&mut candidates, left, right);
            }
        }
        // Collapsed Gmail notifications often carry only the subject line.
        push_unique_fingerprint(&mut candidates, single, "");
    }

    // Fallback for notifications where title = subject and text = body.
    if !title.trim().is_empty() {
        push_unique_fingerprint(&mut candidates, title, text);
        // Some notifications combine sender and subject in the title.
        for sep in [" \u{2014} ", " \u{2013} ", " \u{00b7} ", " - "] {
            if let Some((_sender, subject)) = title.split_once(sep) {
                push_unique_fingerprint(&mut candidates, subject, text);
            }
        }
    }

    // Ticker often carries "Sender: Subject" when text only has the snippet.
    if !ticker.trim().is_empty() {
        let ticker_lines: Vec<&str> = ticker
            .lines()
            .map(str::trim)
            .filter(|line| !line.is_empty())
            .collect();
        if ticker_lines.len() >= 2 {
            let rest = ticker_lines[1..].join(" ");
            push_unique_fingerprint(&mut candidates, ticker_lines[0], &rest);
        } else if let Some((_sender, subject)) = ticker_lines[0].split_once(": ") {
            push_unique_fingerprint(&mut candidates, subject, text);
        } else {
            push_unique_fingerprint(&mut candidates, ticker_lines[0], "");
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
    AllRemoved(Option<zbus::Result<Message>>),
    Ready(Option<zbus::Result<Message>>),
    NameOwner(Option<zbus::Result<Message>>),
    Visibility(Option<zbus::Result<Message>>),
}

async fn watch_kdeconnect_async(debug: bool) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
    let connection = zbus::connection::Builder::session()?
        .method_timeout(DBUS_TIMEOUT)
        .build()
        .await?;
    watch_kdeconnect_with(
        connection,
        &KDECONNECT_NAMES,
        recent_store(),
        &KDECONNECT_PRESENT,
        &KDECONNECT_INITIALIZED,
        debug,
    )
    .await
}

async fn watch_kdeconnect_with(
    connection: Connection,
    names: &[&str],
    store: &Mutex<Deduplicator>,
    present: &AtomicBool,
    initialized: &AtomicBool,
    debug: bool,
) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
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
    let mut all_removed = MessageStream::for_match_rule(
        MatchRule::builder()
            .msg_type(Type::Signal)
            .interface(NOTIFS_IFACE)?
            .member("allNotificationsRemoved")?
            .build(),
        &connection,
        Some(8),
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

    let active_dest = resolve_kdeconnect_async(&connection, names).await;
    present.store(active_dest.is_some(), Ordering::Relaxed);
    initialized.store(true, Ordering::Relaxed);
    if let Some(dest) = active_dest {
        let _ = sweep_active_async(&connection, dest, store, debug).await;
    }

    loop {
        let event = future::or(
            async { BusEvent::Posted(posted.next().await) },
            future::or(
                async { BusEvent::Updated(updated.next().await) },
                future::or(
                    async { BusEvent::Removed(removed.next().await) },
                    future::or(
                        async { BusEvent::AllRemoved(all_removed.next().await) },
                        future::or(
                            async { BusEvent::Ready(ready.next().await) },
                            future::or(
                                async { BusEvent::NameOwner(name_owner.next().await) },
                                async { BusEvent::Visibility(visibility.next().await) },
                            ),
                        ),
                    ),
                ),
            ),
        )
        .await;

        match event {
            BusEvent::Posted(Some(Ok(msg))) | BusEvent::Updated(Some(Ok(msg))) => {
                if let Some(notif_path) = notification_path_from_signal(&msg) {
                    if let Some(dest) = resolve_kdeconnect_async(&connection, names).await {
                        present.store(true, Ordering::Relaxed);
                        let _ = fetch_and_record_async(
                            &connection,
                            dest,
                            &notif_path,
                            false,
                            store,
                            debug,
                        )
                        .await;
                    }
                }
            }
            BusEvent::Removed(Some(Ok(msg))) => {
                if let Some(notif_path) = notification_path_from_signal(&msg) {
                    let mut guard = store.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
                    guard.remove_key(&notif_path);
                }
            }
            BusEvent::AllRemoved(Some(Ok(_))) => {
                let mut guard = store.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
                guard.clear_known_paths();
            }
            BusEvent::Ready(Some(Ok(msg))) => {
                let path = {
                    let header = msg.header();
                    header.path().map(|path| path.as_str().to_string())
                };
                if let Some(path) = path {
                    if let Some(dest) = resolve_kdeconnect_async(&connection, names).await {
                        present.store(true, Ordering::Relaxed);
                        let _ =
                            fetch_and_record_async(&connection, dest, &path, false, store, debug)
                                .await;
                    }
                }
            }
            BusEvent::NameOwner(Some(Ok(msg))) => {
                if let Ok((name, _old_owner, new_owner)) =
                    msg.body().deserialize::<(String, String, String)>()
                {
                    if names.contains(&name.as_str()) {
                        let now_present = !new_owner.is_empty();
                        present.store(now_present, Ordering::Relaxed);
                        if now_present {
                            {
                                let mut guard =
                                    store.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
                                guard.clear_known_paths();
                            }
                            let _ = sweep_active_async(&connection, &name, store, debug).await;
                        }
                    }
                }
            }
            BusEvent::Visibility(Some(Ok(_))) => {
                if let Some(dest) = resolve_kdeconnect_async(&connection, names).await {
                    present.store(true, Ordering::Relaxed);
                    let _ = sweep_active_async(&connection, dest, store, debug).await;
                }
            }
            BusEvent::Posted(Some(Err(err)))
            | BusEvent::Updated(Some(Err(err)))
            | BusEvent::Removed(Some(Err(err)))
            | BusEvent::AllRemoved(Some(Err(err)))
            | BusEvent::Ready(Some(Err(err)))
            | BusEvent::NameOwner(Some(Err(err)))
            | BusEvent::Visibility(Some(Err(err))) => {
                return Err(format!("KDE Connect D-Bus stream error: {err}").into());
            }
            BusEvent::Posted(None)
            | BusEvent::Updated(None)
            | BusEvent::Removed(None)
            | BusEvent::AllRemoved(None)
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

async fn resolve_kdeconnect_async<'a>(
    connection: &Connection,
    names: &'a [&'a str],
) -> Option<&'a str> {
    for &name in names {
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
    store: &Mutex<Deduplicator>,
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
                let _ = fetch_and_record_async(connection, dest, &full, true, store, debug).await;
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
    store: &Mutex<Deduplicator>,
    debug: bool,
) -> Result<(), Box<dyn std::error::Error + Send + Sync>> {
    if only_if_unseen {
        let mut guard = store.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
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
    record_properties(notif_path, &props, only_if_unseen, store, debug);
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
                    record_properties(&full, &props, true, recent_store(), debug);
                }
            }
        }
    }
}

fn record_properties(
    notif_path: &str,
    props: &HashMap<String, OwnedValue>,
    only_if_unseen: bool,
    store: &Mutex<Deduplicator>,
    debug: bool,
) {
    let app_name = prop_string(props, "appName");
    let title = prop_string(props, "title");
    let text = prop_string(props, "text");
    let ticker = prop_string(props, "ticker");
    let silent = prop_bool(props, "silent");

    let now = Instant::now();
    let recorded = {
        let mut guard = store.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
        if only_if_unseen {
            guard.record_active_if_unseen(
                notif_path,
                NotificationFields {
                    app_name: &app_name,
                    title: &title,
                    text: &text,
                    ticker: &ticker,
                },
                silent,
                now,
            )
        } else {
            guard.record_kdeconnect_notification(
                Some(notif_path),
                NotificationFields {
                    app_name: &app_name,
                    title: &title,
                    text: &text,
                    ticker: &ticker,
                },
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
    use super::{
        normalize_body_prefix_20, watch_kdeconnect_with, Deduplicator, NotificationFields,
        DEDUP_WINDOW,
    };
    use crate::gmail::store::Mail;
    use async_io::Timer;
    use futures_lite::future;
    use std::io::{BufRead, BufReader};
    use std::process::{Child, Command, Stdio};
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::Mutex;
    use std::time::{Duration, Instant};
    use zbus::interface;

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
            NotificationFields {
                app_name: "Gmail",
                title: "Alice Smith",
                text: "Invoice ready\nHi, your December invoice is attached below.",
                ticker: "Alice Smith: Invoice ready",
            },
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
            NotificationFields {
                app_name: "Gmail",
                title: "Security alert",
                text: "A new sign-in was detected on your account.",
                ticker: "",
            },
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
            NotificationFields {
                app_name: "Gmail",
                title: "Order update",
                text: "Order update\nOrder #101 has shipped today.",
                ticker: "",
            },
            false,
            t0,
        );

        let same_subject_other_body =
            sample_mail("Order update", "Order #102 has shipped today.");
        assert!(!dedup.is_duplicate(&same_subject_other_body, t0 + Duration::from_secs(5)));
    }

    #[test]
    fn expires_entries_after_ten_minutes_and_ignores_silent_or_other_apps() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();

        assert!(!dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/4"),
            NotificationFields {
                app_name: "WhatsApp",
                title: "Alice",
                text: "Invoice ready\nHi, your December invoice",
                ticker: "",
            },
            false,
            t0,
        ));
        assert!(!dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/5"),
            NotificationFields {
                app_name: "Gmail",
                title: "Alice",
                text: "Invoice ready\nHi, your December invoice",
                ticker: "",
            },
            true,
            t0,
        ));

        let mail = sample_mail("Invoice ready", "Hi, your December invoice");
        assert!(!dedup.is_duplicate(&mail, t0));

        assert!(dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/6"),
            NotificationFields {
                app_name: "Gmail",
                title: "Alice",
                text: "Invoice ready\nHi, your December invoice",
                ticker: "",
            },
            false,
            t0,
        ));
        assert!(dedup.is_duplicate(&mail, t0 + Duration::from_secs(599)));
        assert!(!dedup.is_duplicate(&mail, t0 + Duration::from_secs(601)));
    }

    #[test]
    fn identifies_gmail_app_names_case_insensitively_by_substring() {
        assert!(super::is_gmail_app("Gmail"));
        assert!(super::is_gmail_app("  Android Gmail notifications "));
        assert!(super::is_gmail_app("com.google.android.gm"));
        assert!(!super::is_gmail_app("Google Mail"));
        assert!(!super::is_gmail_app("WhatsApp"));
    }

    #[test]
    fn dismissal_and_history_clear_keep_fingerprints_for_ten_minutes() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();
        let key = "/modules/kdeconnect/devices/dev1/notifications/8";
        assert!(dedup.record_kdeconnect_notification(
            Some(key),
            NotificationFields {
                app_name: "Gmail",
                title: "Alice",
                text: "Invoice ready\nHi, your December invoice",
                ticker: "",
            },
            false,
            t0,
        ));
        let mail = sample_mail("Invoice ready", "Hi, your December invoice");

        // User swipes the KDE Connect notification away or clears Plasma history.
        dedup.remove_key(key);
        dedup.clear_known_paths();
        assert!(dedup.is_duplicate(&mail, t0 + Duration::from_secs(30)));
        assert!(dedup.is_duplicate(&mail, t0 + Duration::from_secs(599)));
        assert!(!dedup.is_duplicate(&mail, t0 + Duration::from_secs(601)));
    }

    #[test]
    fn collapsed_subject_only_and_short_body_notifications_match_mail() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();
        assert!(dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/9"),
            NotificationFields {
                app_name: "Gmail",
                title: "Alice",
                text: "Invoice ready",
                ticker: "",
            },
            false,
            t0,
        ));
        assert!(dedup.is_duplicate(
            &sample_mail("Invoice ready", "Hi, your December invoice is attached."),
            t0 + Duration::from_secs(30),
        ));

        let mut short_body = Deduplicator::new(DEDUP_WINDOW);
        assert!(short_body.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/10"),
            NotificationFields {
                app_name: "Gmail",
                title: "Alice",
                text: "Invoice ready\nHi",
                ticker: "",
            },
            false,
            t0,
        ));
        assert!(short_body.is_duplicate(
            &sample_mail("Invoice ready", "Hi, your December invoice is attached."),
            t0 + Duration::from_secs(30),
        ));
    }

    #[test]
    fn ticker_sender_subject_matches_when_text_is_only_a_snippet() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();
        assert!(dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/11"),
            NotificationFields {
                app_name: "Gmail",
                title: "Alice",
                text: "Hi, your December invoice is attached below.",
                ticker: "Alice: Invoice ready",
            },
            false,
            t0,
        ));
        assert!(dedup.is_duplicate(
            &sample_mail("Invoice ready", "Hi, your December invoice is attached below."),
            t0 + Duration::from_secs(30),
        ));
    }

    #[test]
    fn active_sweep_does_not_refresh_expired_unseen_marker() {
        let mut dedup = Deduplicator::new(DEDUP_WINDOW);
        let t0 = Instant::now();
        let key = "/modules/kdeconnect/devices/dev1/notifications/7";
        let mail = sample_mail("Daily digest", "First twenty chars!!");

        assert!(dedup.record_active_if_unseen(
            key,
            NotificationFields {
                app_name: "Gmail",
                title: "Digest",
                text: "Daily digest\nFirst twenty chars!!",
                ticker: "",
            },
            false,
            t0,
        ));
        let after_expiry = t0 + Duration::from_secs(601);
        assert!(!dedup.is_duplicate(&mail, after_expiry));
        assert!(!dedup.record_active_if_unseen(
            key,
            NotificationFields {
                app_name: "Gmail",
                title: "Digest",
                text: "Daily digest\nFirst twenty chars!!",
                ticker: "",
            },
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

    struct PrivateBus {
        child: Child,
        address: String,
    }

    impl PrivateBus {
        fn start() -> Option<Self> {
            let mut child = Command::new("dbus-daemon")
                .args(["--session", "--nofork", "--print-address=1"])
                .stdout(Stdio::piped())
                .stderr(Stdio::null())
                .spawn()
                .ok()?;
            let stdout = child.stdout.take()?;
            let mut line = String::new();
            BufReader::new(stdout).read_line(&mut line).ok()?;
            let address = line.trim().to_string();
            if address.is_empty() {
                let _ = child.kill();
                let _ = child.wait();
                return None;
            }
            Some(Self { child, address })
        }
    }

    impl Drop for PrivateBus {
        fn drop(&mut self) {
            let _ = self.child.kill();
            let _ = self.child.wait();
        }
    }

    struct MockDaemon;

    #[interface(name = "org.kde.kdeconnect.daemon")]
    impl MockDaemon {
        #[zbus(name = "devices")]
        fn devices(&self, _only_reachable: bool, _only_paired: bool) -> Vec<String> {
            vec!["dev1".to_string()]
        }
    }

    struct MockNotifications;

    #[interface(name = "org.kde.kdeconnect.device.notifications")]
    impl MockNotifications {
        #[zbus(name = "activeNotifications")]
        fn active_notifications(&self) -> Vec<String> {
            vec!["2".to_string()]
        }
    }

    struct MockNotification {
        app_name: &'static str,
        title: &'static str,
        text: &'static str,
        ticker: &'static str,
        silent: bool,
    }

    #[interface(name = "org.kde.kdeconnect.device.notifications.notification")]
    impl MockNotification {
        #[zbus(property, name = "appName")]
        fn app_name(&self) -> String {
            self.app_name.to_string()
        }

        #[zbus(property, name = "title")]
        fn title(&self) -> String {
            self.title.to_string()
        }

        #[zbus(property, name = "text")]
        fn text(&self) -> String {
            self.text.to_string()
        }

        #[zbus(property, name = "ticker")]
        fn ticker(&self) -> String {
            self.ticker.to_string()
        }

        #[zbus(property, name = "silent")]
        fn silent(&self) -> bool {
            self.silent
        }
    }

    async fn wait_for<F: FnMut() -> bool>(mut condition: F, what: &str) {
        for _ in 0..200 {
            if condition() {
                return;
            }
            Timer::after(Duration::from_millis(25)).await;
        }
        panic!("timed out waiting for {what}");
    }

    #[test]
    fn kdeconnect_listener_records_active_and_posted_notifications_and_keeps_them_after_dismissal() {
        let Some(bus) = PrivateBus::start() else {
            eprintln!("skipping KDE Connect D-Bus listener test: dbus-daemon unavailable");
            return;
        };
        let store = Mutex::new(Deduplicator::default());
        let present = AtomicBool::new(false);
        let initialized = AtomicBool::new(false);
        let notifications_path = "/modules/kdeconnect/devices/dev1/notifications";

        zbus::block_on(async {
            let mock = zbus::connection::Builder::address(bus.address.as_str())
                .expect("parse private bus address")
                .name("org.kde.kdeconnect")
                .expect("claim mock KDE Connect name")
                .serve_at("/modules/kdeconnect", MockDaemon)
                .expect("serve mock daemon")
                .serve_at(notifications_path, MockNotifications)
                .expect("serve mock notifications")
                .serve_at(
                    "/modules/kdeconnect/devices/dev1/notifications/1",
                    MockNotification {
                        app_name: "Android GmAiL notification",
                        title: "Alice Smith",
                        text: "Invoice ready\nHi, your December invoice is attached below.",
                        ticker: "Alice Smith: Invoice ready",
                        silent: false,
                    },
                )
                .expect("serve posted notification")
                .serve_at(
                    "/modules/kdeconnect/devices/dev1/notifications/2",
                    MockNotification {
                        app_name: "Gmail",
                        title: "Bob",
                        text: "Weekly digest\nHello from the weekly digest.",
                        ticker: "",
                        silent: false,
                    },
                )
                .expect("serve active notification")
                .build()
                .await
                .expect("connect mock service");
            let listener_connection = zbus::connection::Builder::address(bus.address.as_str())
                .expect("parse private bus address")
                .method_timeout(Duration::from_millis(500))
                .build()
                .await
                .expect("connect listener");
            let listener = watch_kdeconnect_with(
                listener_connection,
                &["org.kde.kdeconnect"],
                &store,
                &present,
                &initialized,
                false,
            );
            let active_mail = sample_mail("Weekly digest", "Hello from the weekly digest.");
            let posted_mail = sample_mail(
                "Invoice ready",
                "Hi, your December invoice is attached below.",
            );
            let drive = async {
                wait_for(|| initialized.load(Ordering::Relaxed), "listener initialization").await;
                wait_for(
                    || {
                        store
                            .lock()
                            .unwrap()
                            .is_duplicate(&active_mail, Instant::now())
                    },
                    "active notification sweep",
                )
                .await;
                mock.emit_signal(
                    None::<()>,
                    notifications_path,
                    "org.kde.kdeconnect.device.notifications",
                    "notificationPosted",
                    &("1",),
                )
                .await
                .expect("emit notificationPosted");
                wait_for(
                    || {
                        store
                            .lock()
                            .unwrap()
                            .is_duplicate(&posted_mail, Instant::now())
                    },
                    "posted notification recording",
                )
                .await;

                mock.emit_signal(
                    None::<()>,
                    notifications_path,
                    "org.kde.kdeconnect.device.notifications",
                    "notificationRemoved",
                    &("1",),
                )
                .await
                .expect("emit notificationRemoved");
                wait_for(
                    || {
                        !store
                            .lock()
                            .unwrap()
                            .known_paths
                            .contains_key("/modules/kdeconnect/devices/dev1/notifications/1")
                    },
                    "notification removal",
                )
                .await;
                assert!(
                    store
                        .lock()
                        .unwrap()
                        .is_duplicate(&posted_mail, Instant::now()),
                    "dismissed notification must stay deduplicated"
                );
                mock.emit_signal(
                    None::<()>,
                    notifications_path,
                    "org.kde.kdeconnect.device.notifications",
                    "allNotificationsRemoved",
                    &(),
                )
                .await
                .expect("emit allNotificationsRemoved");
                Timer::after(Duration::from_millis(100)).await;
                assert!(
                    store
                        .lock()
                        .unwrap()
                        .is_duplicate(&posted_mail, Instant::now()),
                    "cleared notification history must stay deduplicated"
                );
            };
            future::or(
                async {
                    if let Err(err) = listener.await {
                        panic!("KDE Connect listener exited: {err}");
                    }
                    panic!("KDE Connect listener ended unexpectedly");
                },
                drive,
            )
            .await;
        });
    }
}
