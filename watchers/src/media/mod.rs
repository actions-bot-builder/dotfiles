//! Browser media hub (`watchers media`, part of `watchers daemon`).
//!
//! Bridges Chrome's Manifest V3 media extension (via Chrome Native Messaging) to a local Unix
//! stream socket hosted inside `watchers daemon`, and launches `pie_menu media` to show a
//! cursor-anchored overlay of recently played YouTube, Twitch, and HTML5 media with its last
//! decoded video frame. The same bridge carries narrowly scoped music-history requests from the
//! Spotify and SoundCloud userscript relay to the local SQLite store.

use crate::music::{self, Store};
mod keyjump_config;
pub mod protocol;
mod site_volume;

use std::collections::{HashMap, HashSet};
use std::env;
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::os::unix::fs::PermissionsExt;
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use protocol::{
    read_native_message, socket_path, write_native_message, BookmarkCollection, BookmarkOperation,
    BookmarkOperationResult, BookmarkOperationStatus, BookmarkSnapshotAssembler,
    BookmarkSnapshotChunk, BookmarkStore, DaemonMessage, IncomingMessage, MediaPlayer, MediaStore,
    HOST_NAME, MAX_NATIVE_MESSAGE_BYTES_TO_EXTENSION,
};

struct DaemonState {
    store: MediaStore,
    bookmarks: BookmarkStore,
    next_bridge_id: u64,
    next_subscriber_id: u64,
    bridge_tx: Option<UnixStream>,
    subscribers: Vec<(u64, UnixStream)>,
    pending_bookmark_requests: HashMap<String, PendingBookmarkRequest>,
}

struct PendingBookmarkRequest {
    client_id: u64,
    profile_id: String,
    session_id: u64,
    expected: HashSet<String>,
    received: HashSet<String>,
    response_stream: UnixStream,
    started_at: std::time::Instant,
}

impl Default for DaemonState {
    fn default() -> Self {
        Self {
            store: MediaStore::default(),
            bookmarks: BookmarkStore::default(),
            // Session ids cross the JavaScript boundary as numbers and must
            // distinguish a daemon restart from an old delayed response.
            next_bridge_id: SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map(|duration| duration.as_micros().min(9_007_199_254_740_000) as u64)
                .unwrap_or_default(),
            next_subscriber_id: 0,
            bridge_tx: None,
            subscribers: Vec::new(),
            pending_bookmark_requests: HashMap::new(),
        }
    }
}

impl DaemonState {
    fn broadcast_state(&mut self) {
        let msg = self.store.state_message();
        self.broadcast_message(&msg);
    }

    fn broadcast_bookmarks(&mut self) {
        let msg = self.bookmarks.snapshot_message();
        self.broadcast_message(&msg);
    }

    fn clear_bridge_state(&mut self) {
        self.store.bridge_connected = false;
        self.store.clear();
        self.bookmarks.bridge_connected = false;
        self.bookmarks.clear();
        self.pending_bookmark_requests.clear();
        self.broadcast_state();
        self.broadcast_bookmarks();
    }

    fn broadcast_message(&mut self, msg: &DaemonMessage) {
        let Ok(mut line) = serde_json::to_string(&msg) else {
            return;
        };
        line.push('\n');
        let bytes = line.as_bytes();
        let had_subscribers = !self.subscribers.is_empty();
        self.subscribers
            .retain_mut(|(_, stream)| stream.write_all(bytes).is_ok() && stream.flush().is_ok());
        if had_subscribers && self.subscribers.is_empty() && self.bridge_tx.is_some() {
            let _ = self.send_to_bridge(String::new(), "stop_stream".to_string(), None);
        }
    }

    fn send_to_bridge(
        &mut self,
        id: String,
        action: String,
        value: Option<f64>,
    ) -> Result<(), String> {
        let cmd = DaemonMessage::Command { id, action, value };
        let mut line = serde_json::to_string(&cmd).map_err(|e| e.to_string())?;
        line.push('\n');

        let Some(bridge) = self.bridge_tx.as_mut() else {
            return Err("browser extension bridge is not connected".to_string());
        };
        if let Err(err) = bridge
            .write_all(line.as_bytes())
            .and_then(|_| bridge.flush())
        {
            self.bridge_tx = None;
            self.clear_bridge_state();
            return Err(format!("could not write to browser bridge: {err}"));
        }
        Ok(())
    }

    fn send_message_to_bridge(&mut self, msg: &DaemonMessage) -> Result<(), String> {
        let mut line = serde_json::to_string(msg).map_err(|e| e.to_string())?;
        line.push('\n');
        if line.len() > MAX_NATIVE_MESSAGE_BYTES_TO_EXTENSION {
            return Err(format!(
                "bookmark request exceeds Chrome Native Messaging's {} byte limit",
                MAX_NATIVE_MESSAGE_BYTES_TO_EXTENSION
            ));
        }
        let Some(bridge) = self.bridge_tx.as_mut() else {
            return Err("browser extension bridge is not connected".to_string());
        };
        if let Err(err) = bridge
            .write_all(line.as_bytes())
            .and_then(|_| bridge.flush())
        {
            self.bridge_tx = None;
            self.clear_bridge_state();
            return Err(format!("could not write response to browser bridge: {err}"));
        }
        Ok(())
    }
}

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        None | Some("daemon") => run_daemon(),
        Some("bridge") => run_bridge(),
        Some("menu") => open_menu(),
        Some("list") => command_list(),
        Some("cmd") => command_send(&args[1..]),
        Some("install-host") => install_host(args.get(1).map(String::as_str)),
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => {
            eprintln!("watchers media: unknown command '{other}'");
            print_usage();
            2
        }
    }
}

fn print_usage() {
    eprintln!(
        "Usage: watchers media [command]

Commands:
  daemon (default)              run the media socket hub inside watchers daemon
  bridge                        Chrome Native Messaging host (stdin/stdout -> Unix socket)
  menu                          open/toggle the cursor-anchored media picker (pie_menu media)
  list                          print tracked browser players as JSON
  cmd <id> <action> [value]     send a playback command (play_pause, solo, seek, switch_tab, ...)
  install-host <extension-id>   install Chrome/Chromium/Brave NativeMessagingHosts manifest"
    );
}

pub fn run_daemon() -> ! {
    let sock_path = socket_path();
    let Some(home) = env::var_os("HOME").map(PathBuf::from) else {
        eprintln!("watchers media: HOME is missing; music history is unavailable");
        std::process::exit(1);
    };
    let store = loop {
        match Store::open(music::state_dir_for_home(&home), music::batches_dir(&home)) {
            Ok(store) => break Arc::new(store),
            Err(err) => {
                eprintln!("watchers media: could not open music history: {err}; retrying in 5s");
                thread::sleep(Duration::from_secs(5));
            }
        }
    };
    if let Err(err) = store.schedule_flush_soon() {
        eprintln!("watchers media: could not schedule pending music history: {err}");
    }
    {
        let store = Arc::clone(&store);
        thread::Builder::new()
            .name("music-db-maintenance".to_string())
            .spawn(move || loop {
                thread::sleep(Duration::from_secs(10));
                if let Err(err) = store.ingest_available() {
                    eprintln!("watchers media: could not import synchronized music batches: {err}");
                }
                if let Err(err) = store.flush_if_due(false) {
                    eprintln!("watchers media: could not publish pending music batches: {err}");
                }
            })
            .expect("music DB maintenance thread");
    }
    loop {
        if let Err(err) = serve_socket(&sock_path, Arc::clone(&store)) {
            eprintln!("watchers media: {err}; restarting in 2s");
            thread::sleep(Duration::from_secs(2));
        }
    }
}

fn serve_socket(sock_path: &Path, music_store: Arc<Store>) -> Result<(), String> {
    if let Some(parent) = sock_path.parent() {
        fs::create_dir_all(parent)
            .map_err(|e| format!("could not create {}: {e}", parent.display()))?;
    }
    let _ = fs::remove_file(sock_path);

    let listener = UnixListener::bind(sock_path)
        .map_err(|e| format!("could not bind {}: {e}", sock_path.display()))?;
    let _ = fs::set_permissions(sock_path, fs::Permissions::from_mode(0o600));

    let state = Arc::new(Mutex::new(DaemonState::default()));

    for stream in listener.incoming() {
        match stream {
            Ok(stream) => {
                let state = Arc::clone(&state);
                let music_store = Arc::clone(&music_store);
                thread::spawn(move || handle_socket_client(stream, state, music_store));
            }
            Err(err) => {
                eprintln!("watchers media: accept failed: {err}");
            }
        }
    }
    Ok(())
}

fn write_json_line(stream: &mut UnixStream, msg: &DaemonMessage) -> bool {
    let Ok(mut line) = serde_json::to_string(msg) else {
        return false;
    };
    line.push('\n');
    stream.write_all(line.as_bytes()).is_ok() && stream.flush().is_ok()
}

fn failed_bookmark_results(
    operations: &[BookmarkOperation],
    profile_id: &str,
    status: BookmarkOperationStatus,
    error: &str,
) -> Vec<BookmarkOperationResult> {
    operations
        .iter()
        .map(|operation| BookmarkOperationResult {
            operation_id: operation.operation_id.clone(),
            profile_id: profile_id.to_string(),
            status,
            bookmark: None,
            error: Some(error.to_string()),
        })
        .collect()
}

fn profile_mismatch_results(
    operation_ids: &HashSet<String>,
    profile_id: &str,
) -> Vec<BookmarkOperationResult> {
    operation_ids
        .iter()
        .map(|operation_id| BookmarkOperationResult {
            operation_id: operation_id.clone(),
            profile_id: profile_id.to_string(),
            status: BookmarkOperationStatus::ProfileMismatch,
            bookmark: None,
            error: Some(
                "The active Chrome profile changed before this request completed.".to_string(),
            ),
        })
        .collect()
}

fn correlate_bookmark_results(
    operation_ids: &HashSet<String>,
    received_operation_ids: &mut HashSet<String>,
    requested_profile_id: &str,
    response_profile_id: &str,
    active_profile_id: &str,
    results: Vec<BookmarkOperationResult>,
) -> Vec<BookmarkOperationResult> {
    if requested_profile_id != response_profile_id || requested_profile_id != active_profile_id {
        received_operation_ids.extend(operation_ids.iter().cloned());
        return profile_mismatch_results(operation_ids, requested_profile_id);
    }
    results
        .into_iter()
        .filter(|result| {
            result.profile_id == requested_profile_id
                && operation_ids.contains(&result.operation_id)
                && received_operation_ids.insert(result.operation_id.clone())
        })
        .collect()
}

fn validate_bookmark_operation(
    operation: &BookmarkOperation,
    profile_id: &str,
) -> Result<(), String> {
    if operation.operation_id.is_empty() || operation.operation_id.len() > 128 {
        return Err("The bookmark operation ID is missing or too long.".to_string());
    }
    if operation.profile_id != profile_id || profile_id.is_empty() {
        return Err("The bookmark operation belongs to a different Chrome profile.".to_string());
    }
    match operation.action {
        protocol::BookmarkAction::Create => {
            let Some(url) = operation.url.as_deref() else {
                return Err("Create requires an absolute URL.".to_string());
            };
            if url.split_once(':').is_none() {
                return Err("Create requires an absolute URL.".to_string());
            }
            if operation.bookmark_id.is_some()
                || operation.parent_id.is_some()
                || operation.expected_date_added_ms.is_some()
            {
                return Err("Create cannot contain a bookmark instance identity.".to_string());
            }
        }
        protocol::BookmarkAction::Delete => {
            if operation.bookmark_id.as_deref().is_none_or(str::is_empty)
                || operation.parent_id.as_deref().is_none_or(str::is_empty)
                || operation.url.as_deref().is_none_or(str::is_empty)
                || operation.title.is_none()
                || operation
                    .expected_date_added_ms
                    .is_none_or(|value| value == 0)
            {
                return Err("Delete requires the complete Chrome bookmark identity.".to_string());
            }
        }
    }
    Ok(())
}

fn handle_socket_client(
    mut stream: UnixStream,
    state: Arc<Mutex<DaemonState>>,
    music_store: Arc<Store>,
) {
    let Ok(read_stream) = stream.try_clone() else {
        return;
    };
    let mut reader = BufReader::new(read_stream);
    let mut line = String::new();
    let mut my_bridge_id: Option<u64> = None;
    let mut my_subscriber_id: Option<u64> = None;

    loop {
        line.clear();
        match reader.read_line(&mut line) {
            Ok(0) => break,
            Ok(_) => {}
            Err(_) => break,
        }
        let trimmed = line.trim();
        if trimmed.is_empty() {
            continue;
        }
        let Ok(msg) = serde_json::from_str::<IncomingMessage>(trimmed) else {
            continue;
        };

        match msg {
            IncomingMessage::Hello { role, subscribe } => {
                if role == "bridge" {
                    let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                    if guard.bridge_tx.is_some() {
                        let _ = write_json_line(
                            &mut stream,
                            &DaemonMessage::BridgeSession {
                                accepted: false,
                                session_id: 0,
                                profile_id: guard.bookmarks.profile_id.clone(),
                                error: Some(
                                    "A Watchers browser bridge is already active.".to_string(),
                                ),
                            },
                        );
                        break;
                    }
                    let Ok(writer) = stream.try_clone() else {
                        break;
                    };
                    guard.next_bridge_id += 1;
                    let id = guard.next_bridge_id;
                    my_bridge_id = Some(id);
                    guard.store.bridge_id = id;
                    guard.store.bridge_connected = true;
                    guard.bookmarks.bridge_connected = true;
                    guard.bookmarks.profile_ready = false;
                    guard.bookmarks.session_id = id;
                    guard.bridge_tx = Some(writer);
                    let _ = write_json_line(
                        &mut stream,
                        &DaemonMessage::BridgeSession {
                            accepted: true,
                            session_id: id,
                            profile_id: String::new(),
                            error: None,
                        },
                    );
                    if !guard.subscribers.is_empty() {
                        let _ =
                            guard.send_to_bridge(String::new(), "start_stream".to_string(), None);
                    }
                    guard.broadcast_state();
                    guard.broadcast_bookmarks();
                } else if role == "client" && subscribe {
                    let initial = {
                        let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                        if my_subscriber_id.is_none() {
                            if let Ok(sub) = stream.try_clone() {
                                let _ = sub.set_write_timeout(Some(Duration::from_millis(200)));
                                guard.next_subscriber_id += 1;
                                let sub_id = guard.next_subscriber_id;
                                my_subscriber_id = Some(sub_id);
                                guard.subscribers.push((sub_id, sub));
                            }
                        }
                        let _ =
                            guard.send_to_bridge(String::new(), "start_stream".to_string(), None);
                        guard.store.state_message()
                    };
                    if !write_json_line(&mut stream, &initial) {
                        break;
                    }
                    let bookmarks = {
                        let guard = state.lock().unwrap_or_else(|p| p.into_inner());
                        guard.bookmarks.snapshot_message()
                    };
                    if !write_json_line(&mut stream, &bookmarks) {
                        break;
                    }
                }
            }
            IncomingMessage::Snapshot { players } => {
                let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                guard.store.apply_snapshot(players);
                guard.broadcast_state();
            }
            IncomingMessage::PlayerUpsert { player } => {
                let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                guard.store.apply_upsert(player);
                guard.broadcast_state();
            }
            IncomingMessage::PlayerRemove { id } => {
                let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                if guard.store.remove_player(&id) {
                    guard.broadcast_state();
                }
            }
            IncomingMessage::MusicRequest {
                request_id,
                tab_id,
                frame_id,
                action,
                payload,
            } => {
                if my_bridge_id.is_none() {
                    continue;
                }
                let response = music_store
                    .handle_request(&action, payload)
                    .unwrap_or_else(|err| {
                        serde_json::json!({
                            "success": false,
                            "version": 1,
                            "error": err.to_string()
                        })
                    });
                let message = DaemonMessage::MusicResponse {
                    request_id,
                    tab_id,
                    frame_id,
                    response,
                };
                let result = {
                    let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                    guard.send_message_to_bridge(&message)
                };
                if let Err(err) = result {
                    eprintln!("watchers media: {err}");
                }
            }
            IncomingMessage::BookmarksSnapshot {
                profile_id,
                revision,
                bookmarks,
                folders,
            } => {
                let Some(session_id) = my_bridge_id else {
                    continue;
                };
                let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                if guard
                    .bookmarks
                    .apply_snapshot(profile_id, revision, session_id, bookmarks, folders)
                {
                    guard.broadcast_bookmarks();
                }
            }
            IncomingMessage::BookmarksSnapshotChunk { .. } => {
                // The native host reassembles chunks before forwarding snapshots.
            }
            IncomingMessage::BookmarksApply {
                request_id,
                profile_id,
                session_id,
                operations,
            } => {
                if my_bridge_id.is_some() {
                    continue;
                }
                let response = {
                    let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                    guard.pending_bookmark_requests.retain(|_, pending| {
                        pending.started_at.elapsed() < Duration::from_secs(30 * 60)
                    });
                    let request_fits_native_message_limit =
                        serde_json::to_vec(&DaemonMessage::BookmarksApply {
                            request_id: request_id.clone(),
                            profile_id: profile_id.clone(),
                            session_id,
                            operations: operations.clone(),
                        })
                        .is_ok_and(|encoded| {
                            encoded.len() <= MAX_NATIVE_MESSAGE_BYTES_TO_EXTENSION
                        });
                    let requested_status =
                        if !guard.bookmarks.bridge_connected || !guard.bookmarks.profile_ready {
                            Some(BookmarkOperationStatus::RetryableFailure)
                        } else if my_subscriber_id.is_none() {
                            Some(BookmarkOperationStatus::PermanentFailure)
                        } else if guard.bookmarks.profile_id != profile_id
                            || guard.bookmarks.session_id != session_id
                        {
                            Some(BookmarkOperationStatus::ProfileMismatch)
                        } else if request_id.is_empty()
                            || request_id.len() > 128
                            || operations.is_empty()
                            || operations.len() > 100
                            || operations
                                .iter()
                                .map(|operation| operation.operation_id.as_str())
                                .collect::<HashSet<_>>()
                                .len()
                                != operations.len()
                        {
                            Some(BookmarkOperationStatus::PermanentFailure)
                        } else if operations.iter().any(|operation| {
                            validate_bookmark_operation(operation, &profile_id).is_err()
                        }) || !request_fits_native_message_limit
                        {
                            Some(
                                if operations
                                    .iter()
                                    .any(|operation| operation.profile_id != profile_id)
                                {
                                    BookmarkOperationStatus::ProfileMismatch
                                } else {
                                    BookmarkOperationStatus::PermanentFailure
                                },
                            )
                        } else if guard.pending_bookmark_requests.contains_key(&request_id) {
                            Some(BookmarkOperationStatus::PermanentFailure)
                        } else {
                            None
                        };

                    if let Some(status) = requested_status {
                        Some(DaemonMessage::BookmarksResult {
                            request_id,
                            profile_id: profile_id.clone(),
                            session_id,
                            results: failed_bookmark_results(
                                &operations,
                                &profile_id,
                                status,
                                if status == BookmarkOperationStatus::ProfileMismatch {
                                    "The matching Chrome profile is not active."
                                } else if status == BookmarkOperationStatus::RetryableFailure {
                                    "The Chrome browser bridge is not ready."
                                } else {
                                    "The bookmark request is invalid, duplicated or too large for Chrome Native Messaging."
                                },
                            ),
                        })
                    } else {
                        let Ok(response_stream) = stream.try_clone() else {
                            continue;
                        };
                        let expected = operations
                            .iter()
                            .map(|operation| operation.operation_id.clone())
                            .collect::<HashSet<_>>();
                        guard.pending_bookmark_requests.insert(
                            request_id.clone(),
                            PendingBookmarkRequest {
                                client_id: my_subscriber_id.expect("validated bookmark client"),
                                profile_id: profile_id.clone(),
                                session_id,
                                expected,
                                received: HashSet::new(),
                                response_stream,
                                started_at: std::time::Instant::now(),
                            },
                        );
                        let message = DaemonMessage::BookmarksApply {
                            request_id: request_id.clone(),
                            profile_id: profile_id.clone(),
                            session_id,
                            operations: operations.clone(),
                        };
                        if let Err(error) = guard.send_message_to_bridge(&message) {
                            guard.pending_bookmark_requests.remove(&request_id);
                            Some(DaemonMessage::BookmarksResult {
                                request_id,
                                profile_id: profile_id.clone(),
                                session_id,
                                results: failed_bookmark_results(
                                    &operations,
                                    &profile_id,
                                    BookmarkOperationStatus::RetryableFailure,
                                    &error,
                                ),
                            })
                        } else {
                            None
                        }
                    }
                };
                if let Some(response) = response {
                    let _ = write_json_line(&mut stream, &response);
                }
            }
            IncomingMessage::BookmarksResult {
                request_id,
                profile_id,
                session_id,
                results,
            } => {
                if my_bridge_id != Some(session_id) {
                    continue;
                }
                let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                if guard.bookmarks.session_id != session_id {
                    continue;
                }
                let active_profile_id = guard.bookmarks.profile_id.clone();
                let Some(pending) = guard.pending_bookmark_requests.get_mut(&request_id) else {
                    continue;
                };
                if pending.session_id != session_id {
                    continue;
                }
                let expected_profile_id = pending.profile_id.clone();
                let expected_operations = pending.expected.clone();
                let matching_results = correlate_bookmark_results(
                    &expected_operations,
                    &mut pending.received,
                    &expected_profile_id,
                    &profile_id,
                    &active_profile_id,
                    results,
                );
                if !matching_results.is_empty() {
                    if let Ok(mut response_stream) = pending.response_stream.try_clone() {
                        let _ = write_json_line(
                            &mut response_stream,
                            &DaemonMessage::BookmarksResult {
                                request_id: request_id.clone(),
                                profile_id: expected_profile_id,
                                session_id,
                                results: matching_results,
                            },
                        );
                    }
                }
                let complete = pending.received.len() == pending.expected.len();
                if complete {
                    guard.pending_bookmark_requests.remove(&request_id);
                }
            }
            IncomingMessage::SiteVolumeGet { .. }
            | IncomingMessage::SiteVolumeSet { .. }
            | IncomingMessage::KeyjumpConfigGet { .. }
            | IncomingMessage::KeyjumpConfigSet { .. } => {}
            IncomingMessage::Command { id, action, value } => {
                let result = {
                    let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
                    guard.send_to_bridge(id, action, value)
                };
                if my_bridge_id.is_none() {
                    let ack = match result {
                        Ok(()) => DaemonMessage::Ack {
                            ok: true,
                            error: None,
                        },
                        Err(err) => DaemonMessage::Ack {
                            ok: false,
                            error: Some(err),
                        },
                    };
                    let _ = write_json_line(&mut stream, &ack);
                }
            }
            IncomingMessage::List => {
                let snapshot = {
                    let guard = state.lock().unwrap_or_else(|p| p.into_inner());
                    guard.store.state_message()
                };
                let _ = write_json_line(&mut stream, &snapshot);
            }
            IncomingMessage::Ping => {}
        }
    }

    if let Some(id) = my_bridge_id {
        let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
        if guard.store.bridge_id == id {
            guard.bridge_tx = None;
            guard.clear_bridge_state();
        }
    } else if let Some(sub_id) = my_subscriber_id {
        let mut guard = state.lock().unwrap_or_else(|p| p.into_inner());
        guard.subscribers.retain(|(id, _)| *id != sub_id);
        guard
            .pending_bookmark_requests
            .retain(|_, pending| pending.client_id != sub_id);
        if guard.subscribers.is_empty() && guard.bridge_tx.is_some() {
            let _ = guard.send_to_bridge(String::new(), "stop_stream".to_string(), None);
        }
    }
}

/// Chrome Native Messaging host loop: bridges length-prefixed stdin/stdout JSON
/// with `watchers daemon`'s Unix socket. Reconnects to the daemon automatically if
/// `watchers.service` restarts while Chrome stays open.
pub fn run_bridge() -> i32 {
    if let Err(code) = crate::sync_guard::require_gate_if_configured("watchers") {
        return code;
    }
    let cache: Arc<Mutex<HashMap<String, MediaPlayer>>> = Arc::new(Mutex::new(HashMap::new()));
    let bookmark_cache = Arc::new(Mutex::new(BookmarkCollection::default()));
    let mut bookmark_snapshot_assembler = BookmarkSnapshotAssembler::default();
    let sock_tx: Arc<Mutex<Option<UnixStream>>> = Arc::new(Mutex::new(None));
    let stdout_lock = Arc::new(Mutex::new(std::io::stdout()));

    // Keep trying to connect to `watchers daemon` and relay commands back to Chrome.
    {
        let cache = Arc::clone(&cache);
        let bookmark_cache = Arc::clone(&bookmark_cache);
        let sock_tx = Arc::clone(&sock_tx);
        let stdout_lock = Arc::clone(&stdout_lock);
        thread::spawn(move || loop {
            let path = socket_path();
            if let Ok(mut stream) = UnixStream::connect(&path) {
                let hello = serde_json::json!({ "type": "hello", "role": "bridge" });
                let mut init_payload = format!("{hello}\n");
                let snapshot_players: Vec<MediaPlayer> = {
                    let guard = cache.lock().unwrap_or_else(|p| p.into_inner());
                    let mut list: Vec<MediaPlayer> = guard.values().cloned().collect();
                    list.sort_by(|a, b| {
                        a.tab_id
                            .cmp(&b.tab_id)
                            .then_with(|| a.frame_id.cmp(&b.frame_id))
                            .then_with(|| a.id.cmp(&b.id))
                    });
                    list
                };
                if !snapshot_players.is_empty() {
                    let snap = IncomingMessage::Snapshot {
                        players: snapshot_players,
                    };
                    if let Ok(line) = serde_json::to_string(&snap) {
                        init_payload.push_str(&line);
                        init_payload.push('\n');
                    }
                }
                {
                    let bookmarks = bookmark_cache
                        .lock()
                        .unwrap_or_else(|p| p.into_inner())
                        .clone();
                    let snap = IncomingMessage::BookmarksSnapshot {
                        profile_id: bookmarks.profile_id,
                        revision: bookmarks.revision,
                        bookmarks: bookmarks.bookmarks,
                        folders: bookmarks.folders,
                    };
                    if let Ok(line) = serde_json::to_string(&snap) {
                        init_payload.push_str(&line);
                        init_payload.push('\n');
                    }
                }

                if stream.write_all(init_payload.as_bytes()).is_ok() && stream.flush().is_ok() {
                    if let Ok(read_copy) = stream.try_clone() {
                        {
                            let mut slot = sock_tx.lock().unwrap_or_else(|p| p.into_inner());
                            *slot = Some(stream);
                        }
                        let mut reader = BufReader::new(read_copy);
                        let mut line = String::new();
                        loop {
                            line.clear();
                            match reader.read_line(&mut line) {
                                Ok(0) | Err(_) => break,
                                Ok(_) => {
                                    let trimmed = line.trim();
                                    if trimmed.is_empty() {
                                        continue;
                                    }
                                    let mut out =
                                        stdout_lock.lock().unwrap_or_else(|p| p.into_inner());
                                    if let Err(error) =
                                        write_native_message(&mut *out, trimmed.as_bytes())
                                    {
                                        if error.kind() == std::io::ErrorKind::InvalidInput {
                                            eprintln!("watchers media bridge: skipping native response: {error}");
                                            continue;
                                        }
                                        eprintln!(
                                            "watchers media bridge: native output failed: {error}"
                                        );
                                        break;
                                    }
                                }
                            }
                        }
                        let mut slot = sock_tx.lock().unwrap_or_else(|p| p.into_inner());
                        *slot = None;
                    }
                }
            }
            thread::sleep(Duration::from_secs(1));
        });
    }

    let stdin = std::io::stdin();
    let mut reader = stdin.lock();
    loop {
        match read_native_message(&mut reader) {
            Ok(None) => return 0,
            Ok(Some(bytes)) => {
                let Ok(text) = std::str::from_utf8(&bytes) else {
                    continue;
                };
                let mut socket_message = text.trim().to_string();
                if let Ok(parsed) = serde_json::from_str::<IncomingMessage>(text) {
                    let config_response = match &parsed {
                        IncomingMessage::SiteVolumeGet {
                            request_id,
                            hostname,
                        } => Some(site_volume_response(
                            request_id,
                            hostname,
                            site_volume::get(hostname),
                        )),
                        IncomingMessage::SiteVolumeSet {
                            request_id,
                            hostname,
                            volume,
                        } => Some(site_volume_response(
                            request_id,
                            hostname,
                            site_volume::set(hostname, *volume),
                        )),
                        IncomingMessage::KeyjumpConfigGet { request_id } => {
                            Some(keyjump_config_response(request_id, keyjump_config::get()))
                        }
                        IncomingMessage::KeyjumpConfigSet {
                            request_id,
                            key,
                            value,
                        } => Some(keyjump_config_response(
                            request_id,
                            keyjump_config::set(key, value),
                        )),
                        _ => None,
                    };
                    if let Some(response) = config_response {
                        if let Err(err) = write_native_json(&stdout_lock, &response) {
                            eprintln!("watchers media bridge: could not write configuration response: {err}");
                            return 1;
                        }
                        continue;
                    }

                    if let IncomingMessage::BookmarksSnapshotChunk {
                        profile_id,
                        revision,
                        chunk_index,
                        chunk_count,
                        bookmarks,
                        folders,
                    } = &parsed
                    {
                        let chunk = BookmarkSnapshotChunk {
                            profile_id: profile_id.clone(),
                            revision: *revision,
                            chunk_index: *chunk_index,
                            chunk_count: *chunk_count,
                            bookmarks: bookmarks.clone(),
                            folders: folders.clone(),
                        };
                        let snapshot = match bookmark_snapshot_assembler.push(chunk) {
                            Ok(Some(snapshot)) => snapshot,
                            Ok(None) => continue,
                            Err(error) => {
                                eprintln!("watchers media bridge: {error}");
                                continue;
                            }
                        };
                        socket_message =
                            match serde_json::to_string(&IncomingMessage::BookmarksSnapshot {
                                profile_id: snapshot.profile_id.clone(),
                                revision: snapshot.revision,
                                bookmarks: snapshot.bookmarks.clone(),
                                folders: snapshot.folders.clone(),
                            }) {
                                Ok(message) => message,
                                Err(error) => {
                                    eprintln!(
                                    "watchers media bridge: could not serialize snapshot: {error}"
                                );
                                    continue;
                                }
                            };
                        *bookmark_cache.lock().unwrap_or_else(|p| p.into_inner()) = snapshot;
                    }

                    if let IncomingMessage::BookmarksSnapshot {
                        profile_id,
                        revision,
                        bookmarks,
                        folders,
                    } = &parsed
                    {
                        bookmark_snapshot_assembler.observe_full_snapshot(profile_id, *revision);
                        *bookmark_cache.lock().unwrap_or_else(|p| p.into_inner()) =
                            BookmarkCollection {
                                profile_id: profile_id.clone(),
                                revision: *revision,
                                bookmarks: bookmarks.clone(),
                                folders: folders.clone(),
                            };
                    }

                    let mut guard = cache.lock().unwrap_or_else(|p| p.into_inner());
                    match &parsed {
                        IncomingMessage::Snapshot { players } => {
                            let prev = std::mem::take(&mut *guard);
                            for mut p in players.clone() {
                                if p.frame_data_url.is_none() {
                                    if let Some(old) = prev.get(&p.id) {
                                        if old.url == p.url {
                                            p.frame_data_url = old.frame_data_url.clone();
                                        }
                                    }
                                }
                                guard.insert(p.id.clone(), p);
                            }
                        }
                        IncomingMessage::PlayerUpsert { player } => {
                            let mut p = player.clone();
                            if p.frame_data_url.is_none() {
                                if let Some(old) = guard.get(&p.id) {
                                    if old.url == p.url {
                                        p.frame_data_url = old.frame_data_url.clone();
                                    }
                                }
                            }
                            guard.insert(p.id.clone(), p);
                        }
                        IncomingMessage::PlayerRemove { id } => {
                            guard.remove(id);
                        }
                        _ => {}
                    }
                }

                let mut slot = sock_tx.lock().unwrap_or_else(|p| p.into_inner());
                if let Some(stream) = slot.as_mut() {
                    let mut line = socket_message;
                    line.push('\n');
                    if stream.write_all(line.as_bytes()).is_err() || stream.flush().is_err() {
                        *slot = None;
                    }
                }
            }
            Err(err) => {
                eprintln!("watchers media bridge: stdin error: {err}");
                return 1;
            }
        }
    }
}

fn site_volume_response(
    request_id: &str,
    hostname: &str,
    result: Result<Option<u8>, String>,
) -> serde_json::Value {
    let normalized_hostname =
        site_volume::normalize_hostname(hostname).unwrap_or_else(|_| hostname.to_string());
    match result {
        Ok(volume) => serde_json::json!({
            "type": "site_volume_response",
            "request_id": request_id,
            "hostname": normalized_hostname,
            "volume": volume
        }),
        Err(error) => serde_json::json!({
            "type": "site_volume_response",
            "request_id": request_id,
            "hostname": normalized_hostname,
            "volume": null,
            "error": error
        }),
    }
}

fn keyjump_config_response(
    request_id: &str,
    result: Result<keyjump_config::KeyjumpSettings, String>,
) -> serde_json::Value {
    match result {
        Ok(settings) => serde_json::json!({
            "type": "keyjump_config_response",
            "request_id": request_id,
            "ok": true,
            "options": settings
        }),
        Err(error) => serde_json::json!({
            "type": "keyjump_config_response",
            "request_id": request_id,
            "ok": false,
            "error": error
        }),
    }
}

fn write_native_json(
    stdout_lock: &Arc<Mutex<std::io::Stdout>>,
    message: &serde_json::Value,
) -> std::io::Result<()> {
    let payload = serde_json::to_vec(message)
        .map_err(|err| std::io::Error::new(std::io::ErrorKind::InvalidData, err))?;
    let mut stdout = stdout_lock.lock().unwrap_or_else(|p| p.into_inner());
    write_native_message(&mut *stdout, &payload)
}

pub fn open_menu() -> i32 {
    let binary = env::current_exe()
        .ok()
        .and_then(|exe| exe.parent().map(|dir| dir.join("pie_menu")))
        .filter(|candidate| candidate.is_file())
        .unwrap_or_else(|| PathBuf::from("pie_menu"));

    match Command::new(&binary)
        .arg("media")
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
    {
        Ok(_) => 0,
        Err(err) => {
            eprintln!(
                "watchers: could not launch '{} media': {err}",
                binary.display()
            );
            1
        }
    }
}

fn command_list() -> i32 {
    let path = socket_path();
    let Ok(mut stream) = UnixStream::connect(&path) else {
        eprintln!(
            "watchers media: could not connect to {} (is watchers daemon running?)",
            path.display()
        );
        return 1;
    };
    let _ = stream.set_read_timeout(Some(Duration::from_secs(2)));
    let req = serde_json::to_string(&IncomingMessage::List).unwrap() + "\n";
    if stream.write_all(req.as_bytes()).is_err() || stream.flush().is_err() {
        return 1;
    }
    let mut line = String::new();
    let mut reader = BufReader::new(stream);
    if reader.read_line(&mut line).is_err() {
        return 1;
    }
    print!("{line}");
    0
}

fn command_send(args: &[String]) -> i32 {
    if args.len() < 2 {
        eprintln!("Usage: watchers media cmd <player_id> <action> [value]");
        return 2;
    }
    let id = args[0].clone();
    let action = args[1].clone();
    let value = args.get(2).and_then(|v| v.parse::<f64>().ok());

    let path = socket_path();
    let Ok(mut stream) = UnixStream::connect(&path) else {
        eprintln!(
            "watchers media: could not connect to {} (is watchers daemon running?)",
            path.display()
        );
        return 1;
    };
    let _ = stream.set_read_timeout(Some(Duration::from_secs(2)));
    let req =
        serde_json::to_string(&IncomingMessage::Command { id, action, value }).unwrap() + "\n";
    if stream.write_all(req.as_bytes()).is_err() || stream.flush().is_err() {
        return 1;
    }
    let mut line = String::new();
    let mut reader = BufReader::new(stream);
    if reader.read_line(&mut line).is_ok() && !line.trim().is_empty() {
        println!("{}", line.trim());
    }
    0
}

fn install_host(ext_id: Option<&str>) -> i32 {
    let Some(raw_id) = ext_id.map(str::trim).filter(|s| !s.is_empty()) else {
        eprintln!(
            "Usage: watchers media install-host <chrome-extension-id>

Steps:
  1. Open chrome://extensions in Chrome and enable Developer mode.
  2. Click 'Load unpacked' and select: watchers/chrome-media-extension
  3. Copy the generated 32-character Extension ID and run:
       watchers media install-host <extension-id>"
        );
        return 2;
    };

    let watchers_bin = env::current_exe()
        .ok()
        .filter(|p| p.is_file())
        .unwrap_or_else(|| {
            let home = env::var("HOME").unwrap_or_else(|_| ".".to_string());
            PathBuf::from(home).join(".local/bin/watchers")
        });

    let manifest = serde_json::json!({
        "name": HOST_NAME,
        "description": "Dotfiles watchers browser media bridge",
        "path": watchers_bin.to_string_lossy(),
        "type": "stdio",
        "allowed_origins": [
            format!("chrome-extension://{raw_id}/")
        ]
    });
    let payload = serde_json::to_string_pretty(&manifest).unwrap() + "\n";

    let config_home = env::var("XDG_CONFIG_HOME")
        .ok()
        .filter(|s| !s.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| {
            PathBuf::from(env::var("HOME").unwrap_or_else(|_| ".".to_string())).join(".config")
        });

    let targets = [
        ("google-chrome", true),
        ("chromium", false),
        ("BraveSoftware/Brave-Browser", false),
    ];

    let mut installed = 0;
    for (browser_dir, always_create) in targets {
        let root = config_home.join(browser_dir);
        if !always_create && !root.is_dir() {
            continue;
        }
        let hosts_dir = root.join("NativeMessagingHosts");
        if let Err(err) = fs::create_dir_all(&hosts_dir) {
            eprintln!(
                "watchers media: could not create {}: {err}",
                hosts_dir.display()
            );
            return 1;
        }
        let dest = hosts_dir.join(format!("{HOST_NAME}.json"));
        if let Err(err) = fs::write(&dest, &payload) {
            eprintln!("watchers media: could not write {}: {err}", dest.display());
            return 1;
        }
        println!("Installed Native Messaging manifest: {}", dest.display());
        installed += 1;
    }

    if installed == 0 {
        eprintln!(
            "watchers media: no browser profile directories found under {}",
            config_home.display()
        );
        return 1;
    }
    println!(
        "This registers the browser Native Messaging host only. Install watchers.service with `make -C watchers install` from the repository root."
    );
    0
}

#[cfg(test)]
mod tests {
    use super::{correlate_bookmark_results, BookmarkOperationResult, BookmarkOperationStatus};
    use std::collections::HashSet;

    #[test]
    fn bookmark_results_are_filtered_by_operation_and_profile() {
        let expected = HashSet::from(["op-1".to_string()]);
        let mut received = HashSet::new();
        let results = vec![
            BookmarkOperationResult {
                operation_id: "op-1".into(),
                profile_id: "profile-a".into(),
                status: BookmarkOperationStatus::Applied,
                ..BookmarkOperationResult::default()
            },
            BookmarkOperationResult {
                operation_id: "unexpected".into(),
                profile_id: "profile-a".into(),
                status: BookmarkOperationStatus::Applied,
                ..BookmarkOperationResult::default()
            },
            BookmarkOperationResult {
                operation_id: "op-1".into(),
                profile_id: "profile-b".into(),
                status: BookmarkOperationStatus::Applied,
                ..BookmarkOperationResult::default()
            },
        ];
        let correlated = correlate_bookmark_results(
            &expected,
            &mut received,
            "profile-a",
            "profile-a",
            "profile-a",
            results,
        );
        assert_eq!(correlated.len(), 1);
        assert_eq!(correlated[0].operation_id, "op-1");
    }

    #[test]
    fn a_changed_browser_profile_is_returned_as_mismatch_for_the_request_profile() {
        let expected = HashSet::from(["op-1".to_string()]);
        let mut received = HashSet::new();
        let correlated = correlate_bookmark_results(
            &expected,
            &mut received,
            "profile-a",
            "profile-b",
            "profile-b",
            Vec::new(),
        );
        assert_eq!(correlated.len(), 1);
        assert_eq!(correlated[0].profile_id, "profile-a");
        assert_eq!(correlated[0].operation_id, "op-1");
        assert_eq!(
            correlated[0].status,
            BookmarkOperationStatus::ProfileMismatch
        );
        assert_eq!(received, expected);
    }

    #[test]
    fn partial_and_duplicate_responses_keep_only_new_expected_results() {
        let expected = HashSet::from(["op-1".to_string(), "op-2".to_string()]);
        let mut received = HashSet::new();
        let result = |operation_id: &str| BookmarkOperationResult {
            operation_id: operation_id.into(),
            profile_id: "profile-a".into(),
            status: BookmarkOperationStatus::Applied,
            ..BookmarkOperationResult::default()
        };

        let first = correlate_bookmark_results(
            &expected,
            &mut received,
            "profile-a",
            "profile-a",
            "profile-a",
            vec![result("op-1"), result("op-1"), result("unrelated")],
        );
        assert_eq!(first.len(), 1);
        assert_eq!(first[0].operation_id, "op-1");
        assert_eq!(received.len(), 1);

        let late = correlate_bookmark_results(
            &expected,
            &mut received,
            "profile-a",
            "profile-a",
            "profile-a",
            vec![result("op-1"), result("op-2")],
        );
        assert_eq!(late.len(), 1);
        assert_eq!(late[0].operation_id, "op-2");
        assert_eq!(received, expected);
    }
}
