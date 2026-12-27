//! Lightweight Gmail IMAP IDLE notifier.
//!
//! On new mail it caches a trimmed copy, shows a `notify-send` toast with a
//! `View` action (kept in KDE notification history via the `watchers.desktop`
//! app identity) and opens a small title/sender/content viewer when clicked.

mod config;
mod imap;
mod mime;
mod notify;
mod store;

use config::GmailConfig;
use imap::{IdleEvent, ImapClient, MailboxInfo, Transport, COMMAND_TIMEOUT};
use store::{Mail, MailStore, SyncState};
use std::collections::BTreeMap;
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

const MAX_FETCH_BYTES: usize = 8 * 1024 * 1024;

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        None | Some("daemon") => run_daemon(),
        Some("view") => match view_command(args.get(1).map(String::as_str)) {
            Ok(()) => 0,
            Err(error) => {
                eprintln!("watchers gmail: {error}");
                1
            }
        },
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => {
            eprintln!("watchers gmail: unknown command '{other}'");
            print_usage();
            2
        }
    }
}

fn print_usage() {
    eprintln!(
        "Usage: watchers gmail [command]

Commands:
  daemon             watch Gmail over IMAP IDLE and notify on new mail (default)
  view [id]          open a cached message (latest if id is omitted) in the viewer

Config: $XDG_CONFIG_HOME/watchers/gmail-watcher.json or
        WATCHERS_GMAIL_EMAIL and WATCHERS_GMAIL_APP_PASSWORD (Gmail app password)
Cache:  $XDG_CACHE_HOME/watchers/gmail/{{state.json,mails.json}}"
    );
}

fn view_command(id: Option<&str>) -> Result<(), String> {
    let store = MailStore::new(config::cache_dir());
    let mail = store.find_mail(id).ok_or_else(|| match id {
        Some(id) => format!("no cached mail with id {id}"),
        None => "no cached mail yet".to_string(),
    })?;
    notify::show_mail(&mail)
}

pub fn run_daemon() -> ! {
    let mut last_log = String::new();
    loop {
        let config = match config::load_config() {
            Ok(config) => config,
            Err(error) => {
                let message = error.to_string();
                if last_log != message {
                    eprintln!("watchers gmail: {message}");
                    last_log = message;
                }
                thread::sleep(Duration::from_secs(10));
                continue;
            }
        };
        let store = MailStore::new(config::cache_dir());
        match watch_connection(&config, &store, |mail| notify::notify_mail_async(mail)) {
            Ok(()) => {
                last_log.clear();
                eprintln!("watchers gmail: connection ended; reconnecting");
            }
            Err(error) => {
                let message = format!("watchers gmail: {error}");
                if last_log != message {
                    eprintln!("{message}");
                    last_log = message;
                }
            }
        }
        thread::sleep(Duration::from_secs(config.reconnect_delay_secs.max(1)));
    }
}

fn watch_connection<F>(config: &GmailConfig, store: &MailStore, mut notify: F) -> Result<(), String>
where
    F: FnMut(Mail),
{
    let mut client = imap::connect_tls(&config.host, config.port, COMMAND_TIMEOUT)?;
    client.login(&config.email, &config.app_password)?;
    let mut state = store.load_sync_state();
    let mut info = client.select(&config.mailbox)?;
    reconcile_mailbox(
        &mut client,
        config,
        store,
        &mut state,
        &info,
        &mut notify,
    )?;
    loop {
        match client.idle_wait(Duration::from_secs(config.idle_timeout_secs))? {
            IdleEvent::NewMail => {
                sync_new_mail(&mut client, config, store, &mut state, &mut notify)?;
            }
            IdleEvent::Timeout => {
                info = client.select(&config.mailbox)?;
                reconcile_mailbox(
                    &mut client,
                    config,
                    store,
                    &mut state,
                    &info,
                    &mut notify,
                )?;
            }
        }
    }
}

fn reconcile_mailbox<T: Transport, F: FnMut(Mail)>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    store: &MailStore,
    state: &mut SyncState,
    info: &MailboxInfo,
    notify: &mut F,
) -> Result<(), String> {
    let uidvalidity_changed = state.initialized
        && state.uidvalidity != 0
        && info.uidvalidity != 0
        && state.uidvalidity != info.uidvalidity;
    if uidvalidity_changed {
        eprintln!(
            "watchers gmail: mailbox UIDVALIDITY changed ({} -> {}); resetting baseline",
            state.uidvalidity, info.uidvalidity
        );
    }
    if !state.initialized || uidvalidity_changed {
        let baseline = baseline_uid(client, info)?;
        *state = SyncState {
            uidvalidity: info.uidvalidity,
            last_uid: baseline,
            initialized: true,
        };
        save_state(store, state)?;
        return Ok(());
    }
    if state.uidvalidity == 0 && info.uidvalidity != 0 {
        state.uidvalidity = info.uidvalidity;
        state.initialized = true;
        save_state(store, state)?;
    }
    sync_new_mail(client, config, store, state, notify)
}

fn baseline_uid<T: Transport>(
    client: &mut ImapClient<T>,
    info: &MailboxInfo,
) -> Result<u64, String> {
    if info.uidnext > 0 {
        return Ok(info.uidnext - 1);
    }
    if info.exists == 0 {
        return Ok(0);
    }
    Ok(client.search_all_uids()?.into_iter().max().unwrap_or(0))
}

fn sync_new_mail<T: Transport, F: FnMut(Mail)>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    store: &MailStore,
    state: &mut SyncState,
    notify: &mut F,
) -> Result<(), String> {
    let uids = client.search_uids_since(state.last_uid)?;
    for uid in uids {
        let raw = client.fetch_message(uid, MAX_FETCH_BYTES)?;
        let parsed = mime::parse_mail(&raw, config.max_body_bytes);
        let mail = Mail {
            id: format!("{}-{}", state.uidvalidity, uid),
            uid,
            uidvalidity: state.uidvalidity,
            subject: parsed.subject,
            from: parsed.from,
            body: parsed.body,
            received_at: now_ms(),
            extra: BTreeMap::new(),
        };
        if let Err(error) = store.add_mail(&mail, config.keep_mails) {
            eprintln!(
                "watchers gmail: could not cache mail {}: {error}",
                mail.id
            );
        }
        state.last_uid = uid;
        state.initialized = true;
        save_state(store, state)?;
        notify(mail);
    }
    Ok(())
}

fn save_state(store: &MailStore, state: &SyncState) -> Result<(), String> {
    match store.save_sync_state(state)? {
        true => Ok(()),
        false => {
            eprintln!(
                "watchers gmail: state file is unreadable or from a newer revision; leaving it untouched"
            );
            Ok(())
        }
    }
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_millis().min(u128::from(u64::MAX)) as u64)
        .unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::imap::testing::MockTransport;
    use super::imap::{ImapClient, MailboxInfo};
    use super::store::{MailStore, SyncState};
    use super::{reconcile_mailbox, sync_new_mail};
    use crate::gmail::config::GmailConfig;
    use std::fs;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_ID: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);
    impl TempDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-gmail-flow-{}-{}",
                std::process::id(),
                NEXT_ID.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }
    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn test_config() -> GmailConfig {
        GmailConfig {
            email: "user@gmail.com".to_string(),
            app_password: "app-password".to_string(),
            max_body_bytes: 4096,
            keep_mails: 10,
            ..GmailConfig::default()
        }
    }

    fn fetch_response(tag: &str, raw: &str) -> String {
        format!(
            "* 1 FETCH (BODY[] {{{}}}\r\n{}\r\n)\r\n{tag} OK FETCH completed\r\n",
            raw.len(),
            raw
        )
    }

    #[test]
    fn first_run_baselines_existing_mail_without_notifying() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        let config = test_config();
        let mut client = ImapClient::new(MockTransport::from_text(""));
        let mut state = store.load_sync_state();
        let mut notified = Vec::new();
        reconcile_mailbox(
            &mut client,
            &config,
            &store,
            &mut state,
            &MailboxInfo {
                exists: 10,
                uidvalidity: 42,
                uidnext: 105,
            },
            &mut |mail| notified.push(mail),
        )
        .unwrap();
        assert!(notified.is_empty());
        assert_eq!(
            state,
            SyncState {
                uidvalidity: 42,
                last_uid: 104,
                initialized: true
            }
        );
        let persisted = store.load_sync_state();
        assert_eq!(persisted, state);
    }

    #[test]
    fn new_mail_is_fetched_cached_and_notified_in_order() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        let config = test_config();
        let first = concat!(
            "From: =?UTF-8?Q?Alice?= <alice@example.com>\r\n",
            "Subject: First mail\r\n",
            "Content-Type: text/plain; charset=utf-8\r\n",
            "\r\n",
            "Hello from Alice"
        );
        let second = concat!(
            "From: Bob <bob@example.com>\r\n",
            "Subject: Second mail\r\n",
            "\r\n",
            "Hello from Bob"
        );
        let script = format!(
            "* SEARCH 105 106\r\nA0001 OK SEARCH completed\r\n{}{}",
            fetch_response("A0002", first),
            fetch_response("A0003", second)
        );
        let transport = MockTransport::from_text(&script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        let mut state = SyncState {
            uidvalidity: 42,
            last_uid: 104,
            initialized: true,
        };
        let mut notified = Vec::new();
        sync_new_mail(
            &mut client,
            &config,
            &store,
            &mut state,
            &mut |mail| notified.push(mail),
        )
        .unwrap();
        assert_eq!(state.last_uid, 106);
        assert_eq!(
            notified
                .iter()
                .map(|mail| mail.subject.as_str())
                .collect::<Vec<_>>(),
            ["First mail", "Second mail"]
        );
        assert_eq!(notified[0].from, "Alice <alice@example.com>");
        assert_eq!(notified[0].body, "Hello from Alice");
        let cached = store.load_mails();
        assert_eq!(cached.len(), 2);
        assert_eq!(cached[0].id, "42-106");
        assert_eq!(cached[0].subject, "Second mail");
        assert_eq!(cached[1].id, "42-105");
        assert_eq!(store.load_sync_state().last_uid, 106);
        let written = written.lock().unwrap().clone();
        assert!(written.contains("A0001 UID SEARCH UID 105:*\r\n"));
        assert!(written.contains("A0002 UID FETCH 105 (BODY.PEEK[])\r\n"));
        assert!(written.contains("A0003 UID FETCH 106 (BODY.PEEK[])\r\n"));
    }

    #[test]
    fn uidvalidity_change_resets_baseline_without_notifying_old_mail() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        let config = test_config();
        let mut state = SyncState {
            uidvalidity: 41,
            last_uid: 200,
            initialized: true,
        };
        store.save_sync_state(&state).unwrap();
        let transport = MockTransport::from_text("");
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        let mut notified = Vec::new();
        reconcile_mailbox(
            &mut client,
            &config,
            &store,
            &mut state,
            &MailboxInfo {
                exists: 8,
                uidvalidity: 42,
                uidnext: 106,
            },
            &mut |mail| notified.push(mail),
        )
        .unwrap();
        assert!(notified.is_empty());
        assert_eq!(state.uidvalidity, 42);
        assert_eq!(state.last_uid, 105);
        assert_eq!(store.load_sync_state().last_uid, 105);
        assert!(written.lock().unwrap().is_empty());
    }

    #[test]
    fn baseline_falls_back_to_highest_uid_when_uidnext_is_missing() {
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        let config = test_config();
        let mut state = store.load_sync_state();
        let transport =
            MockTransport::from_text("* SEARCH 7 9 3\r\nA0001 OK SEARCH completed\r\n");
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        reconcile_mailbox(
            &mut client,
            &config,
            &store,
            &mut state,
            &MailboxInfo {
                exists: 3,
                uidvalidity: 42,
                uidnext: 0,
            },
            &mut |_| panic!("fresh baseline must not notify"),
        )
        .unwrap();
        assert_eq!(state.last_uid, 9);
        assert!(written.lock().unwrap().contains("A0001 UID SEARCH ALL\r\n"));
    }

    #[test]
    fn idle_new_mail_event_drives_fetch_and_notification() {
        // A new-mail IDLE wake-up followed by a search/fetch behaves like the
        // daemon's main loop without waiting on a socket timeout.
        let root = TempDir::new();
        let store = MailStore::new(root.0.clone());
        let config = test_config();
        let raw = "From: Carol <carol@example.com>\r\nSubject: IDLE mail\r\n\r\nPing";
        let script = format!(
            "+ idling\r\n* 1 EXISTS\r\nA0001 OK IDLE terminated\r\n* SEARCH 107\r\nA0002 OK SEARCH completed\r\n{}",
            fetch_response("A0003", raw)
        );
        let transport = MockTransport::from_text(&script);
        let mut client = ImapClient::new(transport);
        assert_eq!(
            client.idle_wait(std::time::Duration::from_millis(10)).unwrap(),
            super::IdleEvent::NewMail
        );
        let mut state = SyncState {
            uidvalidity: 42,
            last_uid: 106,
            initialized: true,
        };
        let mut notified = Vec::new();
        sync_new_mail(
            &mut client,
            &config,
            &store,
            &mut state,
            &mut |mail| notified.push(mail),
        )
        .unwrap();
        assert_eq!(notified.len(), 1);
        assert_eq!(notified[0].subject, "IDLE mail");
        assert_eq!(store.load_mails()[0].id, "42-107");
    }
}
