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

mod calendar;
mod config;
mod dedup;
mod imap;
mod mime;
mod notify;
mod store;
mod viewer;
mod viewer_instance;

use config::GmailConfig;
use imap::{IdleEvent, ImapClient, MailboxInfo, Transport, COMMAND_TIMEOUT};
use std::collections::BTreeMap;
use std::fmt;
use std::thread;
use std::time::Duration;
use store::{Mail, MailStore, SyncState};

const MAX_FETCH_BYTES: usize = 8 * 1024 * 1024;

pub(super) fn debug_log(enabled: bool, args: fmt::Arguments<'_>) {
    if enabled {
        eprintln!("[DEBUG] watchers mail: {args}");
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
enum Command {
    Daemon { debug: bool },
    View {
        account: Option<String>,
        mail_id: Option<String>,
        debug: bool,
    },
    Accounts,
    Help,
}

fn parse_command(args: &[String]) -> Result<Command, String> {
    let mut debug = false;
    let mut mail_id: Option<String> = None;
    let mut positional: Vec<&str> = Vec::new();
    let mut iter = args.iter();
    while let Some(arg) = iter.next() {
        match arg.as_str() {
            "-d" | "--debug" => debug = true,
            "--mail-id" => {
                let value = iter
                    .next()
                    .ok_or_else(|| "missing value for '--mail-id'".to_string())?;
                let trimmed = value.trim();
                if trimmed.is_empty() {
                    return Err("empty value for '--mail-id'".to_string());
                }
                mail_id = Some(trimmed.to_string());
            }
            value if value.starts_with("--mail-id=") => {
                let trimmed = value.trim_start_matches("--mail-id=").trim();
                if trimmed.is_empty() {
                    return Err("empty value for '--mail-id'".to_string());
                }
                mail_id = Some(trimmed.to_string());
            }
            "-h" | "--help" => positional.push(arg.as_str()),
            value if value.starts_with('-') && value != "-" => {
                return Err(format!("unknown option '{value}'"));
            }
            value => positional.push(value),
        }
    }
    match positional.as_slice() {
        [] | ["daemon"] => {
            if mail_id.is_some() {
                Err("'--mail-id' is only valid with 'view'".to_string())
            } else {
                Ok(Command::Daemon { debug })
            }
        }
        ["view"] => Ok(Command::View {
            account: None,
            mail_id,
            debug,
        }),
        ["view", account] => Ok(Command::View {
            account: Some((*account).to_string()),
            mail_id,
            debug,
        }),
        ["accounts"] => {
            if mail_id.is_some() {
                Err("'--mail-id' is only valid with 'view'".to_string())
            } else {
                Ok(Command::Accounts)
            }
        }
        ["-h"] | ["--help"] | ["help"] => {
            if mail_id.is_some() {
                Err("'--mail-id' is only valid with 'view'".to_string())
            } else {
                Ok(Command::Help)
            }
        }
        ["daemon", extra, ..] => Err(format!("unexpected argument '{extra}' for daemon")),
        ["view", _, extra, ..] => Err(format!("unexpected argument '{extra}' for view")),
        [other, ..] => Err(format!("unknown command '{other}'")),
    }
}

pub fn run(args: &[String]) -> i32 {
    match parse_command(args) {
        Ok(Command::Daemon { debug }) => run_daemon(debug),
        Ok(Command::View {
            account,
            mail_id,
            debug,
        }) => match view_command(account.as_deref(), mail_id.as_deref(), debug) {
            Ok(()) => 0,
            Err(error) => {
                eprintln!("watchers mail: {error}");
                1
            }
        },
        Ok(Command::Accounts) => match accounts_command() {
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
    "Usage: watchers mail [-d|--debug] [command]
       (also available as `watchers gmail`)

Options:
  -d, --debug        print debug lines to stderr (accepted before or after command)

Commands:
  daemon             watch every configured Gmail account over IMAP IDLE
                     and notify on new mail (default)
  view [account] [--mail-id <id>]
                     open the Slint mail viewer on the All inboxes tab with tabs
                     for all configured accounts and folders: Inbox, Spam
                     (account name is the email local part, e.g. pushkaflow;
                     defaults to the single account or the one with newest mail)
  accounts           print configured Gmail account names (one per line)

Config: $XDG_CONFIG_HOME/watchers/gmail-watcher.json (or WATCHERS_GMAIL_CONFIG)
        \"accounts\": [ {{ \"email\": \"you@gmail.com\", \"app_password\": \"...\", \"toast_notification\": true, \"web_url_prefix\": \"https://mail.google.com/mail/u/0/#inbox/\" }} ]
        App passwords require 2-Step Verification and IMAP enabled on each account.
        Legacy single-account top-level fields are also supported; single-account
        WATCHERS_GMAIL_EMAIL / WATCHERS_GMAIL_APP_PASSWORD override file values.
        toast_notification defaults to true; false keeps caching without toasts.
        web_url_prefix is optional and enables the viewer's Open in Gmail button.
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

fn accounts_command() -> Result<(), String> {
    let configs = config::load_configs().map_err(|error| error.to_string())?;
    for config in configs {
        println!("{}", config.account);
    }
    Ok(())
}

fn view_command(
    requested_account: Option<&str>,
    mail_id: Option<&str>,
    debug: bool,
) -> Result<(), String> {
    debug_log(debug, format_args!("loading Gmail configuration"));
    let configs = config::load_configs().map_err(|error| error.to_string())?;
    debug_log(
        debug,
        format_args!("loaded {} configured Gmail account(s)", configs.len()),
    );
    let cache_root = config::cache_dir();
    let selected = find_account(&configs, requested_account, &cache_root)?;
    let selected_index = configs
        .iter()
        .position(|config| config.account == selected.account)
        .unwrap_or(0);
    debug_log(
        debug,
        format_args!(
            "mail[{}]: opening viewer for {} (mail_id={mail_id:?})",
            selected.account,
            selected.email
        ),
    );
    viewer::run(&configs, selected_index, mail_id, &cache_root, debug)
}

pub fn run_daemon(debug: bool) -> ! {
    notify::ensure_notifyrc_installed();
    dedup::spawn_kdeconnect_listener(debug);
    loop {
        debug_log(debug, format_args!("daemon: loading Gmail configuration"));
        let configs = match config::load_configs() {
            Ok(configs) => configs,
            Err(error) => {
                eprintln!("watchers mail: {error}");
                thread::sleep(Duration::from_secs(10));
                continue;
            }
        };
        debug_log(
            debug,
            format_args!("daemon: loaded {} account(s)", configs.len()),
        );
        let handles: Vec<_> = configs
            .into_iter()
            .map(|config| {
                let account = config.account.clone();
                thread::Builder::new()
                    .name(format!("gmail-{account}"))
                    .spawn(move || run_account(config, debug))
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

fn run_account(config: GmailConfig, debug: bool) -> ! {
    let account = config.account.clone();
    let store = MailStore::for_account(&config::cache_dir(), &account);
    let mut last_log = String::new();
    loop {
        debug_log(debug, format_args!("mail[{account}]: starting connection loop"));
        match watch_connection(
            &config,
            &store,
            |mail| dispatch_notification(&config, mail, debug),
            debug,
        ) {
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
        let delay = config.reconnect_delay_secs.max(1);
        debug_log(debug, format_args!("mail[{account}]: reconnecting in {delay}s"));
        thread::sleep(Duration::from_secs(delay));
    }
}

fn dispatch_notification(config: &GmailConfig, mail: Mail, debug: bool) {
    dispatch_notification_filtered(
        config,
        mail,
        &mut |mail| {
            let duplicate = dedup::is_duplicate_of_kdeconnect(mail, debug);
            if duplicate {
                debug_log(
                    debug,
                    format_args!(
                        "mail[{}]: suppressed toast for {:?} (already notified via KDE Connect within 10m)",
                        config.account, mail.subject
                    ),
                );
            }
            duplicate
        },
        &mut notify::notify_mail_async,
    );
}

fn dispatch_notification_filtered<D, F>(
    config: &GmailConfig,
    mail: Mail,
    is_duplicate: &mut D,
    notify: &mut F,
) where
    D: FnMut(&Mail) -> bool,
    F: FnMut(String, Mail),
{
    dispatch_notification_with(config, mail, &mut |account, mail| {
        if is_duplicate(&mail) {
            return;
        }
        notify(account, mail);
    });
}

fn is_inbox_mailbox(mailbox: &str) -> bool {
    mailbox.trim().eq_ignore_ascii_case("INBOX")
}

fn dispatch_notification_with<F>(config: &GmailConfig, mail: Mail, notify: &mut F)
where
    F: FnMut(String, Mail),
{
    if config.toast_notification && is_inbox_mailbox(&config.mailbox) {
        notify(config.account.clone(), mail);
    }
}

fn watch_connection<F>(
    config: &GmailConfig,
    store: &MailStore,
    mut notify: F,
    debug: bool,
) -> Result<(), String>
where
    F: FnMut(Mail),
{
    debug_log(
        debug,
        format_args!(
            "mail[{}]: connecting to {}:{}",
            config.account, config.host, config.port
        ),
    );
    let mut client = imap::connect_tls(&config.host, config.port, COMMAND_TIMEOUT)?;
    debug_log(
        debug,
        format_args!("mail[{}]: TLS connected; sending LOGIN", config.account),
    );
    authenticate_connection(&mut client, config)?;
    debug_log(debug, format_args!("mail[{}]: login succeeded", config.account));
    let mut state = store.load_sync_state();
    debug_log(
        debug,
        format_args!(
            "mail[{}]: loaded sync state initialized={} uidvalidity={} last_uid={}",
            config.account, state.initialized, state.uidvalidity, state.last_uid
        ),
    );
    debug_log(
        debug,
        format_args!("mail[{}]: selecting mailbox {}", config.account, config.mailbox),
    );
    let mut info = client.select(&config.mailbox)?;
    debug_log(
        debug,
        format_args!(
            "mail[{}]: selected {} exists={} uidvalidity={} uidnext={}",
            config.account, config.mailbox, info.exists, info.uidvalidity, info.uidnext
        ),
    );
    reconcile_mailbox(
        &mut client,
        config,
        store,
        &mut state,
        &info,
        &mut notify,
        debug,
    )?;
    client.shrink_buffer();
    crate::trim_process_heap();
    debug_log(debug, format_args!("mail[{}]: entering IDLE loop", config.account));
    loop {
        match client.idle_wait(Duration::from_secs(config.idle_timeout_secs))? {
            IdleEvent::NewMail => {
                debug_log(
                    debug,
                    format_args!("mail[{}]: IDLE reported new mail", config.account),
                );
                sync_new_mail(&mut client, config, store, &mut state, &mut notify, debug)?;
            }
            IdleEvent::Timeout => {
                debug_log(
                    debug,
                    format_args!("mail[{}]: IDLE timeout; reconciling mailbox", config.account),
                );
                info = client.select(&config.mailbox)?;
                reconcile_mailbox(
                    &mut client,
                    config,
                    store,
                    &mut state,
                    &info,
                    &mut notify,
                    debug,
                )?;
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
    debug: bool,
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
        debug_log(
            debug,
            format_args!(
                "mail[{}]: setting baseline for {} (uidvalidity {}, uidnext {})",
                config.account, config.mailbox, info.uidvalidity, info.uidnext
            ),
        );
        let baseline = baseline_uid(client, info)?;
        *state = SyncState {
            uidvalidity: info.uidvalidity,
            last_uid: baseline,
            initialized: true,
        };
        save_state(store, state)?;
        debug_log(
            debug,
            format_args!(
                "mail[{}]: baseline saved at last_uid={}",
                config.account, baseline
            ),
        );
        return Ok(());
    }
    if state.uidvalidity == 0 && info.uidvalidity != 0 {
        state.uidvalidity = info.uidvalidity;
        state.initialized = true;
        save_state(store, state)?;
    }
    sync_new_mail(client, config, store, state, notify, debug)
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
    debug: bool,
) -> Result<(), String> {
    let uids = client.search_uids_since(state.last_uid)?;
    debug_log(
        debug,
        format_args!(
            "mail[{}]: search after UID {} returned {} new message(s)",
            config.account,
            state.last_uid,
            uids.len()
        ),
    );
    let fetched_any = !uids.is_empty();
    for uid in uids {
        debug_log(debug, format_args!("mail[{}]: fetching UID {}", config.account, uid));
        let fetched = client.fetch_message(uid, MAX_FETCH_BYTES)?;
        let parsed = mime::parse_mail(&fetched.raw, config.max_body_bytes);
        drop(fetched.raw);
        let mut extra = BTreeMap::new();
        if let Some(markdown) = parsed.body_markdown {
            extra.insert(
                "body_markdown".to_string(),
                serde_json::Value::String(markdown),
            );
        }
        if let Some(thread_id) = fetched.gmail_thread_id {
            extra.insert(
                "gmail_thread_id".to_string(),
                serde_json::Value::String(thread_id.to_string()),
            );
        }
        let mail = Mail {
            id: format!("{}-{}", state.uidvalidity, uid),
            uid,
            uidvalidity: state.uidvalidity,
            subject: parsed.subject,
            from: parsed.from,
            body: parsed.body,
            received_at: parsed.date_ms.unwrap_or_else(now_ms),
            extra,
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
    if fetched_any {
        client.shrink_buffer();
        crate::trim_process_heap();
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
    rust_common::time::now_epoch_ms()
}

#[cfg(test)]
mod tests {
    use super::imap::testing::MockTransport;
    use super::imap::{ImapClient, MailboxInfo};
    use super::store::{Mail, MailStore, SyncState};
    use super::{
        authenticate_connection, dispatch_notification_filtered, dispatch_notification_with,
        find_account, parse_command, reconcile_mailbox, sync_new_mail, usage_text, Command,
    };
    use crate::gmail::dedup::Deduplicator;
    use std::time::{Duration, Instant};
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
        assert_eq!(parse_command(&[]), Ok(Command::Daemon { debug: false }));
        assert_eq!(
            parse_command(&["daemon".to_string()]),
            Ok(Command::Daemon { debug: false })
        );
        assert_eq!(
            parse_command(&["view".to_string()]),
            Ok(Command::View {
                account: None,
                mail_id: None,
                debug: false
            })
        );
        assert_eq!(
            parse_command(&["view".to_string(), "PushkaFlow".to_string()]),
            Ok(Command::View {
                account: Some("PushkaFlow".to_string()),
                mail_id: None,
                debug: false
            })
        );
        assert_eq!(
            parse_command(&[
                "view".to_string(),
                "PushkaFlow".to_string(),
                "--mail-id".to_string(),
                "42-107".to_string(),
            ]),
            Ok(Command::View {
                account: Some("PushkaFlow".to_string()),
                mail_id: Some("42-107".to_string()),
                debug: false
            })
        );
        assert_eq!(
            parse_command(&[
                "view".to_string(),
                "--mail-id=42-108".to_string(),
            ]),
            Ok(Command::View {
                account: None,
                mail_id: Some("42-108".to_string()),
                debug: false
            })
        );
        assert!(parse_command(&["daemon".to_string(), "--mail-id".to_string(), "42-1".to_string()]).is_err());
        assert_eq!(
            parse_command(&["accounts".to_string()]),
            Ok(Command::Accounts)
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
    fn cli_accepts_debug_flag_before_or_after_command() {
        assert_eq!(
            parse_command(&["-d".to_string(), "daemon".to_string()]),
            Ok(Command::Daemon { debug: true })
        );
        assert_eq!(
            parse_command(&[
                "view".to_string(),
                "email".to_string(),
                "--debug".to_string()
            ]),
            Ok(Command::View {
                account: Some("email".to_string()),
                mail_id: None,
                debug: true
            })
        );
        assert_eq!(
            parse_command(&["view".to_string(), "-d".to_string()]),
            Ok(Command::View {
                account: None,
                mail_id: None,
                debug: true
            })
        );
        let error = parse_command(&["--wat".to_string()]).expect_err("unknown option");
        assert!(error.contains("unknown option '--wat'"));
    }

    #[test]
    fn usage_documents_multi_account_app_passwords_and_debug_flag() {
        let usage = usage_text();
        assert!(usage.contains("view [account]"));
        assert!(usage.contains("-d, --debug"));
        assert!(usage.contains("Inbox, Spam"));
        assert!(usage.contains("--mail-id"));
        assert!(usage.contains("accounts"));
        assert!(usage.contains("app_password"));
        assert!(usage.contains("toast_notification"));
        assert!(usage.contains("web_url_prefix"));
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
        sync_new_mail(
            &mut client,
            &config,
            &store,
            &mut state,
            &mut |mail| {
                dispatch_notification_with(&config, mail, &mut |account, mail| {
                    notified.push((account, mail));
                });
            },
            false,
        )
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

        config.toast_notification = true;
        for mailbox in ["[Gmail]/Spam", "[GoogleMail]/Spam", "Spam", "[Gmail]/All Mail"] {
            config.mailbox = mailbox.to_string();
            let mut notified = Vec::new();
            dispatch_notification_with(&config, Mail::default(), &mut |account, _| {
                notified.push(account);
            });
            assert!(notified.is_empty(), "must not notify for {mailbox}");
        }
    }

    #[test]
    fn duplicate_kdeconnect_notification_suppresses_mail_toast() {
        let config = test_config();
        let times = Instant::now();
        let mut dedup = Deduplicator::default();
        assert!(dedup.record_kdeconnect_notification(
            Some("/modules/kdeconnect/devices/dev1/notifications/1"),
            crate::gmail::dedup::NotificationFields {
                app_name: "Gmail",
                title: "Alice",
                text: "Invoice ready\nHi, your December invoice",
                ticker: "",
            },
            false,
            times,
        ));
        let mail = Mail {
            id: "42-1".to_string(),
            subject: "Invoice ready".to_string(),
            body: "Hi, your December invoice".to_string(),
            ..Mail::default()
        };
        let mut toasted = Vec::new();
        dispatch_notification_filtered(
            &config,
            mail.clone(),
            &mut |mail| dedup.is_duplicate(mail, times + Duration::from_secs(30)),
            &mut |account, mail| toasted.push((account, mail.subject)),
        );
        assert!(toasted.is_empty(), "duplicate mail must not toast");

        dispatch_notification_filtered(
            &config,
            mail,
            &mut |mail| dedup.is_duplicate(mail, times + Duration::from_secs(601)),
            &mut |account, mail| toasted.push((account, mail.subject)),
        );
        assert_eq!(
            toasted,
            vec![("user".to_string(), "Invoice ready".to_string())]
        );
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
            false,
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
            false,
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
        assert!(written.contains("A0002 UID FETCH 105 (UID X-GM-THRID BODY.PEEK[])\r\n"));
        assert!(written.contains("A0003 UID FETCH 106 (UID X-GM-THRID BODY.PEEK[])\r\n"));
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
            false,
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
            false,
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
        sync_new_mail(
            &mut client,
            &config,
            &store,
            &mut state,
            &mut |mail| notified.push(mail),
            false,
        )
        .unwrap();
        assert_eq!(notified.len(), 1);
        assert_eq!(notified[0].subject, "IDLE mail");
        assert_eq!(store.load_mails()[0].id, "42-107");
    }
}
