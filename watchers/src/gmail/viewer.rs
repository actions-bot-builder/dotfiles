//! Slint Gmail viewer for `watchers mail view <account>`.
//!
//! The viewer starts with the daemon's cached mail as a fallback and loads
//! Gmail-style folders and category tabs live over IMAP (`Primary`,
//! `Promotions`, `Social`, `Updates`, `Forums`, and `Spam`). Gmail categories
//! are not IMAP mailboxes, so category tabs use Gmail's `X-GM-RAW` search on
//! INBOX; Spam uses Gmail's special `[Gmail]/Spam` mailbox. Mail is shown in
//! pages of ten with a Load more button.

use super::config::GmailConfig;
use super::imap::{self, ImapClient, MailboxInfo, Transport, COMMAND_TIMEOUT};
use super::store::Mail;
use super::{debug_log, MAX_FETCH_BYTES};
use slint::VecModel;
use std::cell::RefCell;
use std::collections::{HashMap, HashSet};
use std::rc::Rc;
use std::sync::mpsc::{self, Receiver, Sender};
use std::thread;
use std::time::Duration;

slint::include_modules!();

pub const PAGE_SIZE: usize = 10;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Folder {
    Primary,
    Promotions,
    Social,
    Updates,
    Forums,
    Spam,
}

pub const FOLDERS: [Folder; 6] = [
    Folder::Primary,
    Folder::Promotions,
    Folder::Social,
    Folder::Updates,
    Folder::Forums,
    Folder::Spam,
];

impl Folder {
    pub fn label(self) -> &'static str {
        match self {
            Self::Primary => "Primary",
            Self::Promotions => "Promotions",
            Self::Social => "Social",
            Self::Updates => "Updates",
            Self::Forums => "Forums",
            Self::Spam => "Spam",
        }
    }

    /// Gmail search operator for inbox category tabs. Primary is computed by
    /// subtracting the other categories and Spam is a mailbox, not a category.
    pub fn category(self) -> Option<&'static str> {
        match self {
            Self::Primary | Self::Spam => None,
            Self::Promotions => Some("promotions"),
            Self::Social => Some("social"),
            Self::Updates => Some("updates"),
            Self::Forums => Some("forums"),
        }
    }

    pub fn index(self) -> usize {
        FOLDERS
            .iter()
            .position(|folder| *folder == self)
            .unwrap_or(0)
    }
}

fn folder_entries() -> Vec<FolderEntry> {
    FOLDERS
        .iter()
        .map(|folder| FolderEntry {
            label: folder.label().into(),
        })
        .collect()
}

fn fallback<'a>(value: &'a str, default: &'a str) -> &'a str {
    if value.is_empty() {
        default
    } else {
        value
    }
}

fn truncate_chars(value: &str, max_chars: usize) -> String {
    if value.chars().count() <= max_chars {
        return value.to_string();
    }
    let mut truncated: String = value.chars().take(max_chars.saturating_sub(1)).collect();
    truncated.push('…');
    truncated
}

pub fn mail_entry(mail: &Mail) -> MailEntry {
    let sender = fallback(mail.from.trim(), "(unknown sender)").to_string();
    let subject = fallback(mail.subject.trim(), "(no subject)").to_string();
    let snippet = mail
        .body
        .lines()
        .map(str::trim)
        .find(|line| !line.is_empty())
        .map(|line| truncate_chars(line, 120))
        .unwrap_or_default();
    let body = if mail.body.trim().is_empty() {
        "(no text content)".to_string()
    } else {
        mail.body.trim().to_string()
    };
    MailEntry {
        subject: subject.into(),
        sender: sender.into(),
        preview: snippet.into(),
        body: body.into(),
    }
}

/// Pair of indices for the next page: `(start, end)` within `total`.
pub fn page_bounds(total: usize, loaded: usize) -> (usize, usize) {
    let start = loaded.min(total);
    let end = start.saturating_add(PAGE_SIZE).min(total);
    (start, end)
}

pub fn status_text(loaded: usize, total: usize) -> String {
    if total == 0 {
        "No messages".to_string()
    } else {
        format!("Showing {loaded} of {total} messages")
    }
}

/// Build the next page of visible rows and return the new loaded count.
fn next_page_entries(mails: &[Mail], loaded: usize) -> (Vec<MailEntry>, usize) {
    let (start, end) = page_bounds(mails.len(), loaded);
    let entries = mails[start..end].iter().map(mail_entry).collect();
    (entries, end)
}

#[derive(Debug, PartialEq, Eq)]
struct SelectedMail {
    subject: String,
    sender: String,
    body: String,
}

fn selected_mail(mails: &[Mail], index: i32) -> Option<SelectedMail> {
    let mail = usize::try_from(index)
        .ok()
        .and_then(|index| mails.get(index))?;
    let subject = fallback(mail.subject.trim(), "(no subject)").to_string();
    let sender = fallback(mail.from.trim(), "(unknown sender)").to_string();
    let body = if mail.body.trim().is_empty() {
        "(no text content)".to_string()
    } else {
        mail.body.trim().to_string()
    };
    Some(SelectedMail {
        subject,
        sender,
        body,
    })
}

fn apply_selection(window: &MailViewerWindow, mails: &[Mail], index: i32) {
    match selected_mail(mails, index) {
        Some(selected) => {
            window.set_selected_index(index);
            window.set_selected_subject(selected.subject.into());
            window.set_selected_sender(selected.sender.into());
            window.set_selected_body(selected.body.into());
        }
        None => {
            window.set_selected_index(-1);
            window.set_selected_subject("".into());
            window.set_selected_sender("".into());
            window.set_selected_body("".into());
        }
    }
}

fn select_folder<T: Transport>(
    client: &mut ImapClient<T>,
    folder: Folder,
) -> Result<MailboxInfo, String> {
    if folder != Folder::Spam {
        return client.select("INBOX");
    }
    let mut attempts = Vec::new();
    for mailbox in ["[Gmail]/Spam", "[GoogleMail]/Spam"] {
        match client.select(mailbox) {
            Ok(info) => return Ok(info),
            Err(error) => attempts.push(format!("{mailbox}: {error}")),
        }
    }
    Err(format!(
        "could not open Gmail Spam folder ({})",
        attempts.join("; ")
    ))
}

fn search_folder_uids<T: Transport>(
    client: &mut ImapClient<T>,
    folder: Folder,
) -> Result<Vec<u64>, String> {
    if folder == Folder::Spam {
        return client.search_all_uids();
    }
    if let Some(category) = folder.category() {
        return client.search_raw(&format!("in:inbox category:{category}"));
    }
    // Gmail categories are mutually exclusive inbox tabs. All inbox UIDs minus
    // the four non-primary categories is exactly what Primary displays.
    let all = client.search_all_uids()?;
    let mut excluded = HashSet::new();
    for category in ["social", "promotions", "updates", "forums"] {
        for uid in client.search_raw(&format!("in:inbox category:{category}"))? {
            excluded.insert(uid);
        }
    }
    Ok(all
        .into_iter()
        .filter(|uid| !excluded.contains(uid))
        .collect())
}

/// Fetch the newest `keep_mails` messages for a Gmail folder/category.
pub fn fetch_folder_with<T: Transport>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    folder: Folder,
) -> Result<Vec<Mail>, String> {
    let info = select_folder(client, folder)?;
    let mut uids = search_folder_uids(client, folder)?;
    let keep = config.keep_mails.max(1);
    if uids.len() > keep {
        uids.drain(..uids.len() - keep);
    }
    uids.reverse();
    let mut mails = Vec::with_capacity(uids.len());
    for uid in uids {
        let raw = client.fetch_message(uid, MAX_FETCH_BYTES)?;
        let parsed = super::mime::parse_mail(&raw, config.max_body_bytes);
        mails.push(Mail {
            id: format!("{}-{}", info.uidvalidity, uid),
            uid,
            uidvalidity: info.uidvalidity,
            subject: parsed.subject,
            from: parsed.from,
            body: parsed.body,
            received_at: 0,
            extra: Default::default(),
        });
    }
    Ok(mails)
}

fn fetch_folder_for_viewer(
    config: &GmailConfig,
    folder: Folder,
    debug: bool,
) -> Result<Vec<Mail>, String> {
    debug_log(
        debug,
        format_args!(
            "mail[{}]: connecting to {}:{} for folder {}",
            config.account,
            config.host,
            config.port,
            folder.label()
        ),
    );
    let mut client = match imap::connect_tls(&config.host, config.port, COMMAND_TIMEOUT) {
        Ok(client) => client,
        Err(error) => {
            debug_log(
                debug,
                format_args!(
                    "mail[{}]: connection failed for folder {}: {error}",
                    config.account,
                    folder.label()
                ),
            );
            return Err(error);
        }
    };
    if let Err(error) = super::authenticate_connection(&mut client, config) {
        debug_log(
            debug,
            format_args!(
                "mail[{}]: login failed for folder {}: {error}",
                config.account,
                folder.label()
            ),
        );
        return Err(error);
    }
    debug_log(
        debug,
        format_args!(
            "mail[{}]: login succeeded; loading folder {}",
            config.account,
            folder.label()
        ),
    );
    let result = fetch_folder_with(&mut client, config, folder);
    match &result {
        Ok(mails) => debug_log(
            debug,
            format_args!(
                "mail[{}]: loaded {} message(s) for folder {}",
                config.account,
                mails.len(),
                folder.label()
            ),
        ),
        Err(error) => debug_log(
            debug,
            format_args!(
                "mail[{}]: failed to load folder {}: {error}",
                config.account,
                folder.label()
            ),
        ),
    }
    result
}

struct FetchOutcome {
    generation: u64,
    folder: Folder,
    result: Result<Vec<Mail>, String>,
}

struct ViewerState {
    current_folder: Folder,
    generation: u64,
    fetched: HashMap<Folder, Vec<Mail>>,
    cache_primary: Vec<Mail>,
    visible: Vec<Mail>,
    loaded: usize,
    loading: bool,
    error: Option<String>,
}

impl ViewerState {
    fn new(cache_primary: Vec<Mail>) -> Self {
        Self {
            current_folder: Folder::Primary,
            generation: 0,
            fetched: HashMap::new(),
            cache_primary,
            visible: Vec::new(),
            loaded: 0,
            loading: false,
            error: None,
        }
    }

    fn mails_for(&self, folder: Folder) -> Vec<Mail> {
        if let Some(mails) = self.fetched.get(&folder) {
            return mails.clone();
        }
        if folder == Folder::Primary {
            return self.cache_primary.clone();
        }
        Vec::new()
    }
}

fn refresh_view(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
) {
    let (folder, mails, loading, error) = {
        let mut borrowed = state.borrow_mut();
        let folder = borrowed.current_folder;
        let mails = borrowed.mails_for(folder);
        let (_, end) = page_bounds(mails.len(), 0);
        borrowed.loaded = end;
        borrowed.visible = mails.clone();
        (folder, mails, borrowed.loading, borrowed.error.clone())
    };
    let (start, end) = page_bounds(mails.len(), 0);
    let entries: Vec<MailEntry> = mails[start..end].iter().map(mail_entry).collect();
    model.set_vec(entries);
    window.set_selected_folder_index(folder.index() as i32);
    window.set_current_folder(folder.label().into());
    window.set_total_count(mails.len() as i32);
    window.set_has_more(end < mails.len());
    window.set_loading(loading);
    window.set_load_error(error.clone().unwrap_or_default().into());
    let status = if let Some(ref error) = error {
        if mails.is_empty() {
            format!("Could not load {}: {error}", folder.label())
        } else {
            format!("Showing cached mail — {error}")
        }
    } else if loading {
        format!("Loading {}...", folder.label())
    } else {
        status_text(end, mails.len())
    };
    window.set_status_text(status.into());
    apply_selection(window, &mails, if mails.is_empty() { -1 } else { 0 });
}

fn request_folder(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    sender: &Sender<FetchOutcome>,
    config: &GmailConfig,
    folder: Folder,
    debug: bool,
) {
    let generation = {
        let mut borrowed = state.borrow_mut();
        borrowed.generation = borrowed.generation.wrapping_add(1);
        borrowed.current_folder = folder;
        borrowed.loading = true;
        borrowed.error = None;
        borrowed.generation
    };
    refresh_view(window, state, model);
    debug_log(
        debug,
        format_args!(
            "mail[{}]: viewer requested folder {} (generation {generation})",
            config.account,
            folder.label()
        ),
    );
    let sender = sender.clone();
    let account = config.account.clone();
    let config = config.clone();
    let spawned = thread::Builder::new()
        .name(format!(
            "mail-viewer-{}",
            folder.label().to_ascii_lowercase()
        ))
        .spawn(move || {
            let result = fetch_folder_for_viewer(&config, folder, debug);
            let _ = sender.send(FetchOutcome {
                generation,
                folder,
                result,
            });
        });
    if let Err(error) = spawned {
        debug_log(
            debug,
            format_args!("mail[{account}]: could not start folder loader: {error}"),
        );
        let mut borrowed = state.borrow_mut();
        if borrowed.generation == generation {
            borrowed.loading = false;
            borrowed.error = Some(format!("could not start folder loader: {error}"));
        }
        drop(borrowed);
        refresh_view(window, state, model);
    }
}

fn apply_fetch_results(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    receiver: &Receiver<FetchOutcome>,
    debug: bool,
) {
    let mut changed = false;
    while let Ok(outcome) = receiver.try_recv() {
        let mut borrowed = state.borrow_mut();
        let current = borrowed.current_folder == outcome.folder
            && borrowed.generation == outcome.generation;
        match outcome.result {
            Ok(mails) => {
                debug_log(
                    debug,
                    format_args!(
                        "viewer: loaded {} message(s) for {} (current={current})",
                        mails.len(),
                        outcome.folder.label()
                    ),
                );
                borrowed.fetched.insert(outcome.folder, mails);
                if current {
                    borrowed.loading = false;
                    borrowed.error = None;
                    changed = true;
                }
            }
            Err(error) => {
                debug_log(
                    debug,
                    format_args!(
                        "viewer: failed to load {}: {error}",
                        outcome.folder.label()
                    ),
                );
                if current {
                    borrowed.loading = false;
                    borrowed.error = Some(error);
                    changed = true;
                }
            }
        }
    }
    if changed {
        refresh_view(window, state, model);
    }
}

pub fn run(
    account: &str,
    email: &str,
    mails: &[Mail],
    config: &GmailConfig,
    debug: bool,
) -> Result<(), String> {
    debug_log(
        debug,
        format_args!(
            "mail[{account}]: starting viewer for {email} ({} cached message(s), {} folders)",
            mails.len(),
            FOLDERS.len()
        ),
    );
    let window = MailViewerWindow::new().map_err(|error| format!("mail viewer: {error}"))?;
    window.set_account(account.into());
    window.set_email(email.into());
    let folder_model = Rc::new(VecModel::from(folder_entries()));
    window.set_folders(folder_model.into());
    let model = Rc::new(VecModel::<MailEntry>::default());
    window.set_mails(model.clone().into());
    let state = Rc::new(RefCell::new(ViewerState::new(mails.to_vec())));
    let (sender, receiver) = mpsc::channel();

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    let select_sender = sender.clone();
    let select_config = config.clone();
    window.on_select_folder(move |index| {
        let Ok(index) = usize::try_from(index) else {
            return;
        };
        let Some(folder) = FOLDERS.get(index).copied() else {
            return;
        };
        if let Some(window) = weak.upgrade() {
            request_folder(
                &window,
                &state_rc,
                &model_rc,
                &select_sender,
                &select_config,
                folder,
                debug,
            );
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    window.on_select_mail(move |index| {
        if let Some(window) = weak.upgrade() {
            let mails = state_rc.borrow().visible.clone();
            apply_selection(&window, &mails, index);
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    window.on_load_more(move || {
        if let Some(window) = weak.upgrade() {
            let (entries, end, total) = {
                let mut borrowed = state_rc.borrow_mut();
                let current = borrowed.loaded.min(borrowed.visible.len());
                let (entries, end) = next_page_entries(&borrowed.visible, current);
                borrowed.loaded = end;
                (entries, end, borrowed.visible.len())
            };
            for entry in entries {
                model_rc.push(entry);
            }
            window.set_has_more(end < total);
            window.set_status_text(status_text(end, total).into());
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    let timer = slint::Timer::default();
    timer.start(
        slint::TimerMode::Repeated,
        Duration::from_millis(50),
        move || {
            if let Some(window) = weak.upgrade() {
                apply_fetch_results(&window, &state_rc, &model_rc, &receiver, debug);
            }
        },
    );

    request_folder(
        &window,
        &state,
        &model,
        &sender,
        config,
        Folder::Primary,
        debug,
    );
    let result = window.run().map_err(|error| format!("mail viewer: {error}"));
    debug_log(debug, format_args!("mail[{account}]: viewer closed"));
    drop(timer);
    result
}

#[cfg(test)]
mod tests {
    use super::{
        fetch_folder_with, folder_entries, mail_entry, next_page_entries, page_bounds,
        search_folder_uids, selected_mail, status_text, Folder, MailEntry, MailViewerWindow,
        FOLDERS, PAGE_SIZE,
    };
    use crate::gmail::config::GmailConfig;
    use crate::gmail::imap::testing::MockTransport;
    use crate::gmail::imap::ImapClient;
    use crate::gmail::store::Mail;
    use slint::ComponentHandle;

    fn mail(subject: &str, from: &str, body: &str) -> Mail {
        Mail {
            subject: subject.to_string(),
            from: from.to_string(),
            body: body.to_string(),
            ..Mail::default()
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
    fn folders_expose_gmail_tabs_and_spam() {
        assert_eq!(
            FOLDERS.map(Folder::label),
            ["Primary", "Promotions", "Social", "Updates", "Forums", "Spam"]
        );
        assert_eq!(
            FOLDERS.map(Folder::category),
            [
                None,
                Some("promotions"),
                Some("social"),
                Some("updates"),
                Some("forums"),
                None
            ]
        );
        let config = test_config();
        assert_eq!(config.mailbox, "INBOX");
        for (index, folder) in FOLDERS.iter().enumerate() {
            assert_eq!(folder.index(), index);
        }
        assert_eq!(
            folder_entries()
                .into_iter()
                .map(|entry| entry.label.to_string())
                .collect::<Vec<_>>(),
            ["Primary", "Promotions", "Social", "Updates", "Forums", "Spam"]
        );
    }

    #[test]
    fn category_search_uses_gmail_raw_query_and_keeps_latest_messages() {
        let config = GmailConfig {
            keep_mails: 2,
            ..test_config()
        };
        let first = "From: A <a@example.com>\r\nSubject: Older\r\n\r\nOlder body";
        let second = "From: B <b@example.com>\r\nSubject: Newer\r\n\r\nNewer body";
        let script = format!(
            concat!(
                "* 4 EXISTS\r\n",
                "* OK [UIDVALIDITY 7] UIDs valid\r\n",
                "* OK [UIDNEXT 20] Predicted next UID\r\n",
                "A0001 OK [READ-WRITE] SELECT completed\r\n",
                "* SEARCH 2 5 9 12\r\n",
                "A0002 OK SEARCH completed\r\n",
                "{}{}"
            ),
            fetch_response("A0003", second),
            fetch_response("A0004", first)
        );
        let transport = MockTransport::from_text(&script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        let mails = fetch_folder_with(&mut client, &config, Folder::Promotions).unwrap();
        assert_eq!(mails.len(), 2);
        assert_eq!(mails[0].subject, "Newer");
        assert_eq!(mails[0].id, "7-12");
        assert_eq!(mails[1].subject, "Older");
        assert_eq!(mails[1].id, "7-9");
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 SELECT \"INBOX\"\r\n"));
        assert!(
            commands.contains("A0002 UID SEARCH X-GM-RAW \"in:inbox category:promotions\"\r\n")
        );
        assert!(commands.contains("A0003 UID FETCH 12 (BODY.PEEK[])\r\n"));
        assert!(commands.contains("A0004 UID FETCH 9 (BODY.PEEK[])\r\n"));
    }

    #[test]
    fn primary_search_excludes_the_other_gmail_categories() {
        let script = concat!(
            "* SEARCH 1 2 3 4 5\r\n",
            "A0001 OK SEARCH completed\r\n",
            "* SEARCH 2\r\n",
            "A0002 OK SEARCH completed\r\n",
            "* SEARCH 3 5\r\n",
            "A0003 OK SEARCH completed\r\n",
            "* SEARCH\r\n",
            "A0004 OK SEARCH completed\r\n",
            "* SEARCH 4\r\n",
            "A0005 OK SEARCH completed\r\n",
        );
        let transport = MockTransport::from_text(script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        assert_eq!(
            search_folder_uids(&mut client, Folder::Primary).unwrap(),
            vec![1]
        );
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 UID SEARCH ALL\r\n"));
        for category in ["social", "promotions", "updates", "forums"] {
            assert!(commands.contains(&format!(
                "UID SEARCH X-GM-RAW \"in:inbox category:{category}\"\r\n"
            )));
        }
    }

    #[test]
    fn spam_folder_falls_back_to_googlemail_mailbox_and_searches_all() {
        let config = GmailConfig {
            keep_mails: 1,
            ..test_config()
        };
        let raw = "From: Spam <spam@example.com>\r\nSubject: Spam mail\r\n\r\nOffer";
        let script = format!(
            concat!(
                "A0001 NO [NONEXISTENT] Unknown mailbox\r\n",
                "* 2 EXISTS\r\n",
                "* OK [UIDVALIDITY 8] UIDs valid\r\n",
                "* OK [UIDNEXT 20] Predicted next UID\r\n",
                "A0002 OK [READ-WRITE] SELECT completed\r\n",
                "* SEARCH 7 8\r\n",
                "A0003 OK SEARCH completed\r\n",
                "{}"
            ),
            fetch_response("A0004", raw)
        );
        let transport = MockTransport::from_text(&script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        let mails = fetch_folder_with(&mut client, &config, Folder::Spam).unwrap();
        assert_eq!(mails.len(), 1);
        assert_eq!(mails[0].subject, "Spam mail");
        assert_eq!(mails[0].id, "8-8");
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 SELECT \"[Gmail]/Spam\"\r\n"));
        assert!(commands.contains("A0002 SELECT \"[GoogleMail]/Spam\"\r\n"));
        assert!(commands.contains("A0003 UID SEARCH ALL\r\n"));
        assert!(commands.contains("A0004 UID FETCH 8 (BODY.PEEK[])\r\n"));
    }

    #[test]
    fn mail_entry_has_fallbacks_preview_and_trimmed_body() {
        let entry = mail_entry(&mail(
            "  ",
            "",
            "\n  First line of the message\nSecond line  ",
        ));
        assert_eq!(entry.subject, "(no subject)");
        assert_eq!(entry.sender, "(unknown sender)");
        assert_eq!(entry.preview, "First line of the message");
        assert_eq!(entry.body, "First line of the message\nSecond line");

        let empty = mail_entry(&mail("Hello", "Alice <alice@example.com>", "  "));
        assert_eq!(empty.subject, "Hello");
        assert_eq!(empty.sender, "Alice <alice@example.com>");
        assert_eq!(empty.preview, "");
        assert_eq!(empty.body, "(no text content)");

        let long = "x".repeat(150);
        let truncated = mail_entry(&mail("Long", "Bob", &long));
        assert_eq!(truncated.preview.chars().count(), 120);
        assert!(truncated.preview.ends_with('…'));
    }

    #[test]
    fn paging_prefetches_ten_and_load_more_advances_in_tens() {
        assert_eq!(PAGE_SIZE, 10);
        assert_eq!(page_bounds(0, 0), (0, 0));
        assert_eq!(page_bounds(5, 0), (0, 5));
        assert_eq!(page_bounds(25, 0), (0, 10));
        assert_eq!(page_bounds(25, 10), (10, 20));
        assert_eq!(page_bounds(25, 20), (20, 25));
        assert_eq!(page_bounds(25, 25), (25, 25));
        assert_eq!(page_bounds(25, 99), (25, 25));
        assert_eq!(status_text(0, 0), "No messages");
        assert_eq!(status_text(10, 25), "Showing 10 of 25 messages");

        let mails: Vec<Mail> = (0..25)
            .map(|index| mail(&format!("Mail {index}"), "Sender", "Body"))
            .collect();
        let (first, loaded) = next_page_entries(&mails, 0);
        assert_eq!(first.len(), 10);
        assert_eq!(first[0].subject, "Mail 0");
        assert_eq!(loaded, 10);
        let (second, loaded) = next_page_entries(&mails, loaded);
        assert_eq!(second.len(), 10);
        assert_eq!(second[0].subject, "Mail 10");
        assert_eq!(loaded, 20);
        let (third, loaded) = next_page_entries(&mails, loaded);
        assert_eq!(third.len(), 5);
        assert_eq!(third[4].subject, "Mail 24");
        assert_eq!(loaded, 25);
        let (done, loaded) = next_page_entries(&mails, loaded);
        assert!(done.is_empty());
        assert_eq!(loaded, 25);
    }

    #[test]
    fn selection_is_bounds_checked_and_uses_fallbacks() {
        let mails = vec![mail("  ", "", "  "), mail("Hello", "Alice", "\n  Body  ")];
        let selected = selected_mail(&mails, 0).expect("first mail");
        assert_eq!(selected.subject, "(no subject)");
        assert_eq!(selected.sender, "(unknown sender)");
        assert_eq!(selected.body, "(no text content)");
        let selected = selected_mail(&mails, 1).expect("second mail");
        assert_eq!(selected.subject, "Hello");
        assert_eq!(selected.sender, "Alice");
        assert_eq!(selected.body, "Body");
        assert!(selected_mail(&mails, -1).is_none());
        assert!(selected_mail(&mails, 2).is_none());
        assert!(selected_mail(&mails, i32::MAX).is_none());
    }

    #[test]
    fn slint_sources_use_shared_design_token_components() {
        let viewer = include_str!("../../ui/mail_viewer.slint");
        let components = include_str!("../../../libs/common-qt-slint/ui/components.slint");
        assert!(viewer
            .contains("import { DesignTokens } from \"@common-qt-slint/DesignTokens.slint\";"));
        for component in [
            "Badge",
            "Button",
            "Caption",
            "Card",
            "Divider",
            "EmptyState",
            "ListRow",
            "PaneHeader",
            "SectionTitle",
        ] {
            assert!(
                components.contains(&format!("export component {component} ")),
                "missing shared component {component}"
            );
            assert!(
                viewer.contains(&format!("    {component},")),
                "mail viewer does not import {component}"
            );
        }
        assert!(components.contains("import { DesignTokens } from \"DesignTokens.slint\";"));
        assert!(viewer.contains("preview: mail.preview;"));
        assert!(viewer.contains("select-folder(index)"));
        assert!(viewer.contains("for folder[index] in root.folders"));
        assert!(components.contains("in property <string> preview:"));
        assert!(!viewer.contains('#'), "viewer must use design tokens");
        assert!(
            !components.contains('#'),
            "components must use design tokens"
        );
    }

    #[test]
    fn viewer_renders_selected_folder_and_empty_states_headlessly() {
        use i_slint_backend_testing::{TestingBackend, TestingBackendOptions};

        slint::platform::set_platform(Box::new(TestingBackend::new(TestingBackendOptions {
            renderer_name: Some("software".into()),
            ..Default::default()
        })))
        .expect("testing backend must be the first platform");

        let window = MailViewerWindow::new().expect("create viewer window");
        window.set_account("pushkaflow".into());
        window.set_email("pushkaflow@gmail.com".into());
        window.set_folders(std::rc::Rc::new(slint::VecModel::from(folder_entries())).into());
        window.set_selected_folder_index(0);
        window.set_current_folder("Primary".into());
        window.set_total_count(12);
        window.set_has_more(true);
        window.set_status_text("Showing 2 of 12 messages".into());
        let entries = vec![
            MailEntry {
                subject: "Invoice ready".into(),
                sender: "Alice <alice@example.com>".into(),
                preview: "First line of the message".into(),
                body: "First line of the message\nSecond line".into(),
            },
            MailEntry {
                subject: "Hello".into(),
                sender: "Bob".into(),
                preview: "Short preview".into(),
                body: "Short preview".into(),
            },
        ];
        window.set_mails(std::rc::Rc::new(slint::VecModel::from(entries)).into());
        window.set_selected_index(0);
        window.set_selected_subject("Invoice ready".into());
        window.set_selected_sender("Alice <alice@example.com>".into());
        window.set_selected_body("First line of the message\nSecond line".into());

        window.window().set_size(slint::PhysicalSize::new(960, 640));
        window.show().expect("show viewer");
        slint::platform::update_timers_and_animations();
        let selected = window
            .window()
            .take_snapshot()
            .expect("viewer did not render");
        assert_eq!(
            (selected.width(), selected.height()),
            (960, 640),
            "viewer layout size"
        );
        let selected_pixels = selected.as_bytes().as_chunks::<4>().0;
        let first = selected_pixels[0];
        assert!(selected_pixels.iter().any(|pixel| pixel[..3] != first[..3]));

        window.set_mails(std::rc::Rc::new(slint::VecModel::<MailEntry>::from(Vec::new())).into());
        window.set_selected_index(-1);
        window.set_selected_folder_index(1);
        window.set_current_folder("Promotions".into());
        window.set_total_count(0);
        window.set_has_more(false);
        window.set_status_text("No messages".into());
        window.set_selected_subject("".into());
        window.set_selected_sender("".into());
        window.set_selected_body("".into());
        slint::platform::update_timers_and_animations();
        let empty = window
            .window()
            .take_snapshot()
            .expect("empty viewer did not render");
        assert_eq!((empty.width(), empty.height()), (960, 640));
        let empty_pixels = empty.as_bytes().as_chunks::<4>().0;
        let first = empty_pixels[0];
        assert!(empty_pixels.iter().any(|pixel| pixel[..3] != first[..3]));
        assert_ne!(
            selected.as_bytes(),
            empty.as_bytes(),
            "empty state must differ from selected mail state"
        );

        window.set_loading(true);
        window.set_status_text("Loading Promotions...".into());
        slint::platform::update_timers_and_animations();
        let loading = window
            .window()
            .take_snapshot()
            .expect("loading viewer did not render");
        assert_ne!(
            empty.as_bytes(),
            loading.as_bytes(),
            "loading state must differ from empty state"
        );

        window.set_loading(false);
        window.set_load_error("IMAP search failed".into());
        slint::platform::update_timers_and_animations();
        let error = window
            .window()
            .take_snapshot()
            .expect("error viewer did not render");
        assert_ne!(
            empty.as_bytes(),
            error.as_bytes(),
            "load error state must differ from empty state"
        );
    }
}
