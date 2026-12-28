//! Slint Gmail viewer for `watchers mail view <account>`.
//!
//! The viewer starts with the daemon's cached mail as a fallback, generates
//! account tabs for every account in `gmail-watcher.json`, and loads `Inbox`
//! (all non-spam mail in INBOX) and `Spam` live over IMAP. Messages are fetched
//! in batched `UID FETCH` pages of ten with on-demand Load more.

use super::config::GmailConfig;
use super::imap::{self, ImapClient, MailboxInfo, Transport, COMMAND_TIMEOUT};
use super::store::{Mail, MailStore};
use super::{debug_log, MAX_FETCH_BYTES};
use slint::VecModel;
use std::cell::RefCell;
use std::collections::HashMap;
use std::path::Path;
use std::rc::Rc;
use std::sync::mpsc::{self, Receiver, Sender};
use std::thread;
use std::time::Duration;

slint::include_modules!();

pub const PAGE_SIZE: usize = 10;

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
        .map(|config| AccountEntry {
            label: config.account.as_str().into(),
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
    if folder == Folder::Inbox {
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
    let mut raw_by_uid: HashMap<u64, Vec<u8>> = client
        .fetch_messages(uids, MAX_FETCH_BYTES)?
        .into_iter()
        .collect();
    let mut mails = Vec::with_capacity(uids.len());
    for &uid in uids {
        let Some(raw) = raw_by_uid.remove(&uid) else {
            continue;
        };
        let parsed = super::mime::parse_mail(&raw, config.max_body_bytes);
        drop(raw);
        mails.push(Mail {
            id: format!("{uidvalidity}-{uid}"),
            uid,
            uidvalidity,
            subject: parsed.subject,
            from: parsed.from,
            body: parsed.body,
            received_at: 0,
            extra: Default::default(),
        });
    }
    client.shrink_buffer();
    Ok(mails)
}

/// Fetch the newest page (expanding if `target_mail_id` is older) and return
/// `(mails, uidvalidity, remaining_uids)` so Load more fetches lazily.
pub fn fetch_folder_page_with<T: Transport>(
    client: &mut ImapClient<T>,
    config: &GmailConfig,
    folder: Folder,
    page_size: usize,
    target_mail_id: Option<&str>,
) -> Result<(Vec<Mail>, u64, Vec<u64>), String> {
    let info = select_folder(client, folder)?;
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
    Ok((mails, info.uidvalidity, remaining))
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
    folder: Folder,
    debug: bool,
) -> Result<ImapClient<imap::TlsTransport>, String> {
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
    Ok(client)
}

fn fetch_folder_for_viewer(
    config: &GmailConfig,
    folder: Folder,
    target_mail_id: Option<&str>,
    debug: bool,
) -> Result<(Vec<Mail>, u64, Vec<u64>), String> {
    let mut client = connect_and_login(config, folder, debug)?;
    let result = fetch_folder_page_with(&mut client, config, folder, PAGE_SIZE, target_mail_id);
    crate::trim_process_heap();
    match &result {
        Ok((mails, _, remaining)) => debug_log(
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

fn fetch_more_for_viewer(
    config: &GmailConfig,
    folder: Folder,
    uidvalidity: u64,
    uids: &[u64],
    debug: bool,
) -> Result<Vec<Mail>, String> {
    let mut client = connect_and_login(config, folder, debug)?;
    let _ = select_folder(&mut client, folder)?;
    let result = fetch_uids_with(&mut client, config, uidvalidity, uids);
    crate::trim_process_heap();
    result
}

struct FetchedFolder {
    mails: Vec<Mail>,
    uidvalidity: u64,
    remaining_uids: Vec<u64>,
}

enum FetchOutcome {
    Folder {
        generation: u64,
        account_index: usize,
        folder: Folder,
        result: Result<(Vec<Mail>, u64, Vec<u64>), String>,
    },
    More {
        generation: u64,
        account_index: usize,
        folder: Folder,
        fetched_count: usize,
        result: Result<Vec<Mail>, String>,
    },
}

struct ViewerState {
    accounts: Vec<GmailConfig>,
    current_account_index: usize,
    current_folder: Folder,
    generation: u64,
    fetched: HashMap<(usize, Folder), FetchedFolder>,
    cache_primary: HashMap<usize, Vec<Mail>>,
    visible: Vec<Mail>,
    remaining_uids: Vec<u64>,
    uidvalidity: u64,
    loaded: usize,
    loading: bool,
    loading_more: bool,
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
            generation: 0,
            fetched: HashMap::new(),
            cache_primary: HashMap::new(),
            visible: Vec::new(),
            remaining_uids: Vec::new(),
            uidvalidity: 0,
            loaded: 0,
            loading: false,
            loading_more: false,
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

    fn data_for(&mut self, account_index: usize, folder: Folder, cache_root: &Path) -> (Vec<Mail>, u64, Vec<u64>, bool) {
        if let Some(entry) = self.fetched.get(&(account_index, folder)) {
            return (
                entry.mails.clone(),
                entry.uidvalidity,
                entry.remaining_uids.clone(),
                true,
            );
        }
        if folder == Folder::Inbox {
            return (self.cache_for(account_index, cache_root), 0, Vec::new(), false);
        }
        (Vec::new(), 0, Vec::new(), false)
    }
}

fn initial_selection_and_end(mails: &[Mail], target_mail_id: Option<&str>) -> (i32, usize, bool) {
    let (_, default_end) = page_bounds(mails.len(), 0);
    if let Some(target_id) = target_mail_id {
        if let Some(pos) = mails.iter().position(|mail| mail.id == target_id) {
            return (pos as i32, default_end.max(pos + 1).min(mails.len()), true);
        }
    }
    (if mails.is_empty() { -1 } else { 0 }, default_end, false)
}

fn refresh_view(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    cache_root: &Path,
) {
    let (account_index, account, email, folder, mails, end, total, selected_idx, loading, loading_more, error) = {
        let mut borrowed = state.borrow_mut();
        let account_index = borrowed.current_account_index;
        let folder = borrowed.current_folder;
        let (account, email) = borrowed
            .accounts
            .get(account_index)
            .map(|config| (config.account.clone(), config.email.clone()))
            .unwrap_or_default();
        let (mails, uidvalidity, remaining_uids, from_fetched) =
            borrowed.data_for(account_index, folder, cache_root);
        let (selected_idx, end, _matched) =
            initial_selection_and_end(&mails, borrowed.target_mail_id.as_deref());
        if from_fetched && borrowed.target_mail_id.is_some() {
            borrowed.target_mail_id = None;
        }
        let total = mails.len() + remaining_uids.len();
        borrowed.loaded = end;
        borrowed.uidvalidity = uidvalidity;
        borrowed.remaining_uids = remaining_uids;
        borrowed.visible = mails.clone();
        (
            account_index,
            account,
            email,
            folder,
            mails,
            end,
            total,
            selected_idx,
            borrowed.loading,
            borrowed.loading_more,
            borrowed.error.clone(),
        )
    };
    let entries: Vec<MailEntry> = mails[..end].iter().map(mail_entry).collect();
    model.set_vec(entries);
    window.set_account(account.into());
    window.set_email(email.into());
    window.set_selected_account_index(account_index as i32);
    window.set_selected_folder_index(folder.index() as i32);
    window.set_current_folder(folder.label().into());
    window.set_total_count(total as i32);
    window.set_has_more(end < total);
    window.set_loading(loading || loading_more);
    window.set_load_error(error.clone().unwrap_or_default().into());
    let status = if let Some(ref error) = error {
        if mails.is_empty() {
            format!("Could not load {}: {error}", folder.label())
        } else {
            format!("Showing cached mail — {error}")
        }
    } else if loading {
        format!("Loading {}...", folder.label())
    } else if loading_more {
        "Loading more...".to_string()
    } else {
        status_text(end, total)
    };
    window.set_status_text(status.into());
    apply_selection(window, &mails, selected_idx);
}

fn request_folder(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    model: &Rc<VecModel<MailEntry>>,
    sender: &Sender<FetchOutcome>,
    account_index: usize,
    folder: Folder,
    cache_root: &Path,
    debug: bool,
) {
    let (generation, config, target_mail_id) = {
        let mut borrowed = state.borrow_mut();
        let Some(config) = borrowed.accounts.get(account_index).cloned() else {
            return;
        };
        borrowed.generation = borrowed.generation.wrapping_add(1);
        borrowed.current_account_index = account_index;
        borrowed.current_folder = folder;
        borrowed.loading = true;
        borrowed.loading_more = false;
        borrowed.error = None;
        let target = borrowed.target_mail_id.clone();
        (borrowed.generation, config, target)
    };
    refresh_view(window, state, model, cache_root);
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
                account_index,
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
        refresh_view(window, state, model, cache_root);
    }
}

fn request_more(
    window: &MailViewerWindow,
    state: &Rc<RefCell<ViewerState>>,
    sender: &Sender<FetchOutcome>,
    debug: bool,
) {
    let (generation, account_index, folder, config, uidvalidity, batch) = {
        let mut borrowed = state.borrow_mut();
        if borrowed.loading || borrowed.loading_more || borrowed.remaining_uids.is_empty() {
            return;
        }
        let account_index = borrowed.current_account_index;
        let Some(config) = borrowed.accounts.get(account_index).cloned() else {
            return;
        };
        let count = PAGE_SIZE.min(borrowed.remaining_uids.len());
        let batch = borrowed.remaining_uids[..count].to_vec();
        borrowed.loading_more = true;
        borrowed.error = None;
        (
            borrowed.generation,
            account_index,
            borrowed.current_folder,
            config,
            borrowed.uidvalidity,
            batch,
        )
    };
    window.set_loading(true);
    window.set_status_text("Loading more...".into());
    let sender = sender.clone();
    let fetched_count = batch.len();
    let spawned = thread::Builder::new()
        .name("mail-viewer-more".to_string())
        .spawn(move || {
            let result = fetch_more_for_viewer(&config, folder, uidvalidity, &batch, debug);
            let _ = sender.send(FetchOutcome::More {
                generation,
                account_index,
                folder,
                fetched_count,
                result,
            });
        });
    if let Err(error) = spawned {
        let mut borrowed = state.borrow_mut();
        if borrowed.generation == generation {
            borrowed.loading_more = false;
            borrowed.error = Some(format!("could not start folder loader: {error}"));
            window.set_loading(false);
            window.set_load_error(borrowed.error.clone().unwrap_or_default().into());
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
                let current = borrowed.current_account_index == account_index
                    && borrowed.current_folder == folder
                    && borrowed.generation == generation;
                match result {
                    Ok((mails, uidvalidity, remaining_uids)) => {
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
                                mails,
                                uidvalidity,
                                remaining_uids,
                            },
                        );
                        if current {
                            borrowed.loading = false;
                            borrowed.loading_more = false;
                            borrowed.error = None;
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
                            borrowed.loading = false;
                            borrowed.loading_more = false;
                            borrowed.error = Some(error);
                            refresh = true;
                        }
                    }
                }
            }
            FetchOutcome::More {
                generation,
                account_index,
                folder,
                fetched_count,
                result,
            } => {
                let (append_entries, end, total, error_text) = {
                    let mut borrowed = state.borrow_mut();
                    let current = borrowed.current_account_index == account_index
                        && borrowed.current_folder == folder
                        && borrowed.generation == generation;
                    if !current {
                        continue;
                    }
                    borrowed.loading_more = false;
                    match result {
                        Ok(new_mails) => {
                            let entries: Vec<MailEntry> =
                                new_mails.iter().map(mail_entry).collect();
                            if let Some(cached) = borrowed.fetched.get_mut(&(account_index, folder))
                            {
                                cached.mails.extend(new_mails.iter().cloned());
                                let drain = fetched_count.min(cached.remaining_uids.len());
                                cached.remaining_uids.drain(..drain);
                            }
                            borrowed.visible.extend(new_mails);
                            let drain = fetched_count.min(borrowed.remaining_uids.len());
                            borrowed.remaining_uids.drain(..drain);
                            borrowed.loaded = borrowed.visible.len();
                            borrowed.error = None;
                            let total = borrowed.visible.len() + borrowed.remaining_uids.len();
                            (entries, borrowed.loaded, total, None)
                        }
                        Err(error) => {
                            borrowed.error = Some(error.clone());
                            let total = borrowed.visible.len() + borrowed.remaining_uids.len();
                            (Vec::new(), borrowed.loaded, total, Some(error))
                        }
                    }
                };
                for entry in append_entries {
                    model.push(entry);
                }
                window.set_loading(false);
                window.set_total_count(total as i32);
                window.set_has_more(end < total);
                if let Some(error) = error_text {
                    window.set_load_error(error.clone().into());
                    window.set_status_text(format!("Could not load more: {error}").into());
                } else {
                    window.set_load_error("".into());
                    window.set_status_text(status_text(end, total).into());
                }
            }
        }
    }
    if refresh {
        refresh_view(window, state, model, cache_root);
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
            request_folder(
                &window,
                &state_rc,
                &model_rc,
                &select_sender,
                index,
                Folder::Inbox,
                &select_cache_root,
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
        let account_index = {
            let mut borrowed = state_rc.borrow_mut();
            borrowed.target_mail_id = None;
            borrowed.current_account_index
        };
        if let Some(window) = weak.upgrade() {
            request_folder(
                &window,
                &state_rc,
                &model_rc,
                &select_sender,
                account_index,
                folder,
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
                borrowed.visible.clone()
            };
            apply_selection(&window, &mails, index);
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
                let current = borrowed.loaded.min(borrowed.visible.len());
                if current < borrowed.visible.len() {
                    let (entries, end) = next_page_entries(&borrowed.visible, current);
                    borrowed.loaded = end;
                    let total = borrowed.visible.len() + borrowed.remaining_uids.len();
                    (entries, end, total, false)
                } else {
                    (Vec::new(), current, borrowed.visible.len() + borrowed.remaining_uids.len(), true)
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
    let timer = slint::Timer::default();
    timer.start(
        slint::TimerMode::Repeated,
        Duration::from_millis(50),
        move || {
            if let Some(window) = weak.upgrade() {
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

    request_folder(
        &window,
        &state,
        &model,
        &sender,
        initial_index,
        Folder::Inbox,
        &cache_root_owned,
        debug,
    );
    let result = window.run().map_err(|error| format!("mail viewer: {error}"));
    debug_log(
        debug,
        format_args!("mail[{}]: viewer closed", initial_config.account),
    );
    drop(timer);
    result
}

#[cfg(test)]
mod tests {
    use super::{
        account_entries, fetch_folder_page_with, fetch_folder_with, folder_entries,
        initial_selection_and_end, mail_entry, next_page_entries, page_bounds,
        search_folder_uids, selected_mail, status_text, AccountEntry, Folder, MailEntry,
        MailViewerWindow, FOLDERS, PAGE_SIZE,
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
        assert_eq!(
            account_entries(&[first, second])
                .into_iter()
                .map(|entry| entry.label.to_string())
                .collect::<Vec<_>>(),
            ["alice", "bob"]
        );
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
        assert!(commands.contains("A0003 UID FETCH 12,9 (UID BODY.PEEK[])\r\n"));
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
        assert_eq!(initial_selection_and_end(&mails, Some("7-11")), (1, 2, true));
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
        assert!(commands.contains("A0004 UID FETCH 8 (UID BODY.PEEK[])\r\n"));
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
        assert!(viewer.contains("select-account(index)"));
        assert!(viewer.contains("for acc[index] in root.accounts"));
        assert!(components.contains("in property <string> preview:"));
        assert!(viewer.contains("TextInput {"));
        assert!(viewer.contains("read-only: true;"));
        assert!(viewer.contains("body-input.copy()"));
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
        window.set_accounts(
            std::rc::Rc::new(slint::VecModel::from(vec![
                AccountEntry {
                    label: "pushkaflow".into(),
                },
                AccountEntry {
                    label: "work".into(),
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
    }
}
