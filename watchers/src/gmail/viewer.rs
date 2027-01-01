//! Slint Gmail viewer for `watchers mail view <account>`.
//!
//! The viewer starts with the daemon's cached mail as a fallback, generates
//! account tabs for every account in `gmail-watcher.json`, and loads `Inbox`
//! (all non-spam mail in INBOX) and `Spam` live over IMAP. Messages are fetched
//! in batched `UID FETCH` pages of ten with on-demand Load more.

use super::calendar::{self, CalendarDate};
use super::config::GmailConfig;
use super::imap::{self, ImapClient, MailboxInfo, Transport, COMMAND_TIMEOUT};
use super::store::{Mail, MailStore};
use super::viewer_instance::{Activation, ViewerInstanceGuard};
use super::{debug_log, MAX_FETCH_BYTES};
use slint::{StyledText, VecModel};
use std::cell::RefCell;
use std::collections::{HashMap, HashSet};
use std::path::Path;
use std::rc::Rc;
use std::sync::mpsc::{self, Receiver, Sender};
use std::thread;
use std::time::{Duration, Instant};

slint::include_modules!();

pub const PAGE_SIZE: usize = 10;
const DOUBLE_ESCAPE_WINDOW: Duration = Duration::from_secs(1);
// The account's position in the JSON `accounts` array selects its stable stripe.
const ACCOUNT_ACCENT_PALETTE: [[u8; 3]; 7] = [
    [0x8c, 0xb9, 0xf2],
    [0x8f, 0xd4, 0xb4],
    [0xc5, 0xa5, 0xe8],
    [0xf0, 0xbc, 0x8c],
    [0xe8, 0x94, 0xa7],
    [0x82, 0xc9, 0xd2],
    [0xd2, 0xd0, 0x8b],
];

#[derive(Default)]
struct EscapeTracker {
    last_pressed: Option<Instant>,
}

impl EscapeTracker {
    fn register_press(&mut self, now: Instant) -> bool {
        let triggered = self.last_pressed.is_some_and(|previous| {
            now.saturating_duration_since(previous) <= DOUBLE_ESCAPE_WINDOW
        });
        if triggered {
            self.last_pressed = None;
        } else {
            self.last_pressed = Some(now);
        }
        triggered
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Folder {
    Inbox,
    Spam,
}

pub const FOLDERS: [Folder; 2] = [Folder::Inbox, Folder::Spam];

impl Folder {
    pub fn label(self) -> &'static str {
        match self {
            Self::Inbox => "Inbox",
            Self::Spam => "Spam",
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

fn account_entries(configs: &[GmailConfig]) -> Vec<AccountEntry> {
    configs
        .iter()
        .enumerate()
        .map(|(index, config)| AccountEntry {
            label: config.account.as_str().into(),
            accent: account_accent_color(index),
        })
        .collect()
}

fn account_accent_color(account_index: usize) -> slint::Color {
    let [red, green, blue] =
        ACCOUNT_ACCENT_PALETTE[account_index % ACCOUNT_ACCENT_PALETTE.len()];
    slint::Color::from_rgb_u8(red, green, blue)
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

#[derive(Clone, Debug, PartialEq, Eq)]
struct ViewerMail {
    account_index: usize,
    account: String,
    email: String,
    mail: Mail,
}

pub fn format_mail_date_utc(epoch_ms: u64) -> String {
    if epoch_ms == 0 {
        return String::new();
    }
    let days = i64::try_from((epoch_ms / 1000) / 86_400).unwrap_or(i64::MAX);
    let (year, month, day) = rust_common::time::civil_from_days(days);
    format!("{day:02}/{month:02}/{year:04}")
}

fn local_mail_datetime(epoch_ms: u64) -> Option<rust_common::time::LocalDateTime> {
    let seconds = i64::try_from(epoch_ms / 1_000).ok()?;
    rust_common::time::local_datetime(seconds)
}

fn format_mail_datetime_utc(epoch_ms: u64) -> String {
    let seconds = epoch_ms / 1_000;
    let days = i64::try_from(seconds / 86_400).unwrap_or(i64::MAX);
    let (year, month, day) = rust_common::time::civil_from_days(days);
    let time_of_day = seconds % 86_400;
    format!(
        "{day:02}/{month:02}/{year:04} {:02}:{:02}",
        time_of_day / 3_600,
        (time_of_day % 3_600) / 60
    )
}

fn format_mail_datetime(epoch_ms: u64) -> String {
    if epoch_ms == 0 {
        return String::new();
    }
    local_mail_datetime(epoch_ms)
        .map(|local| {
            format!(
                "{:02}/{:02}/{:04} {:02}:{:02}",
                local.day, local.month, local.year, local.hour, local.minute
            )
        })
        .unwrap_or_else(|| format_mail_datetime_utc(epoch_ms))
}

fn format_mail_list_date_at(epoch_ms: u64, now_epoch_ms: u64) -> String {
    if epoch_ms == 0 {
        return String::new();
    }
    let Some(received) = local_mail_datetime(epoch_ms) else {
        return format_mail_date_utc(epoch_ms);
    };
    let Some(today) = local_mail_datetime(now_epoch_ms) else {
        return format_mail_date_utc(epoch_ms);
    };
    if (received.year, received.month, received.day) == (today.year, today.month, today.day) {
        format!("{:02}:{:02}", received.hour, received.minute)
    } else {
        format!("{:02}/{:02}/{:04}", received.day, received.month, received.year)
    }
}

fn format_mail_list_date(epoch_ms: u64) -> String {
    format_mail_list_date_at(epoch_ms, rust_common::time::now_epoch_ms())
}

pub fn format_recipient(account: &str, email: &str) -> String {
    let account = account.trim();
    let email = email.trim();
    match (account.is_empty(), email.is_empty()) {
        (true, true) => String::new(),
        (false, true) => account.to_string(),
        (true, false) => email.to_string(),
        (false, false) => format!("{account} <{email}>"),
    }
}

fn is_email_local_byte(byte: u8) -> bool {
    byte.is_ascii_alphanumeric() || matches!(byte, b'.' | b'_' | b'+' | b'-' | b'%')
}

fn is_email_domain_byte(byte: u8) -> bool {
    byte.is_ascii_alphanumeric() || matches!(byte, b'.' | b'-')
}

fn is_email_boundary(ch: char) -> bool {
    ch.is_whitespace()
        || matches!(
            ch,
            '<' | '>' | '(' | ')' | '[' | ']' | ',' | ';' | ':' | '"' | '\''
        )
}

fn valid_email_local(local: &str) -> bool {
    !local.is_empty()
        && !local.starts_with('.')
        && !local.ends_with('.')
        && !local.contains("..")
        && local.bytes().all(is_email_local_byte)
}

fn valid_email_domain(domain: &str) -> bool {
    if !domain.contains('.') || !domain.bytes().all(is_email_domain_byte) {
        return false;
    }
    domain
        .split('.')
        .all(|label| !label.is_empty() && !label.starts_with('-') && !label.ends_with('-'))
}

/// Split a `From` header into plain text and clickable email address parts.
/// Returns `(text, email)` pairs where `email` is non-empty for copiable links.
pub fn parse_sender_parts(from: &str) -> Vec<(String, String)> {
    let mut parts = Vec::new();
    let mut plain_start = 0usize;
    let mut idx = 0usize;
    while let Some(rel_at) = from[idx..].find('@') {
        let at = idx + rel_at;
        let mut local_start = at;
        for (rel_pos, ch) in from[plain_start..at].char_indices().rev() {
            if is_email_boundary(ch) {
                break;
            }
            local_start = plain_start + rel_pos;
        }
        let mut domain_end = at + 1;
        for (rel_pos, ch) in from[at + 1..].char_indices() {
            if is_email_boundary(ch) {
                break;
            }
            domain_end = at + 1 + rel_pos + ch.len_utf8();
        }
        let local = &from[local_start..at];
        let domain = &from[at + 1..domain_end];
        if valid_email_local(local) && valid_email_domain(domain) {
            if local_start > plain_start {
                parts.push((from[plain_start..local_start].to_string(), String::new()));
            }
            let email = &from[local_start..domain_end];
            parts.push((email.to_string(), email.to_string()));
            plain_start = domain_end;
            idx = domain_end;
        } else {
            idx = at + 1;
        }
    }
    if plain_start < from.len() {
        parts.push((from[plain_start..].to_string(), String::new()));
    }
    if parts.is_empty() && !from.is_empty() {
        parts.push((from.to_string(), String::new()));
    }
    parts
}

fn sort_merged_mails(mails: &mut [ViewerMail]) {
    mails.sort_by(|a, b| {
        b.mail
            .received_at
            .cmp(&a.mail.received_at)
            .then_with(|| b.mail.uid.cmp(&a.mail.uid))
            .then_with(|| a.account.cmp(&b.account))
            .then_with(|| a.mail.id.cmp(&b.mail.id))
    });
}

fn format_account_errors(errors: &[(String, String)]) -> Option<String> {
    if errors.is_empty() {
        return None;
    }
    Some(
        errors
            .iter()
            .map(|(account, err)| format!("{account}: {err}"))
            .collect::<Vec<_>>()
            .join("; "),
    )
}

fn mail_event_date(mail: &Mail) -> Option<CalendarDate> {
    let rich_body = mail
        .extra
        .get("body_markdown")
        .and_then(serde_json::Value::as_str)
        .filter(|text| !text.trim().is_empty());
    calendar::find_dd_mm_yyyy(&mail.subject)
        .or_else(|| calendar::find_dd_mm_yyyy(&mail.body))
        .or_else(|| {
            rich_body.and_then(|markdown| {
                if markdown.contains('\\') {
                    calendar::find_dd_mm_yyyy(&markdown.replace('\\', ""))
                } else {
                    calendar::find_dd_mm_yyyy(markdown)
                }
            })
        })
}

fn mail_matches_query(mail: &Mail, query: &str) -> bool {
    let terms: Vec<String> = query.split_whitespace().map(str::to_lowercase).collect();
    if terms.is_empty() {
        return false;
    }
    let subject = mail.subject.to_lowercase();
    let sender = mail.from.to_lowercase();
    let body = mail.body.to_lowercase();
    let markdown = mail
        .extra
        .get("body_markdown")
        .and_then(serde_json::Value::as_str)
        .unwrap_or_default()
        .to_lowercase();
    terms.iter().all(|term| {
        subject.contains(term)
            || sender.contains(term)
            || body.contains(term)
            || markdown.contains(term)
    })
}

#[cfg(test)]
fn mail_entry(mail: &Mail) -> MailEntry {
    mail_entry_for_account(mail, 0)
}

fn mail_entry_for_account(mail: &Mail, account_index: usize) -> MailEntry {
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
        date: format_mail_list_date(mail.received_at).into(),
        accent: account_accent_color(account_index),
        has_event: mail_event_date(mail).is_some(),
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

fn search_status_text(loaded: usize, total: usize, query: &str) -> String {
    if total == 0 {
        format!("No matches for \"{query}\"")
    } else {
        format!("Showing {loaded} of {total} matches for \"{query}\"")
    }
}

/// Build the next page of visible rows and return the new loaded count.
fn next_page_entries(mails: &[ViewerMail], loaded: usize) -> (Vec<MailEntry>, usize) {
    let (start, end) = page_bounds(mails.len(), loaded);
    let entries = mails[start..end]
        .iter()
        .map(|item| mail_entry_for_account(&item.mail, item.account_index))
        .collect();
    (entries, end)
}

#[derive(Debug, PartialEq, Eq)]
struct SelectedMail {
    subject: String,
    sender: String,
    to: String,
    date: String,
    gmail_thread_id: Option<u64>,
    body: String,
    rich_body: Option<String>,
    event_date: Option<CalendarDate>,
}

fn selected_mail(mails: &[ViewerMail], index: i32) -> Option<SelectedMail> {
    let item = usize::try_from(index)
        .ok()
        .and_then(|index| mails.get(index))?;
    let mail = &item.mail;
    let subject = fallback(mail.subject.trim(), "(no subject)").to_string();
    let sender = fallback(mail.from.trim(), "(unknown sender)").to_string();
    let to = format_recipient(&item.account, &item.email);
    let date = format_mail_datetime(mail.received_at);
    let gmail_thread_id = mail
        .extra
        .get("gmail_thread_id")
        .and_then(|value| {
            value
                .as_str()
                .and_then(|value| value.parse::<u64>().ok())
                .or_else(|| value.as_u64())
        });
    let body = if mail.body.trim().is_empty() {
        "(no text content)".to_string()
    } else {
        mail.body.trim().to_string()
    };
    let rich_body = mail
        .extra
        .get("body_markdown")
        .and_then(serde_json::Value::as_str)
        .map(str::to_string)
        .filter(|text| !text.trim().is_empty());
    let event_date = mail_event_date(mail);
    Some(SelectedMail {
        subject,
        sender,
        to,
        date,
        gmail_thread_id,
        body,
        rich_body,
        event_date,
    })
}

fn plain_styled_text(body: &str) -> StyledText {
    if !body.contains('\n') {
        return StyledText::from_plain_text(body);
    }
    let mut markdown = String::with_capacity(body.len() + 16);
    for (index, line) in body.lines().enumerate() {
        if index > 0 {
            markdown.push_str("\n\n");
        }
        for character in line.trim_start().chars() {
            if character.is_ascii_punctuation() {
                markdown.push('\\');
            }
            markdown.push(character);
        }
    }
    StyledText::from_markdown(&markdown).unwrap_or_else(|_| StyledText::from_plain_text(body))
}

fn selected_styled_body(selected: &SelectedMail) -> StyledText {
    match selected.rich_body.as_deref() {
        Some(markdown) => StyledText::from_markdown(markdown)
            .unwrap_or_else(|_| plain_styled_text(&selected.body)),
        None => plain_styled_text(&selected.body),
    }
}

fn calendar_event_url_for_label(label: &str) -> Option<String> {
    calendar::find_dd_mm_yyyy(label).map(calendar::google_calendar_event_url)
}

fn gmail_message_url(prefix: &str, thread_id: Option<u64>) -> Option<String> {
    if !super::config::valid_web_url_prefix(prefix) {
        return None;
    }
    let thread_id = thread_id?;
    Some(format!("{prefix}{thread_id:x}"))
}

fn apply_selection(
    window: &MailViewerWindow,
    mails: &[ViewerMail],
    index: i32,
    configs: &[GmailConfig],
) {
    match selected_mail(mails, index) {
        Some(selected) => {
            let sender_parts = parse_sender_parts(&selected.sender);
            let primary_email = sender_parts
                .iter()
                .find(|(_, email)| !email.is_empty())
                .map(|(_, email)| email.clone())
                .unwrap_or_default();
            let part_entries: Vec<SenderPart> = sender_parts
                .into_iter()
                .map(|(text, email)| SenderPart {
                    text: text.into(),
                    email: email.into(),
                })
                .collect();
            let styled_body = selected_styled_body(&selected);
            let can_create_event = selected.event_date.is_some();
            let create_event_date = selected
                .event_date
                .map(CalendarDate::label)
                .unwrap_or_default();
            let selected_web_url = usize::try_from(index)
                .ok()
                .and_then(|index| mails.get(index))
                .and_then(|item| configs.get(item.account_index))
                .and_then(|config| {
                    gmail_message_url(&config.web_url_prefix, selected.gmail_thread_id)
                })
                .unwrap_or_default();
            window.set_selected_index(index);
            window.set_selected_subject(selected.subject.into());
            window.set_selected_sender(selected.sender.into());
            window.set_selected_sender_email(primary_email.into());
            window.set_selected_sender_parts(Rc::new(VecModel::from(part_entries)).into());
            window.set_selected_to(selected.to.into());
            window.set_selected_date(selected.date.into());
            window.set_selected_web_url(selected_web_url.into());
            window.set_selected_body(selected.body.into());
            window.set_selected_body_styled(styled_body);
            window.set_can_create_event(can_create_event);
            window.set_create_event_date(create_event_date.into());
            window.set_copied_email("".into());
        }
        None => {
            window.set_selected_index(-1);
            window.set_selected_subject("".into());
            window.set_selected_sender("".into());
            window.set_selected_sender_email("".into());
            window.set_selected_sender_parts(Rc::new(VecModel::<SenderPart>::default()).into());
            window.set_selected_to("".into());
            window.set_selected_date("".into());
            window.set_selected_web_url("".into());
            window.set_selected_body("".into());
            window.set_selected_body_styled(StyledText::from_plain_text(""));
            window.set_can_create_event(false);
            window.set_create_event_date("".into());
            window.set_copied_email("".into());
        }
    }
}

fn handle_viewer_activation(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    sender: &Sender<FetchOutcome>,
    cache_root: &Path,
    activation: Activation,
    debug: bool,
) {
    window.window().set_minimized(false);
    if let Err(error) = window.window().show() {
        eprintln!("watchers mail: could not show existing mail viewer: {error}");
    }
    window.invoke_activate_window();

    let account_index = state
        .borrow()
        .accounts
        .iter()
        .position(|config| config.account == activation.account);
    let Some(account_index) = account_index else {
        eprintln!(
            "watchers mail: existing viewer does not have configured account '{}'",
            activation.account
        );
        return;
    };
    {
        let mut borrowed = state.borrow_mut();
        borrowed.current_account_index = account_index;
        borrowed.target_mail_id = activation.mail_id;
        borrowed.selected_key = None;
    }
    window.set_all_inboxes(true);
    window.set_selected_account_index(account_index as i32);
    window.set_selected_folder_index(Folder::Inbox.index() as i32);
    window.set_current_folder(Folder::Inbox.label().into());
    request_view(
        window,
        state,
        model,
        sender,
        ViewTarget {
            all_inboxes: true,
            account_index,
            folder: Folder::Inbox,
        },
        cache_root,
        debug,
    );
}

fn select_folder_with_name<T: Transport>(
    client: &mut ImapClient<T>,
    folder: Folder,
) -> Result<(String, MailboxInfo), String> {
    if folder == Folder::Inbox {
        return Ok(("INBOX".to_string(), client.select("INBOX")?));
    }
    let mut attempts = Vec::new();
    for mailbox in ["[Gmail]/Spam", "[GoogleMail]/Spam"] {
        match client.select(mailbox) {
            Ok(info) => return Ok((mailbox.to_string(), info)),
            Err(error) => attempts.push(format!("{mailbox}: {error}")),
        }
    }
    Err(format!(
        "could not open Gmail Spam folder ({})",
        attempts.join("; ")
    ))
}

fn select_all_mail_with_name<T: Transport>(
    client: &mut ImapClient<T>,
) -> Result<(String, MailboxInfo), String> {
    if let Ok(Some(mailbox)) = client.find_special_mailbox("\\All") {
        if let Ok(info) = client.select(&mailbox) {
            return Ok((mailbox, info));
        }
    }
    let mut attempts = Vec::new();
    for mailbox in [
        "[Gmail]/All Mail",
        "[GoogleMail]/All Mail",
        "[Gmail]/Todos",
        "[GoogleMail]/Todos",
        "INBOX",
    ] {
        match client.select(mailbox) {
            Ok(info) => return Ok((mailbox.to_string(), info)),
            Err(error) => attempts.push(format!("{mailbox}: {error}")),
        }
    }
    Err(format!(
        "could not open Gmail All Mail folder ({})",
        attempts.join("; ")
    ))
}

fn search_folder_uids<T: Transport>(
    client: &mut ImapClient<T>,
    _folder: Folder,
) -> Result<Vec<u64>, String> {
    // Gmail's INBOX already contains all non-spam categories and excludes Spam.
    client.search_all_uids()
}

fn fetch_uids_with<T: Transport>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    uidvalidity: u64,
    uids: &[u64],
) -> Result<Vec<Mail>, String> {
    if uids.is_empty() {
        return Ok(Vec::new());
    }
    let mut fetched_by_uid: HashMap<u64, imap::FetchedMessage> = client
        .fetch_messages(uids, MAX_FETCH_BYTES)?
        .into_iter()
        .map(|message| (message.uid, message))
        .collect();
    let mut mails = Vec::with_capacity(uids.len());
    for &uid in uids {
        let Some(fetched) = fetched_by_uid.remove(&uid) else {
            continue;
        };
        let parsed = super::mime::parse_mail(&fetched.raw, config.max_body_bytes);
        drop(fetched.raw);
        let mut extra = std::collections::BTreeMap::new();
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
        mails.push(Mail {
            id: format!("{uidvalidity}-{uid}"),
            uid,
            uidvalidity,
            subject: parsed.subject,
            from: parsed.from,
            body: parsed.body,
            received_at: parsed.date_ms.unwrap_or(0),
            extra,
        });
    }
    client.shrink_buffer();
    Ok(mails)
}

/// Fetch the newest page (expanding if `target_mail_id` is older) and return
/// `(mails, uidvalidity, remaining_uids)` so Load more fetches lazily.
#[cfg(test)]
pub fn fetch_folder_page_with<T: Transport>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    folder: Folder,
    page_size: usize,
    target_mail_id: Option<&str>,
) -> Result<(Vec<Mail>, u64, Vec<u64>), String> {
    let (_, mails, uidvalidity, remaining) =
        fetch_folder_page_with_mailbox(client, config, folder, page_size, target_mail_id)?;
    Ok((mails, uidvalidity, remaining))
}

fn fetch_folder_page_with_mailbox<T: Transport>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    folder: Folder,
    page_size: usize,
    target_mail_id: Option<&str>,
) -> Result<(String, Vec<Mail>, u64, Vec<u64>), String> {
    let (mailbox, info) = select_folder_with_name(client, folder)?;
    let mut uids = search_folder_uids(client, folder)?;
    let keep = config.keep_mails.max(1);
    if uids.len() > keep {
        uids.drain(..uids.len() - keep);
    }
    uids.reverse();

    let target_uid = target_mail_id.and_then(|id| {
        let prefix = format!("{}-", info.uidvalidity);
        id.strip_prefix(&prefix)?.parse::<u64>().ok()
    });
    let mut initial_count = page_size.max(1).min(uids.len());
    if let Some(uid) = target_uid {
        if let Some(pos) = uids.iter().position(|&item| item == uid) {
            if pos >= initial_count {
                initial_count = pos + 1;
            }
        }
    }
    let remaining = uids.split_off(initial_count);
    let mails = fetch_uids_with(client, config, info.uidvalidity, &uids)?;
    Ok((mailbox, mails, info.uidvalidity, remaining))
}

const SEARCH_SCAN_BATCH: usize = 20;

/// Search Gmail's All Mail folder using case-insensitive substring matching.
/// Gmail serves IMAP SEARCH from its whole-word index (including `TEXT` and
/// `BODY`), so a partial query like "orb" would never match "orbital". Scan
/// newest messages first, keep the first page of matches and return the
/// remaining matching UIDs for Load more.
pub fn fetch_search_page_with<T: Transport>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    query: &str,
    page_size: usize,
) -> Result<(String, Vec<Mail>, u64, Vec<u64>), String> {
    let (mailbox, info) = select_all_mail_with_name(client)?;
    let all_uids = client.search_all_uids()?;
    let page_size = page_size.max(1);
    let mut matching_uids = Vec::new();
    let mut page_mails = Vec::new();
    for batch in all_uids.rchunks(SEARCH_SCAN_BATCH) {
        let batch: Vec<u64> = batch.iter().rev().copied().collect();
        let mails = fetch_uids_with(client, config, info.uidvalidity, &batch)?;
        for mail in mails {
            if !mail_matches_query(&mail, query) {
                continue;
            }
            matching_uids.push(mail.uid);
            if page_mails.len() < page_size {
                page_mails.push(mail);
            }
        }
    }
    let remaining = matching_uids.into_iter().skip(page_mails.len()).collect();
    Ok((mailbox, page_mails, info.uidvalidity, remaining))
}

/// Fetch the newest `keep_mails` messages for a Gmail folder.
#[cfg(test)]
pub fn fetch_folder_with<T: Transport>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    folder: Folder,
) -> Result<Vec<Mail>, String> {
    let (mails, _, _) = fetch_folder_page_with(client, config, folder, config.keep_mails.max(1), None)?;
    Ok(mails)
}

fn connect_and_login(
    config: &GmailConfig,
    label: &str,
    debug: bool,
) -> Result<ImapClient<imap::TlsTransport>, String> {
    debug_log(
        debug,
        format_args!(
            "mail[{}]: connecting to {}:{} for {label}",
            config.account, config.host, config.port
        ),
    );
    let mut client = match imap::connect_tls(&config.host, config.port, COMMAND_TIMEOUT) {
        Ok(client) => client,
        Err(error) => {
            debug_log(
                debug,
                format_args!(
                    "mail[{}]: connection failed for {label}: {error}",
                    config.account
                ),
            );
            return Err(error);
        }
    };
    if let Err(error) = super::authenticate_connection(&mut client, config) {
        debug_log(
            debug,
            format_args!("mail[{}]: login failed for {label}: {error}", config.account),
        );
        return Err(error);
    }
    debug_log(
        debug,
        format_args!("mail[{}]: login succeeded; loading {label}", config.account),
    );
    Ok(client)
}

fn fetch_folder_for_viewer(
    config: &GmailConfig,
    folder: Folder,
    target_mail_id: Option<&str>,
    debug: bool,
) -> Result<(String, Vec<Mail>, u64, Vec<u64>), String> {
    let mut client = connect_and_login(config, folder.label(), debug)?;
    let result =
        fetch_folder_page_with_mailbox(&mut client, config, folder, PAGE_SIZE, target_mail_id);
    crate::trim_process_heap();
    match &result {
        Ok((_, mails, _, remaining)) => debug_log(
            debug,
            format_args!(
                "mail[{}]: loaded {} message(s) ({} remaining) for folder {}",
                config.account,
                mails.len(),
                remaining.len(),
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

fn fetch_search_for_viewer(
    config: &GmailConfig,
    query: &str,
    debug: bool,
) -> Result<(String, Vec<Mail>, u64, Vec<u64>), String> {
    let query = query.trim();
    if query.is_empty() {
        return Ok((String::new(), Vec::new(), 0, Vec::new()));
    }
    let mut client = connect_and_login(config, "search", debug)?;
    let result = fetch_search_page_with(&mut client, config, query, PAGE_SIZE);
    crate::trim_process_heap();
    match &result {
        Ok((mailbox, mails, _, remaining)) => debug_log(
            debug,
            format_args!(
                "mail[{}]: search matched {} message(s) ({} remaining) in {mailbox}",
                config.account,
                mails.len(),
                remaining.len()
            ),
        ),
        Err(error) => debug_log(
            debug,
            format_args!("mail[{}]: search failed: {error}", config.account),
        ),
    }
    result
}

fn fetch_more_for_viewer(
    config: &GmailConfig,
    mailbox: &str,
    uidvalidity: u64,
    uids: &[u64],
    debug: bool,
) -> Result<Vec<Mail>, String> {
    let mut client = connect_and_login(config, mailbox, debug)?;
    let _ = client.select(mailbox)?;
    let result = fetch_uids_with(&mut client, config, uidvalidity, uids);
    crate::trim_process_heap();
    result
}

struct FetchedFolder {
    mailbox: String,
    mails: Vec<Mail>,
    uidvalidity: u64,
    remaining_uids: Vec<u64>,
}

enum FetchOutcome {
    Folder {
        generation: u64,
        account_index: usize,
        folder: Folder,
        result: Result<(String, Vec<Mail>, u64, Vec<u64>), String>,
    },
    Search {
        generation: u64,
        account_index: usize,
        query: String,
        result: Result<(String, Vec<Mail>, u64, Vec<u64>), String>,
    },
    More {
        generation: u64,
        account_index: usize,
        folder: Folder,
        is_search: bool,
        query: String,
        fetched_count: usize,
        result: Result<Vec<Mail>, String>,
    },
}

struct ViewerState {
    accounts: Vec<GmailConfig>,
    current_account_index: usize,
    current_folder: Folder,
    all_inboxes: bool,
    search_query: String,
    search_results: HashMap<usize, FetchedFolder>,
    generation: u64,
    fetched: HashMap<(usize, Folder), FetchedFolder>,
    cache_primary: HashMap<usize, Vec<Mail>>,
    visible: Vec<ViewerMail>,
    loaded: usize,
    desired_loaded: Option<usize>,
    selected_key: Option<(usize, String)>,
    loading: bool,
    loading_more: bool,
    pending_accounts: HashSet<usize>,
    account_errors: Vec<(String, String)>,
    error: Option<String>,
    target_mail_id: Option<String>,
}

impl ViewerState {
    fn new(
        accounts: Vec<GmailConfig>,
        initial_account_index: usize,
        target_mail_id: Option<String>,
    ) -> Self {
        Self {
            accounts,
            current_account_index: initial_account_index,
            current_folder: Folder::Inbox,
            all_inboxes: true,
            search_query: String::new(),
            search_results: HashMap::new(),
            generation: 0,
            fetched: HashMap::new(),
            cache_primary: HashMap::new(),
            visible: Vec::new(),
            loaded: 0,
            desired_loaded: None,
            selected_key: None,
            loading: false,
            loading_more: false,
            pending_accounts: HashSet::new(),
            account_errors: Vec::new(),
            error: None,
            target_mail_id,
        }
    }

    fn cache_for(&mut self, account_index: usize, cache_root: &Path) -> Vec<Mail> {
        if let Some(mails) = self.cache_primary.get(&account_index) {
            return mails.clone();
        }
        let mails = self
            .accounts
            .get(account_index)
            .map(|config| MailStore::for_account(cache_root, &config.account).load_mails())
            .unwrap_or_default();
        self.cache_primary.insert(account_index, mails.clone());
        mails
    }

    fn has_fetched_current_folder(&self) -> bool {
        if self.all_inboxes {
            !self.accounts.is_empty()
                && (0..self.accounts.len())
                    .all(|index| self.fetched.contains_key(&(index, self.current_folder)))
        } else {
            self.fetched
                .contains_key(&(self.current_account_index, self.current_folder))
        }
    }

    fn remaining_count(&self) -> usize {
        if !self.search_query.is_empty() {
            if self.all_inboxes {
                return (0..self.accounts.len())
                    .filter_map(|index| self.search_results.get(&index))
                    .map(|entry| entry.remaining_uids.len())
                    .sum();
            }
            return self
                .search_results
                .get(&self.current_account_index)
                .map(|entry| entry.remaining_uids.len())
                .unwrap_or(0);
        }
        if self.all_inboxes {
            (0..self.accounts.len())
                .filter_map(|index| self.fetched.get(&(index, self.current_folder)))
                .map(|entry| entry.remaining_uids.len())
                .sum()
        } else {
            self.fetched
                .get(&(self.current_account_index, self.current_folder))
                .map(|entry| entry.remaining_uids.len())
                .unwrap_or(0)
        }
    }

    fn merged_mails(&mut self, cache_root: &Path) -> (Vec<ViewerMail>, bool) {
        if !self.search_query.is_empty() {
            if !self.all_inboxes {
                let account_index = self.current_account_index;
                let (account, email) = self
                    .accounts
                    .get(account_index)
                    .map(|config| (config.account.clone(), config.email.clone()))
                    .unwrap_or_default();
                if let Some(entry) = self.search_results.get(&account_index) {
                    let mails = entry
                        .mails
                        .iter()
                        .cloned()
                        .map(|mail| ViewerMail {
                            account_index,
                            account: account.clone(),
                            email: email.clone(),
                            mail,
                        })
                        .collect();
                    return (mails, true);
                }
                return (Vec::new(), false);
            }

            let mut merged = Vec::new();
            let mut any_fetched = false;
            let account_count = self.accounts.len();
            for account_index in 0..account_count {
                let account = self.accounts[account_index].account.clone();
                let email = self.accounts[account_index].email.clone();
                if let Some(entry) = self.search_results.get(&account_index) {
                    any_fetched = true;
                    merged.extend(entry.mails.iter().cloned().map(|mail| ViewerMail {
                        account_index,
                        account: account.clone(),
                        email: email.clone(),
                        mail,
                    }));
                }
            }
            sort_merged_mails(&mut merged);
            return (merged, any_fetched);
        }

        let folder = self.current_folder;
        if !self.all_inboxes {
            let account_index = self.current_account_index;
            let (account, email) = self
                .accounts
                .get(account_index)
                .map(|config| (config.account.clone(), config.email.clone()))
                .unwrap_or_default();
            if let Some(entry) = self.fetched.get(&(account_index, folder)) {
                let mails = entry
                    .mails
                    .iter()
                    .cloned()
                    .map(|mail| ViewerMail {
                        account_index,
                        account: account.clone(),
                        email: email.clone(),
                        mail,
                    })
                    .collect();
                return (mails, true);
            }
            if folder == Folder::Inbox {
                let mails = self
                    .cache_for(account_index, cache_root)
                    .into_iter()
                    .map(|mail| ViewerMail {
                        account_index,
                        account: account.clone(),
                        email: email.clone(),
                        mail,
                    })
                    .collect();
                return (mails, false);
            }
            return (Vec::new(), false);
        }

        let mut merged = Vec::new();
        let mut any_fetched = false;
        let account_count = self.accounts.len();
        for account_index in 0..account_count {
            let account = self.accounts[account_index].account.clone();
            let email = self.accounts[account_index].email.clone();
            if let Some(entry) = self.fetched.get(&(account_index, folder)) {
                any_fetched = true;
                merged.extend(entry.mails.iter().cloned().map(|mail| ViewerMail {
                    account_index,
                    account: account.clone(),
                    email: email.clone(),
                    mail,
                }));
            } else if folder == Folder::Inbox {
                merged.extend(
                    self.cache_for(account_index, cache_root)
                        .into_iter()
                        .map(|mail| ViewerMail {
                            account_index,
                            account: account.clone(),
                            email: email.clone(),
                            mail,
                        }),
                );
            }
        }
        sort_merged_mails(&mut merged);
        (merged, any_fetched)
    }
}

fn initial_selection_and_end(
    mails: &[ViewerMail],
    target_mail_id: Option<&str>,
    selected_key: Option<&(usize, String)>,
    desired_loaded: Option<usize>,
) -> (i32, usize, bool) {
    let (_, default_end) = page_bounds(mails.len(), 0);
    let mut end = desired_loaded.unwrap_or(default_end).min(mails.len());
    if end == 0 && !mails.is_empty() {
        end = default_end;
    }
    if let Some(target_id) = target_mail_id {
        if let Some(pos) = mails.iter().position(|item| item.mail.id == target_id) {
            return (pos as i32, end.max(pos + 1).min(mails.len()), true);
        }
    }
    if let Some((acc_idx, mail_id)) = selected_key {
        if let Some(pos) = mails
            .iter()
            .position(|item| item.account_index == *acc_idx && item.mail.id == *mail_id)
        {
            if pos < end {
                return (pos as i32, end, false);
            }
        }
    }
    (if mails.is_empty() { -1 } else { 0 }, end, false)
}

fn refresh_view(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    cache_root: &Path,
) {
    let (
        all_inboxes,
        account_index,
        account,
        email,
        folder,
        search_query,
        mails,
        end,
        total,
        selected_idx,
        loading,
        loading_more,
        error,
    ) = {
        let mut borrowed = state.borrow_mut();
        let all_inboxes = borrowed.all_inboxes;
        let account_index = borrowed.current_account_index;
        let folder = borrowed.current_folder;
        let search_query = borrowed.search_query.clone();
        let (account, email) = if all_inboxes {
            let count = borrowed.accounts.len();
            (
                "All inboxes".to_string(),
                format!("{count} account{}", if count == 1 { "" } else { "s" }),
            )
        } else {
            borrowed
                .accounts
                .get(account_index)
                .map(|config| (config.account.clone(), config.email.clone()))
                .unwrap_or_default()
        };
        let (mails, from_fetched) = borrowed.merged_mails(cache_root);
        let (selected_idx, end, matched_target) = initial_selection_and_end(
            &mails,
            borrowed.target_mail_id.as_deref(),
            borrowed.selected_key.as_ref(),
            borrowed.desired_loaded,
        );
        if from_fetched
            && borrowed.target_mail_id.is_some()
            && (matched_target || borrowed.has_fetched_current_folder())
        {
            borrowed.target_mail_id = None;
        }
        borrowed.selected_key = usize::try_from(selected_idx)
            .ok()
            .and_then(|idx| mails.get(idx))
            .map(|item| (item.account_index, item.mail.id.clone()));
        let remaining = borrowed.remaining_count();
        let total = mails.len() + remaining;
        borrowed.loaded = end;
        borrowed.visible = mails.clone();
        (
            all_inboxes,
            account_index,
            account,
            email,
            folder,
            search_query,
            mails,
            end,
            total,
            selected_idx,
            borrowed.loading,
            borrowed.loading_more,
            borrowed.error.clone(),
        )
    };
    let is_search = !search_query.is_empty();
    let entries: Vec<MailEntry> = mails[..end]
        .iter()
        .map(|item| mail_entry_for_account(&item.mail, item.account_index))
        .collect();
    model.set_vec(entries);
    window.set_all_inboxes(all_inboxes);
    window.set_account(account.into());
    window.set_email(email.into());
    window.set_selected_account_index(if all_inboxes {
        -1
    } else {
        account_index as i32
    });
    window.set_selected_folder_index(if is_search {
        -1
    } else {
        folder.index() as i32
    });
    window.set_current_folder(folder.label().into());
    window.set_search_active(is_search);
    window.set_active_search_query(search_query.as_str().into());
    window.set_total_count(total as i32);
    window.set_has_more(end < total);
    window.set_loading(loading || loading_more);
    window.set_load_error(error.clone().unwrap_or_default().into());
    let status = if let Some(ref error) = error {
        if is_search {
            if mails.is_empty() {
                format!("Search failed: {error}")
            } else {
                format!("Showing {end} of {total} matches — {error}")
            }
        } else if mails.is_empty() {
            format!("Could not load {}: {error}", folder.label())
        } else {
            format!("Showing cached mail — {error}")
        }
    } else if loading {
        if is_search {
            if all_inboxes {
                format!("Searching all accounts for \"{search_query}\"...")
            } else {
                format!("Searching for \"{search_query}\"...")
            }
        } else if all_inboxes {
            "Loading All inboxes...".to_string()
        } else {
            format!("Loading {}...", folder.label())
        }
    } else if loading_more {
        "Loading more...".to_string()
    } else if is_search {
        search_status_text(end, total, &search_query)
    } else {
        status_text(end, total)
    };
    window.set_status_text(status.into());
    apply_selection(window, &mails, selected_idx, &state.borrow().accounts);
}

#[derive(Clone, Copy)]
struct ViewTarget {
    all_inboxes: bool,
    account_index: usize,
    folder: Folder,
}

fn request_view(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    sender: &Sender<FetchOutcome>,
    target: ViewTarget,
    cache_root: &Path,
    debug: bool,
) {
    let ViewTarget {
        all_inboxes,
        account_index,
        folder,
    } = target;
    let (generation, targets, target_mail_id, target_account_index) = {
        let mut borrowed = state.borrow_mut();
        let targets: Vec<(usize, GmailConfig)> = if all_inboxes {
            borrowed
                .accounts
                .iter()
                .cloned()
                .enumerate()
                .collect()
        } else {
            let Some(config) = borrowed.accounts.get(account_index).cloned() else {
                return;
            };
            vec![(account_index, config)]
        };
        borrowed.generation = borrowed.generation.wrapping_add(1);
        borrowed.all_inboxes = all_inboxes;
        if !all_inboxes {
            borrowed.current_account_index = account_index;
        }
        borrowed.current_folder = folder;
        borrowed.search_query.clear();
        borrowed.search_results.clear();
        borrowed.loading = !targets.is_empty();
        borrowed.loading_more = false;
        borrowed.desired_loaded = None;
        borrowed.selected_key = None;
        borrowed.pending_accounts = targets.iter().map(|(idx, _)| *idx).collect();
        borrowed.account_errors.clear();
        borrowed.error = None;
        let target = borrowed.target_mail_id.clone();
        (borrowed.generation, targets, target, borrowed.current_account_index)
    };
    window.set_search_text("".into());
    refresh_view(window, state, model, cache_root);
    let mut spawn_failed = false;
    for (idx, config) in targets {
        debug_log(
            debug,
            format_args!(
                "mail[{}]: viewer requested folder {} (generation {generation}, all_inboxes={all_inboxes})",
                config.account,
                folder.label()
            ),
        );
        let sender = sender.clone();
        let account = config.account.clone();
        let target_mail_id = if all_inboxes && idx != target_account_index {
            None
        } else {
            target_mail_id.clone()
        };
        let spawned = thread::Builder::new()
            .name(format!(
                "mail-viewer-{}",
                folder.label().to_ascii_lowercase()
            ))
            .spawn(move || {
                let result = fetch_folder_for_viewer(
                    &config,
                    folder,
                    target_mail_id.as_deref(),
                    debug,
                );
                let _ = sender.send(FetchOutcome::Folder {
                    generation,
                    account_index: idx,
                    folder,
                    result,
                });
            });
        if let Err(error) = spawned {
            spawn_failed = true;
            debug_log(
                debug,
                format_args!("mail[{account}]: could not start folder loader: {error}"),
            );
            let mut borrowed = state.borrow_mut();
            if borrowed.generation == generation {
                borrowed.pending_accounts.remove(&idx);
                borrowed.account_errors.push((
                    account,
                    format!("could not start folder loader: {error}"),
                ));
                borrowed.loading = !borrowed.pending_accounts.is_empty();
                borrowed.error = format_account_errors(&borrowed.account_errors);
            }
        }
    }
    if spawn_failed {
        refresh_view(window, state, model, cache_root);
    }
}

fn clear_search(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    sender: &Sender<FetchOutcome>,
    cache_root: &Path,
    debug: bool,
) {
    let (all_inboxes, account_index, folder, has_folder) = {
        let mut borrowed = state.borrow_mut();
        borrowed.generation = borrowed.generation.wrapping_add(1);
        borrowed.search_query.clear();
        borrowed.search_results.clear();
        borrowed.loading = false;
        borrowed.loading_more = false;
        borrowed.pending_accounts.clear();
        borrowed.account_errors.clear();
        borrowed.error = None;
        borrowed.desired_loaded = None;
        borrowed.selected_key = None;
        borrowed.target_mail_id = None;
        (
            borrowed.all_inboxes,
            borrowed.current_account_index,
            borrowed.current_folder,
            borrowed.has_fetched_current_folder(),
        )
    };
    window.set_search_text("".into());
    if has_folder {
        refresh_view(window, state, model, cache_root);
    } else {
        request_view(
            window,
            state,
            model,
            sender,
            ViewTarget {
                all_inboxes,
                account_index,
                folder,
            },
            cache_root,
            debug,
        );
    }
}

fn request_search(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    sender: &Sender<FetchOutcome>,
    raw_query: &str,
    cache_root: &Path,
    debug: bool,
) {
    let query = raw_query.trim().to_string();
    if query.is_empty() {
        let was_searching = !state.borrow().search_query.is_empty();
        if was_searching {
            clear_search(window, state, model, sender, cache_root, debug);
        }
        return;
    }
    let (generation, all_inboxes, targets) = {
        let mut borrowed = state.borrow_mut();
        let all_inboxes = borrowed.all_inboxes;
        let targets: Vec<(usize, GmailConfig)> = if all_inboxes {
            borrowed.accounts.iter().cloned().enumerate().collect()
        } else {
            let Some(config) = borrowed.accounts.get(borrowed.current_account_index).cloned() else {
                return;
            };
            vec![(borrowed.current_account_index, config)]
        };
        borrowed.generation = borrowed.generation.wrapping_add(1);
        borrowed.search_query = query.clone();
        borrowed.search_results.clear();
        borrowed.loading = !targets.is_empty();
        borrowed.loading_more = false;
        borrowed.desired_loaded = None;
        borrowed.selected_key = None;
        borrowed.target_mail_id = None;
        borrowed.pending_accounts = targets.iter().map(|(idx, _)| *idx).collect();
        borrowed.account_errors.clear();
        borrowed.error = None;
        (borrowed.generation, all_inboxes, targets)
    };
    window.set_search_text(query.as_str().into());
    refresh_view(window, state, model, cache_root);
    let mut spawn_failed = false;
    for (idx, config) in targets {
        debug_log(
            debug,
            format_args!(
                "mail[{}]: viewer requested search (generation {generation}, all_inboxes={all_inboxes})",
                config.account
            ),
        );
        let sender = sender.clone();
        let account = config.account.clone();
        let query_owned = query.clone();
        let spawned = thread::Builder::new()
            .name("mail-viewer-search".to_string())
            .spawn(move || {
                let result = fetch_search_for_viewer(&config, &query_owned, debug);
                let _ = sender.send(FetchOutcome::Search {
                    generation,
                    account_index: idx,
                    query: query_owned,
                    result,
                });
            });
        if let Err(error) = spawned {
            spawn_failed = true;
            debug_log(
                debug,
                format_args!("mail[{account}]: could not start search loader: {error}"),
            );
            let mut borrowed = state.borrow_mut();
            if borrowed.generation == generation {
                borrowed.pending_accounts.remove(&idx);
                borrowed
                    .account_errors
                    .push((account, format!("could not start search loader: {error}")));
                borrowed.loading = !borrowed.pending_accounts.is_empty();
                borrowed.error = format_account_errors(&borrowed.account_errors);
            }
        }
    }
    if spawn_failed {
        refresh_view(window, state, model, cache_root);
    }
}

fn request_more(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    sender: &Sender<FetchOutcome>,
    debug: bool,
) {
    let (generation, folder, is_search, query, batches) = {
        let mut borrowed = state.borrow_mut();
        if borrowed.loading || borrowed.loading_more {
            return;
        }
        let folder = borrowed.current_folder;
        let is_search = !borrowed.search_query.is_empty();
        let query = borrowed.search_query.clone();
        let indices: Vec<usize> = if borrowed.all_inboxes {
            (0..borrowed.accounts.len()).collect()
        } else {
            vec![borrowed.current_account_index]
        };
        let mut batches = Vec::new();
        for account_index in indices {
            let Some(config) = borrowed.accounts.get(account_index).cloned() else {
                continue;
            };
            let cached = if is_search {
                borrowed.search_results.get(&account_index)
            } else {
                borrowed.fetched.get(&(account_index, folder))
            };
            let Some(cached) = cached else {
                continue;
            };
            if cached.remaining_uids.is_empty() {
                continue;
            }
            let count = PAGE_SIZE.min(cached.remaining_uids.len());
            let batch = cached.remaining_uids[..count].to_vec();
            batches.push((
                account_index,
                config,
                cached.mailbox.clone(),
                cached.uidvalidity,
                batch,
            ));
        }
        if batches.is_empty() {
            return;
        }
        borrowed.loading_more = true;
        borrowed.pending_accounts = batches.iter().map(|(idx, _, _, _, _)| *idx).collect();
        borrowed.account_errors.clear();
        borrowed.error = None;
        (borrowed.generation, folder, is_search, query, batches)
    };
    window.set_loading(true);
    window.set_status_text("Loading more...".into());
    for (account_index, config, mailbox, uidvalidity, batch) in batches {
        let sender = sender.clone();
        let account = config.account.clone();
        let query_owned = query.clone();
        let fetched_count = batch.len();
        let spawned = thread::Builder::new()
            .name("mail-viewer-more".to_string())
            .spawn(move || {
                let result = fetch_more_for_viewer(&config, &mailbox, uidvalidity, &batch, debug);
                let _ = sender.send(FetchOutcome::More {
                    generation,
                    account_index,
                    folder,
                    is_search,
                    query: query_owned,
                    fetched_count,
                    result,
                });
            });
        if let Err(error) = spawned {
            let mut borrowed = state.borrow_mut();
            if borrowed.generation == generation {
                borrowed.pending_accounts.remove(&account_index);
                borrowed.account_errors.push((
                    account,
                    format!("could not start folder loader: {error}"),
                ));
                if borrowed.pending_accounts.is_empty() {
                    borrowed.loading_more = false;
                    borrowed.error = format_account_errors(&borrowed.account_errors);
                    window.set_loading(false);
                    window.set_load_error(borrowed.error.clone().unwrap_or_default().into());
                }
            }
        }
    }
}

fn apply_fetch_results(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    receiver: &Receiver<FetchOutcome>,
    cache_root: &Path,
    debug: bool,
) {
    let mut refresh = false;
    while let Ok(outcome) = receiver.try_recv() {
        match outcome {
            FetchOutcome::Folder {
                generation,
                account_index,
                folder,
                result,
            } => {
                let mut borrowed = state.borrow_mut();
                let current = borrowed.generation == generation
                    && borrowed.search_query.is_empty()
                    && borrowed.current_folder == folder
                    && (borrowed.all_inboxes || borrowed.current_account_index == account_index);
                match result {
                    Ok((mailbox, mails, uidvalidity, remaining_uids)) => {
                        debug_log(
                            debug,
                            format_args!(
                                "viewer: loaded {} message(s) ({} remaining) for {} (current={current})",
                                mails.len(),
                                remaining_uids.len(),
                                folder.label()
                            ),
                        );
                        borrowed.fetched.insert(
                            (account_index, folder),
                            FetchedFolder {
                                mailbox,
                                mails,
                                uidvalidity,
                                remaining_uids,
                            },
                        );
                        if current {
                            borrowed.pending_accounts.remove(&account_index);
                            if let Some(account_name) = borrowed
                                .accounts
                                .get(account_index)
                                .map(|config| config.account.clone())
                            {
                                borrowed
                                    .account_errors
                                    .retain(|(name, _)| name != &account_name);
                            }
                            borrowed.error = format_account_errors(&borrowed.account_errors);
                            if borrowed.pending_accounts.is_empty() {
                                borrowed.loading = false;
                                borrowed.loading_more = false;
                            }
                            refresh = true;
                        }
                    }
                    Err(error) => {
                        debug_log(
                            debug,
                            format_args!(
                                "viewer: failed to load {}: {error}",
                                folder.label()
                            ),
                        );
                        if current {
                            borrowed.pending_accounts.remove(&account_index);
                            let account_name = borrowed
                                .accounts
                                .get(account_index)
                                .map(|config| config.account.clone())
                                .unwrap_or_default();
                            borrowed
                                .account_errors
                                .retain(|(name, _)| name != &account_name);
                            borrowed.account_errors.push((account_name, error));
                            borrowed.error = format_account_errors(&borrowed.account_errors);
                            if borrowed.pending_accounts.is_empty() {
                                borrowed.loading = false;
                                borrowed.loading_more = false;
                            }
                            refresh = true;
                        }
                    }
                }
            }
            FetchOutcome::Search {
                generation,
                account_index,
                query,
                result,
            } => {
                let mut borrowed = state.borrow_mut();
                let current = borrowed.generation == generation
                    && borrowed.search_query == query
                    && (borrowed.all_inboxes || borrowed.current_account_index == account_index);
                if !current {
                    continue;
                }
                match result {
                    Ok((mailbox, mails, uidvalidity, remaining_uids)) => {
                        debug_log(
                            debug,
                            format_args!(
                                "viewer: search matched {} message(s) ({} remaining) in {mailbox}",
                                mails.len(),
                                remaining_uids.len()
                            ),
                        );
                        borrowed.search_results.insert(
                            account_index,
                            FetchedFolder {
                                mailbox,
                                mails,
                                uidvalidity,
                                remaining_uids,
                            },
                        );
                        if let Some(account_name) = borrowed
                            .accounts
                            .get(account_index)
                            .map(|config| config.account.clone())
                        {
                            borrowed
                                .account_errors
                                .retain(|(name, _)| name != &account_name);
                        }
                    }
                    Err(error) => {
                        debug_log(debug, format_args!("viewer: search failed: {error}"));
                        let account_name = borrowed
                            .accounts
                            .get(account_index)
                            .map(|config| config.account.clone())
                            .unwrap_or_default();
                        borrowed
                            .account_errors
                            .retain(|(name, _)| name != &account_name);
                        borrowed.account_errors.push((account_name, error));
                    }
                }
                borrowed.pending_accounts.remove(&account_index);
                borrowed.error = format_account_errors(&borrowed.account_errors);
                if borrowed.pending_accounts.is_empty() {
                    borrowed.loading = false;
                    borrowed.loading_more = false;
                }
                refresh = true;
            }
            FetchOutcome::More {
                generation,
                account_index,
                folder,
                is_search,
                query,
                fetched_count,
                result,
            } => {
                let mut borrowed = state.borrow_mut();
                let current = borrowed.generation == generation
                    && (borrowed.all_inboxes || borrowed.current_account_index == account_index)
                    && if is_search {
                        borrowed.search_query == query
                    } else {
                        borrowed.search_query.is_empty() && borrowed.current_folder == folder
                    };
                if !current {
                    continue;
                }
                match result {
                    Ok(new_mails) => {
                        let target = if is_search {
                            borrowed.search_results.get_mut(&account_index)
                        } else {
                            borrowed.fetched.get_mut(&(account_index, folder))
                        };
                        if let Some(cached) = target {
                            cached.mails.extend(new_mails);
                            let drain = fetched_count.min(cached.remaining_uids.len());
                            cached.remaining_uids.drain(..drain);
                        }
                        if let Some(account_name) = borrowed
                            .accounts
                            .get(account_index)
                            .map(|config| config.account.clone())
                        {
                            borrowed
                                .account_errors
                                .retain(|(name, _)| name != &account_name);
                        }
                    }
                    Err(error) => {
                        let account_name = borrowed
                            .accounts
                            .get(account_index)
                            .map(|config| config.account.clone())
                            .unwrap_or_default();
                        borrowed
                            .account_errors
                            .retain(|(name, _)| name != &account_name);
                        borrowed.account_errors.push((account_name, error));
                    }
                }
                borrowed.pending_accounts.remove(&account_index);
                if borrowed.pending_accounts.is_empty() {
                    borrowed.loading_more = false;
                    borrowed.error = format_account_errors(&borrowed.account_errors);
                    borrowed.desired_loaded = Some(borrowed.loaded.saturating_add(PAGE_SIZE));
                    refresh = true;
                }
            }
        }
    }
    if refresh {
        refresh_view(window, state, model, cache_root);
    }
}

#[derive(Debug, PartialEq, Eq)]
struct InitialView {
    all_inboxes: bool,
    account_index: usize,
    folder: Folder,
}

fn initial_view(initial_account_index: usize) -> InitialView {
    InitialView {
        all_inboxes: true,
        account_index: initial_account_index,
        folder: Folder::Inbox,
    }
}

pub fn run(
    configs: &[GmailConfig],
    initial_account_index: usize,
    target_mail_id: Option<&str>,
    cache_root: &Path,
    debug: bool,
) -> Result<(), String> {
    let initial_index = initial_account_index.min(configs.len().saturating_sub(1));
    let initial_config = configs
        .get(initial_index)
        .ok_or_else(|| "no Gmail accounts are configured".to_string())?;
    let (activation_sender, activation_receiver) = mpsc::channel();
    let activation = Activation {
        account: initial_config.account.clone(),
        mail_id: target_mail_id.map(str::to_string),
    };
    let Some(_instance_guard) =
        ViewerInstanceGuard::start_or_activate(cache_root, activation, activation_sender)?
    else {
        return Ok(());
    };
    debug_log(
        debug,
        format_args!(
            "mail[{}]: starting viewer ({} account(s), {} folders, target_mail_id={target_mail_id:?})",
            initial_config.account,
            configs.len(),
            FOLDERS.len()
        ),
    );
    let window = MailViewerWindow::new().map_err(|error| format!("mail viewer: {error}"))?;
    window.set_account(initial_config.account.as_str().into());
    window.set_email(initial_config.email.as_str().into());
    let account_model = Rc::new(VecModel::from(account_entries(configs)));
    window.set_accounts(account_model.into());
    window.set_selected_account_index(initial_index as i32);
    let folder_model = Rc::new(VecModel::from(folder_entries()));
    window.set_folders(folder_model.into());
    let model = Rc::new(VecModel::<MailEntry>::default());
    window.set_mails(model.clone().into());
    let state = Rc::new(RefCell::new(ViewerState::new(
        configs.to_vec(),
        initial_index,
        target_mail_id.map(str::to_string),
    )));
    let (sender, receiver) = mpsc::channel();
    let cache_root_owned = cache_root.to_path_buf();

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    let select_sender = sender.clone();
    let select_cache_root = cache_root_owned.clone();
    window.on_select_account(move |index| {
        let Ok(index) = usize::try_from(index) else {
            return;
        };
        let valid = index < state_rc.borrow().accounts.len();
        if !valid {
            return;
        }
        state_rc.borrow_mut().target_mail_id = None;
        if let Some(window) = weak.upgrade() {
            request_view(
                &window,
                &state_rc,
                &model_rc,
                &select_sender,
                ViewTarget {
                    all_inboxes: false,
                    account_index: index,
                    folder: Folder::Inbox,
                },
                &select_cache_root,
                debug,
            );
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    let all_sender = sender.clone();
    let all_cache_root = cache_root_owned.clone();
    window.on_select_all_inboxes(move || {
        state_rc.borrow_mut().target_mail_id = None;
        if let Some(window) = weak.upgrade() {
            request_view(
                &window,
                &state_rc,
                &model_rc,
                &all_sender,
                ViewTarget {
                    all_inboxes: true,
                    account_index: 0,
                    folder: Folder::Inbox,
                },
                &all_cache_root,
                debug,
            );
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    let select_sender = sender.clone();
    let select_cache_root = cache_root_owned.clone();
    window.on_select_folder(move |index| {
        let Ok(index) = usize::try_from(index) else {
            return;
        };
        let Some(folder) = FOLDERS.get(index).copied() else {
            return;
        };
        let (all_inboxes, account_index) = {
            let mut borrowed = state_rc.borrow_mut();
            borrowed.target_mail_id = None;
            (borrowed.all_inboxes, borrowed.current_account_index)
        };
        if let Some(window) = weak.upgrade() {
            request_view(
                &window,
                &state_rc,
                &model_rc,
                &select_sender,
                ViewTarget {
                    all_inboxes,
                    account_index,
                    folder,
                },
                &select_cache_root,
                debug,
            );
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    window.on_select_mail(move |index| {
        if let Some(window) = weak.upgrade() {
            let mails = {
                let mut borrowed = state_rc.borrow_mut();
                borrowed.target_mail_id = None;
                borrowed.selected_key = usize::try_from(index)
                    .ok()
                    .and_then(|idx| borrowed.visible.get(idx))
                    .map(|item| (item.account_index, item.mail.id.clone()));
                borrowed.visible.clone()
            };
            let configs = state_rc.borrow().accounts.clone();
            apply_selection(&window, &mails, index, &configs);
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    let search_sender = sender.clone();
    let search_cache_root = cache_root_owned.clone();
    window.on_search_submitted(move |query| {
        if let Some(window) = weak.upgrade() {
            request_search(
                &window,
                &state_rc,
                &model_rc,
                &search_sender,
                query.as_str(),
                &search_cache_root,
                debug,
            );
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    let clear_sender = sender.clone();
    let clear_cache_root = cache_root_owned.clone();
    window.on_clear_search(move || {
        if let Some(window) = weak.upgrade() {
            clear_search(
                &window,
                &state_rc,
                &model_rc,
                &clear_sender,
                &clear_cache_root,
                debug,
            );
        }
    });

    let weak = window.as_weak();
    let escape_tracker = Rc::new(RefCell::new(EscapeTracker::default()));
    window.on_escape_pressed(move || {
        if escape_tracker.borrow_mut().register_press(Instant::now()) {
            if let Some(window) = weak.upgrade() {
                let _ = window.hide();
            }
            let _ = slint::quit_event_loop();
        }
    });

    let weak = window.as_weak();
    window.on_create_event(move || {
        if let Some(window) = weak.upgrade() {
            let label = window.get_create_event_date();
            if let Some(url) = calendar_event_url_for_label(label.as_str()) {
                if let Err(error) = calendar::open_url(&url) {
                    eprintln!("watchers mail: {error}");
                }
            }
        }
    });

    window.on_open_link(move |url| {
        if let Err(error) = calendar::open_url(url.as_str()) {
            eprintln!("watchers mail: {error}");
        }
    });

    let weak = window.as_weak();
    let copy_timer = Rc::new(slint::Timer::default());
    let timer_rc = Rc::clone(&copy_timer);
    window.on_copy_email(move |email| {
        if let Some(window) = weak.upgrade() {
            window.set_copied_email(email);
            let weak_clear = window.as_weak();
            timer_rc.start(
                slint::TimerMode::SingleShot,
                Duration::from_secs(2),
                move || {
                    if let Some(window) = weak_clear.upgrade() {
                        window.set_copied_email("".into());
                    }
                },
            );
        }
    });

    let weak = window.as_weak();
    let state_rc = Rc::clone(&state);
    let model_rc = Rc::clone(&model);
    let more_sender = sender.clone();
    window.on_load_more(move || {
        if let Some(window) = weak.upgrade() {
            let (entries, end, total, need_fetch) = {
                let mut borrowed = state_rc.borrow_mut();
                if borrowed.loading || borrowed.loading_more {
                    return;
                }
                let current = borrowed.loaded.min(borrowed.visible.len());
                if current < borrowed.visible.len() {
                    let (entries, end) = next_page_entries(&borrowed.visible, current);
                    borrowed.loaded = end;
                    borrowed.desired_loaded = Some(end);
                    let total = borrowed.visible.len() + borrowed.remaining_count();
                    (entries, end, total, false)
                } else {
                    (
                        Vec::new(),
                        current,
                        borrowed.visible.len() + borrowed.remaining_count(),
                        true,
                    )
                }
            };
            if need_fetch {
                request_more(&window, &state_rc, &more_sender, debug);
                return;
            }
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
    let tick_cache_root = cache_root_owned.clone();
    let tick_sender = sender.clone();
    let timer = slint::Timer::default();
    timer.start(
        slint::TimerMode::Repeated,
        Duration::from_millis(50),
        move || {
            if let Some(window) = weak.upgrade() {
                while let Ok(activation) = activation_receiver.try_recv() {
                    handle_viewer_activation(
                        &window,
                        &state_rc,
                        &model_rc,
                        &tick_sender,
                        &tick_cache_root,
                        activation,
                        debug,
                    );
                }
                apply_fetch_results(
                    &window,
                    &state_rc,
                    &model_rc,
                    &receiver,
                    &tick_cache_root,
                    debug,
                );
            }
        },
    );

    let startup = initial_view(initial_index);
    request_view(
        &window,
        &state,
        &model,
        &sender,
        ViewTarget {
            all_inboxes: startup.all_inboxes,
            account_index: startup.account_index,
            folder: startup.folder,
        },
        &cache_root_owned,
        debug,
    );
    let result = window.run().map_err(|error| format!("mail viewer: {error}"));
    debug_log(
        debug,
        format_args!("mail[{}]: viewer closed", initial_config.account),
    );
    drop(copy_timer);
    drop(timer);
    result
}

#[cfg(test)]
mod tests {
    use super::{
        account_accent_color, account_entries, calendar_event_url_for_label,
        fetch_folder_page_with, fetch_folder_with, fetch_search_page_with, folder_entries,
        format_mail_date_utc, format_mail_datetime, format_mail_list_date_at, format_recipient,
        gmail_message_url,
        initial_selection_and_end, initial_view, mail_entry, mail_matches_query,
        next_page_entries, page_bounds, parse_sender_parts, search_folder_uids,
        search_status_text, selected_mail, selected_styled_body, sort_merged_mails, status_text,
        AccountEntry, EscapeTracker, FetchedFolder, Folder, InitialView, MailEntry,
        MailViewerWindow, SenderPart, ViewerMail, ViewerState, DOUBLE_ESCAPE_WINDOW, FOLDERS,
        PAGE_SIZE,
    };
    use crate::gmail::calendar::CalendarDate;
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

    fn viewer_mail(account_index: usize, account: &str, email: &str, mail: Mail) -> ViewerMail {
        ViewerMail {
            account_index,
            account: account.to_string(),
            email: email.to_string(),
            mail,
        }
    }

    fn utc_ms(year: i64, month: i64, day: i64, hour: u64) -> u64 {
        (rust_common::time::days_from_civil(year, month, day) as u64 * 86_400 + hour * 3600) * 1000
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
    fn folders_expose_inbox_and_spam_only() {
        assert_eq!(FOLDERS.map(Folder::label), ["Inbox", "Spam"]);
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
            ["Inbox", "Spam"]
        );
    }

    #[test]
    fn account_entries_use_account_names_without_domain() {
        let mut first = test_config();
        first.account = "alice".to_string();
        first.email = "alice@gmail.com".to_string();
        let mut second = test_config();
        second.account = "bob".to_string();
        second.email = "bob@gmail.com".to_string();
        let entries = account_entries(&[first, second]);
        assert_eq!(
            entries
                .iter()
                .map(|entry| entry.label.to_string())
                .collect::<Vec<_>>(),
            ["alice", "bob"]
        );
        assert_eq!(entries[0].accent, account_accent_color(0));
        assert_eq!(entries[1].accent, account_accent_color(1));
    }

    #[test]
    fn inbox_search_returns_all_inbox_uids_in_one_batch() {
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
                "* 1 FETCH (UID 12 BODY[] {{{}}}\r\n{}\r\n)\r\n",
                "* 2 FETCH (UID 9 BODY[] {{{}}}\r\n{}\r\n)\r\n",
                "A0003 OK FETCH completed\r\n"
            ),
            second.len(),
            second,
            first.len(),
            first
        );
        let transport = MockTransport::from_text(&script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        let mails = fetch_folder_with(&mut client, &config, Folder::Inbox).unwrap();
        assert_eq!(mails.len(), 2);
        assert_eq!(mails[0].subject, "Newer");
        assert_eq!(mails[0].id, "7-12");
        assert_eq!(mails[1].subject, "Older");
        assert_eq!(mails[1].id, "7-9");
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 SELECT \"INBOX\"\r\n"));
        assert!(commands.contains("A0002 UID SEARCH ALL\r\n"));
        assert!(!commands.contains("X-GM-RAW"));
        assert!(commands.contains("A0003 UID FETCH 12,9 (UID X-GM-THRID BODY.PEEK[])\r\n"));
    }

    #[test]
    fn inbox_search_does_not_filter_out_categories() {
        let script = concat!(
            "* SEARCH 1 2 3 4 5\r\n",
            "A0001 OK SEARCH completed\r\n",
        );
        let transport = MockTransport::from_text(script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        assert_eq!(
            search_folder_uids(&mut client, Folder::Inbox).unwrap(),
            vec![1, 2, 3, 4, 5]
        );
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 UID SEARCH ALL\r\n"));
        assert!(!commands.contains("X-GM-RAW"));
    }

    #[test]
    fn fetch_folder_page_expands_for_target_mail_and_keeps_remaining_uids() {
        let config = GmailConfig {
            keep_mails: 5,
            ..test_config()
        };
        let newest = "From: A <a@example.com>\r\nSubject: Newest\r\n\r\nBody";
        let target = "From: B <b@example.com>\r\nSubject: Target\r\n\r\nBody";
        let script = format!(
            concat!(
                "* 3 EXISTS\r\n",
                "* OK [UIDVALIDITY 7] UIDs valid\r\n",
                "* OK [UIDNEXT 20] Predicted next UID\r\n",
                "A0001 OK [READ-WRITE] SELECT completed\r\n",
                "* SEARCH 10 11 12\r\n",
                "A0002 OK SEARCH completed\r\n",
                "* 1 FETCH (UID 12 BODY[] {{{}}}\r\n{}\r\n)\r\n",
                "* 2 FETCH (UID 11 BODY[] {{{}}}\r\n{}\r\n)\r\n",
                "A0003 OK FETCH completed\r\n"
            ),
            newest.len(),
            newest,
            target.len(),
            target
        );
        let mut client = ImapClient::new(MockTransport::from_text(&script));
        let (mails, uv, remaining) =
            fetch_folder_page_with(&mut client, &config, Folder::Inbox, 1, Some("7-11")).unwrap();
        assert_eq!(uv, 7);
        assert_eq!(mails.len(), 2);
        assert_eq!(remaining, vec![10]);
        let viewer_mails: Vec<ViewerMail> = mails
            .into_iter()
            .map(|item| viewer_mail(0, "user", "user@gmail.com", item))
            .collect();
        assert_eq!(
            initial_selection_and_end(&viewer_mails, Some("7-11"), None, None),
            (1, 2, true)
        );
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
        assert!(commands.contains("A0004 UID FETCH 8 (UID X-GM-THRID BODY.PEEK[])\r\n"));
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
        assert!(!empty.has_event);
    }

    #[test]
    fn account_accent_palette_is_stable_and_cycles_after_its_last_color() {
        assert_ne!(account_accent_color(0), account_accent_color(1));
        assert_ne!(account_accent_color(1), account_accent_color(2));
        assert_eq!(account_accent_color(0), account_accent_color(7));
    }

    #[test]
    fn mail_entry_flags_possible_events_from_subject_body_and_markdown() {
        assert!(mail_entry(&mail(
            "Planning 28/12/2026",
            "Ops <ops@example.org>",
            "No date in body"
        ))
        .has_event);
        assert!(mail_entry(&mail(
            "No date in subject",
            "Ops <ops@example.org>",
            "Meet on 05/01/2026"
        ))
        .has_event);

        let mut markdown = mail("No date", "Ops <ops@example.org>", "Plain body");
        markdown.extra.insert(
            "body_markdown".to_string(),
            serde_json::json!("Event: **06\\/02\\/2026**"),
        );
        assert!(mail_entry(&markdown).has_event);

        let invalid = mail("31/02/2026", "Ops <ops@example.org>", "Also 29/02/2026");
        assert!(!mail_entry(&invalid).has_event);
    }

    #[test]
    fn search_matches_case_insensitive_substrings() {
        let mut message = mail(
            "Orbital launch window",
            "Ops Team <ops@example.org>",
            "The probe will pass the asteroid belt.",
        );
        assert!(mail_matches_query(&message, "orb"));
        assert!(mail_matches_query(&message, "BITAL"));
        assert!(mail_matches_query(&message, "probe belt"));
        assert!(!mail_matches_query(&message, "probe mars"));
        assert!(!mail_matches_query(&message, ""));
        assert!(!mail_matches_query(&message, "   "));

        message.extra.insert(
            "body_markdown".to_string(),
            serde_json::json!("**Launch** on 28/12/2026"),
        );
        assert!(mail_matches_query(&message, "launch"));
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

        let mails: Vec<ViewerMail> = (0..25)
            .map(|index| {
                viewer_mail(
                    0,
                    "user",
                    "user@example.com",
                    mail(&format!("Mail {index}"), "Sender", "Body"),
                )
            })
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
        let mut dated = mail("Hello", "Alice <alice@example.com>", "\n  Body  ");
        dated.received_at = utc_ms(2026, 12, 28, 12);
        let mails = vec![
            viewer_mail(0, "alice", "alice@example.com", mail("  ", "", "  ")),
            viewer_mail(1, "bob", "bob@example.com", dated),
        ];
        let selected = selected_mail(&mails, 0).expect("first mail");
        assert_eq!(selected.subject, "(no subject)");
        assert_eq!(selected.sender, "(unknown sender)");
        assert_eq!(selected.to, "alice <alice@example.com>");
        assert_eq!(selected.date, "");
        assert_eq!(selected.body, "(no text content)");
        let selected = selected_mail(&mails, 1).expect("second mail");
        assert_eq!(selected.subject, "Hello");
        assert_eq!(selected.sender, "Alice <alice@example.com>");
        assert_eq!(selected.to, "bob <bob@example.com>");
        assert_eq!(selected.date, format_mail_datetime(utc_ms(2026, 12, 28, 12)));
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
        assert!(components.contains("export component Badge "));
        for component in [
            "Button",
            "Caption",
            "Card",
            "Divider",
            "EmptyState",
            "ListRow",
            "PaneHeader",
            "SectionTitle",
            "Tab",
            "TabBar",
        ] {
            assert!(
                components.contains(&format!("export component {component} ")),
                "missing shared component {component}"
            );
        }
        for component in [
            "Button",
            "Caption",
            "Card",
            "Divider",
            "EmptyState",
            "ListRow",
            "PaneHeader",
            "Tab",
            "TabBar",
        ] {
            assert!(
                viewer.contains(&format!("    {component},")),
                "mail viewer does not import {component}"
            );
        }
        assert!(components.contains("import { DesignTokens } from \"DesignTokens.slint\";"));
        assert!(components.contains("in property <string> preview:"));
        assert!(components.contains("in property <string> meta:"));
        assert!(components.contains("width: 104px;"));
        assert!(components.contains("in property <color> accent-color:"));
        assert!(components.contains("root.accent-color.darker(0.45)"));
        assert!(components.contains("in property <string> tag:"));
        assert!(components.contains("in property <string> tag-variant:"));
        assert!(components.contains("padding-bottom: DesignTokens.space8;"));
        assert!(viewer.contains("preview: mail.preview;"));
        assert!(viewer.contains("meta: mail.date;"));
        assert!(viewer.contains("tag: mail.has_event ? \"EVENT\" : \"\";"));
        assert!(viewer.contains("tag-variant: \"warning\";"));
        assert!(viewer
            .contains("row-height: DesignTokens.listRowHeightThumbnail + DesignTokens.space8;"));
        assert!(viewer.contains("has_event: bool,"));
        assert!(viewer.contains("select-folder(index)"));
        assert!(viewer.contains("for folder[index] in root.folders : Tab"));
        assert!(viewer.contains("vertical: true;"));
        assert!(viewer.contains("select-account(index)"));
        assert!(viewer.contains("for acc[index] in root.accounts : Tab"));
        assert!(viewer.contains("accent-color: acc.accent;"));
        assert!(viewer.contains("always-show-underline: true;"));
        assert!(viewer.contains("TabBar {"));
        assert!(!viewer.contains("for acc[index] in root.accounts : Button"));
        assert!(!viewer.contains("for folder[index] in root.folders : Button"));
        assert!(viewer.contains("in-out property <bool> all-inboxes: true;"));
        assert!(viewer.contains("\"All inboxes\""));
        assert!(viewer.contains("select-all-inboxes()"));
        assert!(viewer.contains("To: "));
        assert!(viewer.contains("text: \"Date:\";"));
        assert!(viewer.contains("copy-email("));
        assert!(viewer.contains("search-submitted("));
        assert!(viewer.contains("clear-search()"));
        assert!(viewer.contains("escape-pressed()"));
        assert!(viewer.contains("Key.Escape"));
        assert!(viewer.contains("event.modifiers.control"));
        assert!(viewer.contains("search-input.focus()"));
        assert!(viewer.contains("\"Search all mail...\""));
        assert!(viewer.contains("\"Search all accounts...\""));
        assert!(!viewer.contains("SectionTitle {"));
        assert!(!viewer.contains("Mail — All inboxes"));
        assert!(!viewer.contains("text: \"Clear\""));
        assert!(viewer.contains(
            "// Gmail-style folder/category sidebar.\n                Rectangle {\n                    width: 120px;"
        ));
        assert!(viewer.contains(
            "// Message list for the selected folder.\n                Rectangle {\n                    width: 360px;"
        ));
        assert!(!viewer.contains("\"MORE\""));
        assert!(!viewer.contains("Badge {"));
        assert!(viewer.contains("\"Load more\""));
        assert!(viewer.contains("TextInput {"));
        assert!(viewer.contains("read-only: true;"));
        assert!(viewer.contains("selected-body-styled"));
        assert!(viewer.contains("StyledText {"));
        assert!(viewer.contains("body-text.copy()"));
        assert!(viewer.contains("link-clicked(link)"));
        assert!(viewer.contains("\"Create event"));
        assert!(viewer.contains("create-event()"));
        assert!(viewer.contains("can-create-event"));
        assert!(viewer.contains("create-event-date"));
        assert!(viewer.contains("if !root.has-selection && root.mails.length > 0 : EmptyState"));
        assert!(!viewer.contains("#"), "viewer must use design tokens");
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
        assert!(
            window.get_all_inboxes(),
            "All inboxes must be the default view"
        );
        window.set_all_inboxes(false);
        window.set_account("pushkaflow".into());
        window.set_email("pushkaflow@gmail.com".into());
        window.set_accounts(
            std::rc::Rc::new(slint::VecModel::from(vec![
                AccountEntry {
                    label: "pushkaflow".into(),
                    accent: account_accent_color(0),
                },
                AccountEntry {
                    label: "work".into(),
                    accent: account_accent_color(1),
                },
            ]))
            .into(),
        );
        window.set_selected_account_index(0);
        window.set_folders(std::rc::Rc::new(slint::VecModel::from(folder_entries())).into());
        window.set_selected_folder_index(0);
        window.set_current_folder("Inbox".into());
        window.set_total_count(12);
        window.set_has_more(true);
        window.set_status_text("Showing 2 of 12 messages".into());
        let entries = vec![
            MailEntry {
                subject: "Invoice ready".into(),
                sender: "Alice <alice@example.com>".into(),
                preview: "First line of the message".into(),
                body: "First line of the message\nSecond line".into(),
                date: "28/12/2026".into(),
                accent: account_accent_color(0),
                has_event: true,
            },
            MailEntry {
                subject: "Hello".into(),
                sender: "Bob".into(),
                preview: "Short preview".into(),
                body: "Short preview".into(),
                date: "05/01/2026".into(),
                accent: account_accent_color(1),
                has_event: false,
            },
        ];
        window.set_mails(std::rc::Rc::new(slint::VecModel::from(entries)).into());
        window.set_selected_index(0);
        window.set_selected_subject("Invoice ready".into());
        window.set_selected_sender("Alice <alice@example.com>".into());
        window.set_selected_sender_email("alice@example.com".into());
        window.set_selected_sender_parts(
            std::rc::Rc::new(slint::VecModel::from(vec![
                SenderPart {
                    text: "Alice <".into(),
                    email: "".into(),
                },
                SenderPart {
                    text: "alice@example.com".into(),
                    email: "alice@example.com".into(),
                },
                SenderPart {
                    text: ">".into(),
                    email: "".into(),
                },
            ]))
            .into(),
        );
        window.set_selected_to("alice <alice@example.com>".into());
        window.set_selected_date("28:12:2026".into());
        window.set_selected_body("First line of the message\nSecond line".into());
        window.set_selected_body_styled(
            slint::StyledText::from_markdown("First *italic* line of the message\n\nSecond **bold** line")
                .expect("valid styled markdown"),
        );
        window.set_can_create_event(true);
        window.set_create_event_date("28/12/2026".into());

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

        window.set_can_create_event(false);
        slint::platform::update_timers_and_animations();
        let without_event = window
            .window()
            .take_snapshot()
            .expect("viewer without event button did not render");
        assert_ne!(
            selected.as_bytes(),
            without_event.as_bytes(),
            "create-event button must render when a date is present"
        );
        window.set_can_create_event(true);

        window.set_mails(std::rc::Rc::new(slint::VecModel::<MailEntry>::from(Vec::new())).into());
        window.set_selected_index(-1);
        window.set_selected_folder_index(1);
        window.set_current_folder("Spam".into());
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
        window.set_status_text("Loading Spam...".into());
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

        window.set_all_inboxes(true);
        window.set_account("All inboxes".into());
        window.set_email("2 accounts".into());
        window.set_selected_account_index(-1);
        window.set_load_error("".into());
        window.set_copied_email("alice@example.com".into());
        slint::platform::update_timers_and_animations();
        let merged = window
            .window()
            .take_snapshot()
            .expect("all inboxes viewer did not render");
        assert_ne!(
            error.as_bytes(),
            merged.as_bytes(),
            "all inboxes state must differ from error state"
        );

        window.set_search_active(true);
        window.set_search_text("invoice".into());
        window.set_active_search_query("invoice".into());
        window.set_status_text("No matches for \"invoice\"".into());
        slint::platform::update_timers_and_animations();
        let search_empty = window
            .window()
            .take_snapshot()
            .expect("search empty viewer did not render");
        assert_ne!(
            merged.as_bytes(),
            search_empty.as_bytes(),
            "search state must differ from all inboxes state"
        );

        window.set_search_text("".into());
        let window_handle = window.window();
        let dispatch = |event| window_handle.dispatch_event(event);
        dispatch(slint::platform::WindowEvent::KeyPressed { text: "q".into() });
        dispatch(slint::platform::WindowEvent::KeyReleased { text: "q".into() });
        assert_eq!(
            window.get_search_text(),
            "",
            "typing before Ctrl+F must not edit the search field"
        );

        dispatch(slint::platform::WindowEvent::KeyPressed {
            text: slint::platform::Key::Control.into(),
        });
        let ctrl_f = window_handle.dispatch_event_with_result(
            slint::platform::WindowEvent::KeyPressed { text: "f".into() },
        );
        assert!(
            matches!(
                ctrl_f,
                Ok(slint::platform::WindowEventDispatchResult::Accepted)
            ),
            "Ctrl+F handler did not accept the key event: {ctrl_f:?}"
        );
        dispatch(slint::platform::WindowEvent::KeyReleased { text: "f".into() });
        dispatch(slint::platform::WindowEvent::KeyReleased {
            text: slint::platform::Key::Control.into(),
        });
        let typed = window_handle.dispatch_event_with_result(
            slint::platform::WindowEvent::KeyPressed { text: "x".into() },
        );
        assert!(
            matches!(
                typed,
                Ok(slint::platform::WindowEventDispatchResult::Accepted)
            ),
            "search field did not accept typed text after Ctrl+F: {typed:?}"
        );
        dispatch(slint::platform::WindowEvent::KeyReleased { text: "x".into() });
        slint::platform::update_timers_and_animations();
        assert_eq!(
            window.get_search_text(),
            "x",
            "Ctrl+F must focus the search field"
        );
    }

    #[test]
    fn create_event_button_label_maps_to_the_calendar_template_url() {
        assert_eq!(
            calendar_event_url_for_label("28/12/2026").as_deref(),
            Some(
                "https://calendar.google.com/calendar/render?action=TEMPLATE&dates=20261228/20261229"
            )
        );
        assert_eq!(
            calendar_event_url_for_label("31/12/2026").as_deref(),
            Some(
                "https://calendar.google.com/calendar/render?action=TEMPLATE&dates=20261231/20270101"
            )
        );
        assert_eq!(calendar_event_url_for_label(""), None);
        assert_eq!(calendar_event_url_for_label("31/02/2026"), None);
    }

    #[test]
    fn all_inboxes_is_the_default_view() {
        assert_eq!(
            initial_view(2),
            InitialView {
                all_inboxes: true,
                account_index: 2,
                folder: Folder::Inbox
            }
        );
        let mut first = test_config();
        first.account = "alice".to_string();
        let mut second = test_config();
        second.account = "bob".to_string();
        let state = ViewerState::new(vec![first, second], 1, None);
        assert!(state.all_inboxes);
        assert_eq!(state.current_account_index, 1);
        assert_eq!(state.current_folder, Folder::Inbox);
    }

    #[test]
    fn selected_mail_exposes_rich_body_and_event_dates() {
        let mut html = mail(
            "Meeting 28/12/2026 at 10:00",
            "Alice <alice@example.com>",
            "Plain body mentions 05/01/2026",
        );
        html.extra.insert(
            "body_markdown".to_string(),
            serde_json::json!("Join *us*\n\nWhen: **28/12/2026**"),
        );
        let mails = vec![viewer_mail(0, "alice", "alice@example.com", html)];
        let selected = selected_mail(&mails, 0).expect("selected html mail");
        assert_eq!(
            selected.rich_body.as_deref(),
            Some("Join *us*\n\nWhen: **28/12/2026**")
        );
        assert_eq!(
            selected.event_date,
            Some(CalendarDate {
                year: 2026,
                month: 12,
                day: 28
            })
        );
        assert_eq!(selected.event_date.unwrap().label(), "28/12/2026");
        let rich_debug = format!("{:?}", selected_styled_body(&selected));
        assert!(rich_debug.contains("Emphasis"), "{rich_debug}");

        let body_only = vec![viewer_mail(
            0,
            "alice",
            "alice@example.com",
            mail("No date here", "Bob", "Event on 05/01/2026 please"),
        )];
        let selected = selected_mail(&body_only, 0).expect("selected body-date mail");
        assert_eq!(selected.rich_body, None);
        assert_eq!(
            selected.event_date.map(CalendarDate::label),
            Some("05/01/2026".to_string())
        );

        let mut html_body_only = mail("No title date", "Bob", "");
        html_body_only.extra.insert(
            "body_markdown".to_string(),
            serde_json::json!("Event: **06\\/02\\/2026** in *markdown*"),
        );
        let styled_only = vec![viewer_mail(0, "bob", "bob@example.com", html_body_only)];
        let selected = selected_mail(&styled_only, 0).unwrap();
        assert_eq!(
            selected.event_date.map(CalendarDate::label),
            Some("06/02/2026".to_string())
        );

        let invalid = vec![viewer_mail(
            0,
            "alice",
            "alice@example.com",
            mail("31/02/2026", "Bob", "Also 29/02/2026"),
        )];
        assert_eq!(selected_mail(&invalid, 0).unwrap().event_date, None);

        let plain = vec![viewer_mail(
            0,
            "alice",
            "alice@example.com",
            mail("Plain", "Bob", "Line one\n*literal*\nLine three"),
        )];
        let selected = selected_mail(&plain, 0).expect("selected plain mail");
        let plain_debug = format!("{:?}", selected_styled_body(&selected));
        assert!(!plain_debug.contains("Emphasis"), "{plain_debug}");
        assert!(plain_debug.contains("*literal*"), "{plain_debug}");
        assert!(plain_debug.contains("Line three"), "{plain_debug}");
    }

    #[test]
    fn formats_dates_as_dd_mm_yyyy_and_empty_when_missing() {
        assert_eq!(format_mail_date_utc(0), "");
        assert_eq!(format_mail_date_utc(utc_ms(2026, 12, 28, 12)), "28/12/2026");
        assert_eq!(format_mail_date_utc(utc_ms(2026, 1, 5, 12)), "05/01/2026");
        assert_eq!(format_mail_date_utc(utc_ms(2024, 2, 29, 12)), "29/02/2024");

        let mut dated = mail("Subject", "Alice <alice@example.com>", "Body");
        dated.received_at = utc_ms(2026, 12, 28, 12);
        assert_eq!(mail_entry(&dated).date.as_str(), "28/12/2026");
        assert_eq!(mail_entry(&mail("No date", "Alice", "Body")).date.as_str(), "");
    }

    #[test]
    fn shows_local_time_for_today_and_date_time_in_the_reading_pane() {
        let received_at = utc_ms(2026, 12, 28, 12);
        let now = received_at + 5 * 60 * 1000;
        let local = rust_common::time::local_datetime((received_at / 1000) as i64).unwrap();
        assert_eq!(
            format_mail_list_date_at(received_at, now),
            format!("{:02}:{:02}", local.hour, local.minute)
        );
        assert_eq!(
            format_mail_datetime(received_at),
            format!(
                "{:02}/{:02}/{:04} {:02}:{:02}",
                local.day, local.month, local.year, local.hour, local.minute
            )
        );

        let next_day = now + 86_400 * 1000;
        assert_eq!(
            format_mail_list_date_at(received_at, next_day),
            format!("{:02}/{:02}/{:04}", local.day, local.month, local.year)
        );
    }

    #[test]
    fn builds_a_gmail_thread_url_from_the_configured_prefix_and_imap_id() {
        assert_eq!(
            gmail_message_url(
                "https://mail.google.com/mail/u/1/#inbox/",
                Some(1_278_455_344_230_334_865)
            ),
            Some("https://mail.google.com/mail/u/1/#inbox/11bdfc5cae0c8191".to_string())
        );
        assert_eq!(
            gmail_message_url("https://mail.google.com/mail/u/0/#inbox/", None),
            None
        );
        assert_eq!(gmail_message_url("", Some(1)), None);
    }

    #[test]
    fn parses_copiable_sender_email_links_without_pii() {
        assert_eq!(
            parse_sender_parts("\"Service\" <no-reply@service.example>"),
            vec![
                ("\"Service\" <".to_string(), String::new()),
                (
                    "no-reply@service.example".to_string(),
                    "no-reply@service.example".to_string()
                ),
                (">".to_string(), String::new()),
            ]
        );
        assert_eq!(
            parse_sender_parts("alice@example.com"),
            vec![("alice@example.com".to_string(), "alice@example.com".to_string())]
        );
        assert_eq!(
            parse_sender_parts("\"Alice @ Home\" <alice+tag@sub.example.org>, bob@example.net"),
            vec![
                ("\"Alice @ Home\" <".to_string(), String::new()),
                (
                    "alice+tag@sub.example.org".to_string(),
                    "alice+tag@sub.example.org".to_string()
                ),
                (">, ".to_string(), String::new()),
                ("bob@example.net".to_string(), "bob@example.net".to_string()),
            ]
        );
        assert_eq!(
            parse_sender_parts("(unknown sender)"),
            vec![("(unknown sender)".to_string(), String::new())]
        );
        assert_eq!(
            parse_sender_parts("bad@notadomain"),
            vec![("bad@notadomain".to_string(), String::new())]
        );
    }

    #[test]
    fn merges_all_inboxes_sorted_newest_first_with_recipient_metadata() {
        let mut first_cfg = test_config();
        first_cfg.account = "alice".to_string();
        first_cfg.email = "alice@example.com".to_string();
        let mut second_cfg = test_config();
        second_cfg.account = "bob".to_string();
        second_cfg.email = "bob@example.com".to_string();

        let mut alice_old = mail("Alice Old", "news@example.org", "Old");
        alice_old.id = "1-1".to_string();
        alice_old.uid = 1;
        alice_old.received_at = utc_ms(2026, 12, 20, 12);

        let mut bob_new = mail("Bob New", "alerts@example.org", "New");
        bob_new.id = "2-5".to_string();
        bob_new.uid = 5;
        bob_new.received_at = utc_ms(2026, 12, 28, 12);

        let mut alice_mid = mail("Alice Mid", "updates@example.org", "Mid");
        alice_mid.id = "1-2".to_string();
        alice_mid.uid = 2;
        alice_mid.received_at = utc_ms(2026, 12, 25, 12);

        let mut state = ViewerState::new(vec![first_cfg, second_cfg], 0, None);
        state.all_inboxes = true;
        state.current_folder = Folder::Inbox;
        state.fetched.insert(
            (0, Folder::Inbox),
            FetchedFolder {
                mailbox: "INBOX".to_string(),
                mails: vec![alice_old, alice_mid],
                uidvalidity: 1,
                remaining_uids: vec![10, 11],
            },
        );
        state.fetched.insert(
            (1, Folder::Inbox),
            FetchedFolder {
                mailbox: "INBOX".to_string(),
                mails: vec![bob_new],
                uidvalidity: 2,
                remaining_uids: vec![20],
            },
        );

        let temp = std::env::temp_dir().join(format!("watchers-merged-test-{}", std::process::id()));
        let (merged, any_fetched) = state.merged_mails(&temp);
        assert!(any_fetched);
        assert_eq!(state.remaining_count(), 3);
        assert_eq!(
            merged
                .iter()
                .map(|item| (item.mail.subject.as_str(), item.account.as_str(), item.email.as_str()))
                .collect::<Vec<_>>(),
            vec![
                ("Bob New", "bob", "bob@example.com"),
                ("Alice Mid", "alice", "alice@example.com"),
                ("Alice Old", "alice", "alice@example.com"),
            ]
        );
        assert_eq!(
            selected_mail(&merged, 0).unwrap().to,
            "bob <bob@example.com>"
        );
        assert_eq!(format_recipient("alice", "alice@example.com"), "alice <alice@example.com>");
        assert_eq!(format_recipient("", "alice@example.com"), "alice@example.com");

        let mut unsorted = vec![merged[2].clone(), merged[0].clone(), merged[1].clone()];
        sort_merged_mails(&mut unsorted);
        assert_eq!(
            unsorted.iter().map(|m| m.mail.subject.as_str()).collect::<Vec<_>>(),
            vec!["Bob New", "Alice Mid", "Alice Old"]
        );
    }

    #[test]
    fn escape_tracker_requires_two_presses_within_one_second() {
        let start = std::time::Instant::now();
        let mut tracker = EscapeTracker::default();
        assert!(!tracker.register_press(start));
        assert!(tracker.register_press(start + std::time::Duration::from_millis(500)));
        // Triggering resets the tracker so a third press does not immediately re-trigger.
        assert!(!tracker.register_press(start + std::time::Duration::from_millis(700)));
        // Waiting longer than the window requires two fresh presses.
        let later = start + std::time::Duration::from_millis(700) + DOUBLE_ESCAPE_WINDOW + std::time::Duration::from_millis(1);
        assert!(!tracker.register_press(later));
        assert!(tracker.register_press(later + DOUBLE_ESCAPE_WINDOW));
    }

    #[test]
    fn fetch_search_page_scans_all_mail_for_substrings_and_paginates() {
        let config = test_config();
        let newest = "From: Orbit Team <team@example.org>\r\nSubject: Orbital launch\r\n\r\nBody";
        let middle = "From: Calendar <cal@example.org>\r\nSubject: Weekly update\r\n\r\nNo match here";
        let oldest = "From: Lab <lab@example.org>\r\nSubject: Micro-orbital notes\r\n\r\nBody";
        let script = format!(
            concat!(
                "* LIST (\\HasNoChildren \\All) \"/\" \"[Gmail]/Todos\"\r\n",
                "A0001 OK LIST completed\r\n",
                "* 3 EXISTS\r\n",
                "* OK [UIDVALIDITY 99] UIDs valid\r\n",
                "A0002 OK [READ-WRITE] SELECT completed\r\n",
                "* SEARCH 10 20 30\r\n",
                "A0003 OK SEARCH completed\r\n",
                "* 1 FETCH (UID 30 BODY[] {{{}}}\r\n{}\r\n)\r\n",
                "* 2 FETCH (UID 20 BODY[] {{{}}}\r\n{}\r\n)\r\n",
                "* 3 FETCH (UID 10 BODY[] {{{}}}\r\n{}\r\n)\r\n",
                "A0004 OK FETCH completed\r\n"
            ),
            newest.len(),
            newest,
            middle.len(),
            middle,
            oldest.len(),
            oldest
        );
        let transport = MockTransport::from_text(&script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        let (mailbox, mails, uv, remaining) =
            fetch_search_page_with(&mut client, &config, "orb", 1).unwrap();
        assert_eq!(mailbox, "[Gmail]/Todos");
        assert_eq!(uv, 99);
        assert_eq!(mails.len(), 1);
        assert_eq!(mails[0].subject, "Orbital launch");
        assert_eq!(remaining, vec![10]);
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 LIST \"\" \"*\"\r\n"));
        assert!(commands.contains("A0002 SELECT \"[Gmail]/Todos\"\r\n"));
        assert!(commands.contains("A0003 UID SEARCH ALL\r\n"));
        assert!(commands.contains("A0004 UID FETCH 30,20,10 (UID X-GM-THRID BODY.PEEK[])\r\n"));
        assert!(!commands.contains("X-GM-RAW"));
    }

    #[test]
    fn search_state_isolates_results_and_status_text() {
        let mut first_cfg = test_config();
        first_cfg.account = "alice".to_string();
        first_cfg.email = "alice@example.com".to_string();
        let mut second_cfg = test_config();
        second_cfg.account = "bob".to_string();
        second_cfg.email = "bob@example.com".to_string();

        let mut alice_hit = mail("Invoice Alice", "billing@example.org", "Due");
        alice_hit.id = "1-1".to_string();
        alice_hit.received_at = utc_ms(2026, 12, 20, 12);
        let mut bob_hit = mail("Invoice Bob", "billing@example.org", "Paid");
        bob_hit.id = "2-2".to_string();
        bob_hit.received_at = utc_ms(2026, 12, 28, 12);

        let mut state = ViewerState::new(vec![first_cfg, second_cfg], 0, None);
        state.search_query = "invoice".to_string();
        state.search_results.insert(
            0,
            FetchedFolder {
                mailbox: "[Gmail]/All Mail".to_string(),
                mails: vec![alice_hit],
                uidvalidity: 1,
                remaining_uids: vec![5],
            },
        );
        state.search_results.insert(
            1,
            FetchedFolder {
                mailbox: "[Gmail]/All Mail".to_string(),
                mails: vec![bob_hit],
                uidvalidity: 2,
                remaining_uids: vec![6, 7],
            },
        );

        let temp = std::env::temp_dir().join(format!("watchers-search-test-{}", std::process::id()));
        state.all_inboxes = false;
        let (single, fetched) = state.merged_mails(&temp);
        assert!(fetched);
        assert_eq!(single.len(), 1);
        assert_eq!(single[0].mail.subject, "Invoice Alice");
        assert_eq!(state.remaining_count(), 1);

        state.all_inboxes = true;
        let (merged, fetched) = state.merged_mails(&temp);
        assert!(fetched);
        assert_eq!(merged.len(), 2);
        assert_eq!(merged[0].mail.subject, "Invoice Bob");
        assert_eq!(merged[1].mail.subject, "Invoice Alice");
        assert_eq!(state.remaining_count(), 3);
        assert_eq!(search_status_text(0, 0, "invoice"), "No matches for \"invoice\"");
        assert_eq!(
            search_status_text(2, 5, "invoice"),
            "Showing 2 of 5 matches for \"invoice\""
        );
    }

}
