//! Lightweight multi-account Gmail IMAP IDLE notifier.
//!
//! Each configured account authenticates with a Gmail app password and gets its
//! own IMAP IDLE connection and revisioned cache
//! (`accounts/<account>/mails.json`, `state.json`). New mail is cached, and
//! accounts with `toast_notification: true` also show a `notify-send` toast with
//! a `View` action (kept in KDE notification history via the `watchers.desktop`
//! app identity). View spawns `watchers mail view <account>`, a separate Slint
//! process showing cached mail in pages of ten with a Load more button; closing
//! it leaves the daemon idling every account.

mod config;
mod imap;
mod mime;
mod notify;
mod store;
mod viewer;

use config::GmailConfig;
use imap::{IdleEvent, ImapClient, MailboxInfo, Transport, COMMAND_TIMEOUT};
use std::collections::BTreeMap;
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use store::{Mail, MailStore, SyncState};

const MAX_FETCH_BYTES: usize = 8 * 1024 * 1024;

#[derive(Clone, Debug, PartialEq, Eq)]
enum Command {
    Daemon,
    View(Option<String>),
    Help,
}

fn parse_command(args: &[String]) -> Result<Command, String> {
    match args.first().map(String::as_str) {
        None | Some("daemon") => Ok(Command::Daemon),
        Some("view") => Ok(Command::View(args.get(1).cloned())),
        Some("-h" | "--help" | "help") => Ok(Command::Help),
        Some(other) => Err(format!("unknown command '{other}'")),
    }
}

pub fn run(args: &[String]) -> i32 {
    match parse_command(args) {
        Ok(Command::Daemon) => run_daemon(),
        Ok(Command::View(account)) => match view_command(account.as_deref()) {
            Ok(()) => 0,
            Err(error) => {
                eprintln!("watchers mail: {error}");
                1
            }
        },
        Ok(Command::Help) => {
            print_usage();
            0
        }
        Err(message) => {
            eprintln!("watchers mail: {message}");
            print_usage();
            2
        }
    }
}

fn usage_text() -> String {
    "Usage: watchers mail [command]
       (also available as `watchers gmail`)

Commands:
  daemon             watch every configured Gmail account over IMAP IDLE
                     and notify on new mail (default)
  view [account]     open the Slint cached-mail viewer for <account>
                     (account name is the email local part, e.g. pushkaflow;
                     defaults to the single account or the one with newest mail)

Config: $XDG_CONFIG_HOME/watchers/gmail-watcher.json (or WATCHERS_GMAIL_CONFIG)
        \"accounts\": [ {{ \"email\": \"you@gmail.com\", \"app_password\": \"...\", \"toast_notification\": true }} ]
        App passwords require 2-Step Verification and IMAP enabled on each account.
        Legacy single-account top-level fields are also supported; single-account
        WATCHERS_GMAIL_EMAIL / WATCHERS_GMAIL_APP_PASSWORD override file values.
        toast_notification defaults to true; false keeps caching without toasts.
Cache:  $XDG_CACHE_HOME/watchers/gmail/accounts/<account>/{{state.json,mails.json}}"
        .to_string()
}

fn print_usage() {
    eprintln!("{}", usage_text());
}

fn find_account<'a>(
    configs: &'a [GmailConfig],
    requested: Option<&str>,
    cache_root: &std::path::Path,
) -> Result<&'a GmailConfig, String> {
    if let Some(name) = requested.map(str::trim).filter(|name| !name.is_empty()) {
        return configs
            .iter()
            .find(|config| config.account.eq_ignore_ascii_case(name))
            .ok_or_else(|| {
                let names = configs
                    .iter()
                    .map(|config| config.account.as_str())
                    .collect::<Vec<_>>()
                    .join(", ");
                format!("unknown Gmail account '{name}'; configured accounts: {names}")
            });
    }
    if configs.len() == 1 {
        return Ok(&configs[0]);
    }
    let selected = configs
        .iter()
        .max_by_key(|config| {
            MailStore::for_account(cache_root, &config.account)
                .load_mails()
                .first()
                .map(|mail| mail.received_at)
                .unwrap_or(0)
        })
        .ok_or_else(|| "no Gmail accounts are configured".to_string())?;
    Ok(selected)
}

fn view_command(requested_account: Option<&str>) -> Result<(), String> {
    let configs = config::load_configs().map_err(|error| error.to_string())?;
    let cache_root = config::cache_dir();
    let config = find_account(&configs, requested_account, &cache_root)?;
    let store = MailStore::for_account(&cache_root, &config.account);
    let mails = store.load_mails();
    viewer::run(&config.account, &config.email, &mails)
}

pub fn run_daemon() -> ! {
    loop {
        let configs = match config::load_configs() {
            Ok(configs) => configs,
            Err(error) => {
                eprintln!("watchers mail: {error}");
                thread::sleep(Duration::from_secs(10));
                continue;
            }
        };
        let handles: Vec<_> = configs
            .into_iter()
            .map(|config| {
                let account = config.account.clone();
                thread::Builder::new()
                    .name(format!("gmail-{account}"))
                    .spawn(move || run_account(config))
            })
            .collect();
        let mut handles = handles.into_iter().filter_map(|result| match result {
            Ok(handle) => Some(handle),
            Err(error) => {
                eprintln!("watchers mail: could not start account thread: {error}");
                None
            }
        });
        if let Some(handle) = handles.next() {
            for handle in handles {
                let _ = handle.join();
            }
            let _ = handle.join();
            eprintln!("watchers mail: every account connection loop exited; restarting");
        }
        thread::sleep(Duration::from_secs(10));
    }
}

fn run_account(config: GmailConfig) -> ! {
    let account = config.account.clone();
    let store = MailStore::for_account(&config::cache_dir(), &account);
    let mut last_log = String::new();
    loop {
        match watch_connection(&config, &store, |mail| {
            dispatch_notification(&config, mail)
        }) {
            Ok(()) => {
                last_log.clear();
                eprintln!("watchers mail[{account}]: connection ended; reconnecting");
            }
            Err(error) => {
                let message = format!("watchers mail[{account}]: {error}");
                if last_log != message {
                    eprintln!("{message}");
                    last_log = message;
                }
            }
        }
        thread::sleep(Duration::from_secs(config.reconnect_delay_secs.max(1)));
    }
}

fn dispatch_notification(config: &GmailConfig, mail: Mail) {
    dispatch_notification_with(config, mail, &mut |account, mail| {
        notify::notify_mail_async(account, mail);
    });
}

fn dispatch_notification_with<F>(config: &GmailConfig, mail: Mail, notify: &mut F)
where
    F: FnMut(String, Mail),
{
    if config.toast_notification {
        notify(config.account.clone(), mail);
    }
}

fn watch_connection<F>(config: &GmailConfig, store: &MailStore, mut notify: F) -> Result<(), String>
where
    F: FnMut(Mail),
{
    let mut client = imap::connect_tls(&config.host, config.port, COMMAND_TIMEOUT)?;
    authenticate_connection(&mut client, config)?;
    let mut state = store.load_sync_state();
    let mut info = client.select(&config.mailbox)?;
    reconcile_mailbox(&mut client, config, store, &mut state, &info, &mut notify)?;
    loop {
        match client.idle_wait(Duration::from_secs(config.idle_timeout_secs))? {
            IdleEvent::NewMail => {
                sync_new_mail(&mut client, config, store, &mut state, &mut notify)?;
            }
            IdleEvent::Timeout => {
                info = client.select(&config.mailbox)?;
                reconcile_mailbox(&mut client, config, store, &mut state, &info, &mut notify)?;
            }
        }
    }
}

fn authenticate_connection<T: Transport>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
) -> Result<(), String> {
    client.login(&config.email, &config.app_password)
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
            "watchers mail[{}]: mailbox UIDVALIDITY changed ({} -> {}); resetting baseline",
            config.account, state.uidvalidity, info.uidvalidity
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
                "watchers mail[{}]: could not cache mail {}: {error}",
                config.account, mail.id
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
                "watchers mail: state file is unreadable or from a newer revision; leaving it untouched"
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
    use super::store::{Mail, MailStore, SyncState};
    use super::{
        authenticate_connection, dispatch_notification_with, find_account, parse_command,
        reconcile_mailbox, sync_new_mail, usage_text, Command,
    };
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
            account: "user".to_string(),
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
    fn accounts_get_isolated_cache_directories() {
        let root = TempDir::new();
        let alice = MailStore::for_account(&root.0, "alice");
        let bob = MailStore::for_account(&root.0, "bob");
        let alice_mail = Mail {
            subject: "For Alice".to_string(),
            ..Mail::default()
        };
        let bob_mail = Mail {
            subject: "For Bob".to_string(),
            ..Mail::default()
        };
        let alice_state = SyncState {
            uidvalidity: 1,
            last_uid: 10,
            initialized: true,
        };
        let bob_state = SyncState {
            uidvalidity: 2,
            last_uid: 20,
            initialized: true,
        };
        assert!(alice.add_mail(&alice_mail, 10).unwrap());
        assert!(bob.add_mail(&bob_mail, 10).unwrap());
        assert!(alice.save_sync_state(&alice_state).unwrap());
        assert!(bob.save_sync_state(&bob_state).unwrap());
        assert_eq!(alice.load_mails().len(), 1);
        assert_eq!(alice.load_mails()[0].subject, "For Alice");
        assert_eq!(bob.load_mails().len(), 1);
        assert_eq!(bob.load_mails()[0].subject, "For Bob");
        assert_eq!(alice.load_sync_state(), alice_state);
        assert_eq!(bob.load_sync_state(), bob_state);
        assert_ne!(alice.state_path(), bob.state_path());
        assert_ne!(alice.mails_path(), bob.mails_path());
        assert!(alice.state_path().ends_with("accounts/alice/state.json"));
        assert!(alice.mails_path().ends_with("accounts/alice/mails.json"));
        assert!(bob.state_path().ends_with("accounts/bob/state.json"));
        assert!(!alice.state_path().exists() || alice.state_path().is_file());
    }

    #[test]
    fn cli_parses_view_and_rejects_unknown_commands() {
        assert_eq!(parse_command(&[]), Ok(Command::Daemon));
        assert_eq!(
            parse_command(&["daemon".to_string()]),
            Ok(Command::Daemon)
        );
        assert_eq!(
            parse_command(&["view".to_string()]),
            Ok(Command::View(None))
        );
        assert_eq!(
            parse_command(&["view".to_string(), "PushkaFlow".to_string()]),
            Ok(Command::View(Some("PushkaFlow".to_string())))
        );
        assert_eq!(
            parse_command(&["help".to_string()]),
            Ok(Command::Help)
        );
        assert_eq!(
            parse_command(&["--help".to_string()]),
            Ok(Command::Help)
        );
        let error = parse_command(&["bogus".to_string()])
            .expect_err("unknown command is rejected");
        assert!(error.contains("unknown command 'bogus'"));
    }

    #[test]
    fn usage_documents_multi_account_app_passwords() {
        let usage = usage_text();
        assert!(usage.contains("view [account]"));
        assert!(usage.contains("accounts"));
        assert!(usage.contains("app_password"));
        assert!(usage.contains("toast_notification"));
        assert!(usage.contains("state.json,mails.json"));
        assert!(!usage.contains("mail auth"));
    }

    #[test]
    fn authenticate_connection_uses_app_password_login() {
        let config = test_config();
        let transport = MockTransport::from_text("A0001 OK Success\r\n");
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        authenticate_connection(&mut client, &config).unwrap();
        let commands = written.lock().unwrap().clone();
        assert_eq!(
            commands,
            "A0001 LOGIN \"user@gmail.com\" \"app-password\"\r\n"
        );
        assert!(!commands.contains("AUTHENTICATE"));
    }

    #[test]
    fn authenticate_connection_surfaces_login_failure() {
        let config = test_config();
        let mut client = ImapClient::new(MockTransport::from_text(
            "A0001 NO [AUTHENTICATIONFAILED] Invalid credentials\r\n",
        ));
        let error = authenticate_connection(&mut client, &config).unwrap_err();
        assert!(error.contains("NO"));
        assert!(error.contains("Invalid credentials"));
    }

    #[test]
    fn silent_account_caches_mail_without_notifying() {
        let root = TempDir::new();
        let store = MailStore::for_account(&root.0, "quiet");
        let mut config = test_config();
        config.account = "quiet".to_string();
        config.email = "quiet@gmail.com".to_string();
        config.toast_notification = false;
        let raw = "From: Carol <carol@example.com>\r\nSubject: Silent mail\r\n\r\nPing";
        let script = format!(
            "* SEARCH 107\r\nA0001 OK SEARCH completed\r\n{}",
            fetch_response("A0002", raw)
        );
        let mut client = ImapClient::new(MockTransport::from_text(&script));
        let mut state = SyncState {
            uidvalidity: 42,
            last_uid: 106,
            initialized: true,
        };
        let mut notified = Vec::new();
        sync_new_mail(&mut client, &config, &store, &mut state, &mut |mail| {
            dispatch_notification_with(&config, mail, &mut |account, mail| {
                notified.push((account, mail));
            });
        })
        .unwrap();
        let cached = store.load_mails();
        assert_eq!(cached.len(), 1);
        assert_eq!(cached[0].subject, "Silent mail");
        assert!(
            notified.is_empty(),
            "toast_notification=false must not notify"
        );
    }

    #[test]
    fn toast_notification_flag_defaults_true_and_false_suppresses() {
        let mut config = test_config();
        assert!(config.toast_notification);
        let mut notified = Vec::new();
        dispatch_notification_with(&config, Mail::default(), &mut |account, _| {
            notified.push(account);
        });
        assert_eq!(notified, vec!["user".to_string()]);

        config.toast_notification = false;
        let mut notified = Vec::new();
        dispatch_notification_with(&config, Mail::default(), &mut |account, _| {
            notified.push(account);
        });
        assert!(notified.is_empty());
    }

    #[test]
    fn find_account_selects_by_name_or_latest_cached_mail() {
        let mut pushka = test_config();
        pushka.account = "pushkaflow".to_string();
        pushka.email = "pushkaflow@gmail.com".to_string();
        let mut quiet = test_config();
        quiet.account = "quiet".to_string();
        quiet.email = "quiet@gmail.com".to_string();
        let configs = vec![pushka.clone(), quiet.clone()];
        let root = TempDir::new();
        assert_eq!(
            find_account(&configs, Some("PUSHKAFLOW"), &root.0)
                .unwrap()
                .account,
            "pushkaflow"
        );
        assert_eq!(
            find_account(&configs, Some("quiet"), &root.0)
                .unwrap()
                .account,
            "quiet"
        );
        let error = find_account(&configs, Some("missing"), &root.0).unwrap_err();
        assert!(error.contains("unknown Gmail account"));
        assert!(error.contains("pushkaflow, quiet"));

        assert_eq!(
            find_account(&[pushka.clone()], None, &root.0)
                .unwrap()
                .account,
            "pushkaflow"
        );

        let older = Mail {
            received_at: 100,
            ..Mail::default()
        };
        let newer = Mail {
            received_at: 200,
            ..Mail::default()
        };
        MailStore::for_account(&root.0, "pushkaflow")
            .add_mail(&older, 10)
            .unwrap();
        MailStore::for_account(&root.0, "quiet")
            .add_mail(&newer, 10)
            .unwrap();
        assert_eq!(
            find_account(&configs, None, &root.0).unwrap().account,
            "quiet"
        );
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
        sync_new_mail(&mut client, &config, &store, &mut state, &mut |mail| {
            notified.push(mail)
        })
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
        let transport = MockTransport::from_text("* SEARCH 7 9 3\r\nA0001 OK SEARCH completed\r\n");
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
            client
                .idle_wait(std::time::Duration::from_millis(10))
                .unwrap(),
            super::IdleEvent::NewMail
        );
        let mut state = SyncState {
            uidvalidity: 42,
            last_uid: 106,
            initialized: true,
        };
        let mut notified = Vec::new();
        sync_new_mail(&mut client, &config, &store, &mut state, &mut |mail| {
            notified.push(mail)
        })
        .unwrap();
        assert_eq!(notified.len(), 1);
        assert_eq!(notified[0].subject, "IDLE mail");
        assert_eq!(store.load_mails()[0].id, "42-107");
    }
}
