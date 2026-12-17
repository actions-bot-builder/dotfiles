//! Wire protocol and state store for the browser media hub.
//!
//! Two transports share the same JSON types:
//!   * Chrome Native Messaging (`stdin` / `stdout`, 4-byte native-endian length prefix)
//!   * Local Unix stream socket (`$XDG_RUNTIME_DIR/watchers-media.sock`, newline-delimited JSON)

use std::collections::HashMap;
use std::env;
use std::io::{self, Read, Write};
use std::path::PathBuf;
use std::time::{SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};

pub const HOST_NAME: &str = "com.dotfiles.watchers_media";
const MAX_NATIVE_MESSAGE_BYTES_TO_HOST: usize = 64 * 1024 * 1024;
pub const MAX_NATIVE_MESSAGE_BYTES_TO_EXTENSION: usize = 1024 * 1024;
const PLAYER_VISIBLE_WINDOW_MS: u64 = 30 * 60 * 1000;

/// One URL node from Chrome's bookmark tree. `id` is the profile-local Chrome
/// bookmark id, which is what an operation must target; `url` is not unique.
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct BookmarkNode {
    pub id: String,
    pub parent_id: String,
    pub title: String,
    pub url: String,
    /// Chrome's `dateAdded`, in Unix milliseconds.
    pub date_added_ms: u64,
    /// Chrome's `dateLastUsed`, in Unix milliseconds; zero when never opened.
    pub date_last_used_ms: u64,
    /// Account-backed membership; absent means the API did not expose it.
    pub syncing: Option<bool>,
    /// Chrome's managed restriction enum; absent means not reported.
    pub unmodifiable: Option<String>,
    /// True when the extension serialized Chrome's supported permission metadata.
    pub unmodifiable_known: bool,
    pub folder_type: Option<String>,
    /// Human-readable folder path, using the same separator as the JSON reader.
    pub folder_path: String,
}

/// One folder in Chrome's bookmark tree, used to resolve a create target.
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct BookmarkFolder {
    pub id: String,
    pub parent_id: String,
    pub title: String,
    pub path: String,
}

/// A full view of the browser's bookmark tree, sent by the extension.
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct BookmarkCollection {
    pub profile_id: String,
    pub revision: u64,
    pub bookmarks: Vec<BookmarkNode>,
    pub folders: Vec<BookmarkFolder>,
}

/// One bounded fragment of a large Chrome bookmark snapshot.
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct BookmarkSnapshotChunk {
    pub profile_id: String,
    pub revision: u64,
    pub chunk_index: u32,
    pub chunk_count: u32,
    pub bookmarks: Vec<BookmarkNode>,
    pub folders: Vec<BookmarkFolder>,
}

const MAX_BOOKMARK_SNAPSHOT_CHUNKS: u32 = 16_384;
const MAX_BOOKMARK_SNAPSHOT_BYTES: usize = 64 * 1024 * 1024;

#[derive(Debug)]
struct PendingBookmarkSnapshot {
    profile_id: String,
    revision: u64,
    chunk_count: u32,
    chunks: HashMap<u32, (Vec<BookmarkNode>, Vec<BookmarkFolder>)>,
    bytes: usize,
}

/// Reassembles bounded extension messages before replacing the authoritative tree.
#[derive(Debug, Default)]
pub struct BookmarkSnapshotAssembler {
    pending: Option<PendingBookmarkSnapshot>,
    last_completed: Option<(String, u64)>,
}

impl BookmarkSnapshotAssembler {
    pub fn observe_full_snapshot(&mut self, profile_id: &str, revision: u64) {
        self.pending = None;
        self.last_completed = Some((profile_id.to_string(), revision));
    }

    pub fn push(
        &mut self,
        chunk: BookmarkSnapshotChunk,
    ) -> Result<Option<BookmarkCollection>, String> {
        if chunk.profile_id.is_empty()
            || chunk.profile_id.len() > 128
            || chunk.chunk_count == 0
            || chunk.chunk_count > MAX_BOOKMARK_SNAPSHOT_CHUNKS
            || chunk.chunk_index >= chunk.chunk_count
        {
            return Err("Invalid Chrome bookmark snapshot chunk metadata.".to_string());
        }
        let chunk_bytes = serde_json::to_vec(&chunk)
            .map_err(|error| format!("Could not size Chrome bookmark snapshot chunk: {error}"))?
            .len();
        if chunk_bytes > 1024 * 1024 {
            return Err(
                "Chrome bookmark snapshot chunk exceeds the Native Messaging limit.".into(),
            );
        }

        let replace_pending = self.pending.as_ref().is_none_or(|pending| {
            pending.profile_id != chunk.profile_id || pending.revision != chunk.revision
        });
        if replace_pending {
            if self.pending.as_ref().is_some_and(|pending| {
                pending.profile_id == chunk.profile_id && pending.revision > chunk.revision
            }) {
                return Err("Stale Chrome bookmark snapshot chunk was ignored.".into());
            }
            if self
                .last_completed
                .as_ref()
                .is_some_and(|(profile_id, revision)| {
                    profile_id == &chunk.profile_id && *revision >= chunk.revision
                })
            {
                return Err("Stale Chrome bookmark snapshot chunk was ignored.".into());
            }
            self.pending = Some(PendingBookmarkSnapshot {
                profile_id: chunk.profile_id.clone(),
                revision: chunk.revision,
                chunk_count: chunk.chunk_count,
                chunks: HashMap::new(),
                bytes: 0,
            });
        }

        let pending = self
            .pending
            .as_mut()
            .expect("snapshot assembly was initialized");
        if pending.chunk_count != chunk.chunk_count {
            self.pending = None;
            return Err("Chrome bookmark snapshot chunk count changed mid-snapshot.".into());
        }
        let content = (chunk.bookmarks, chunk.folders);
        if let Some(previous) = pending.chunks.get(&chunk.chunk_index) {
            if previous == &content {
                return Ok(None);
            }
            self.pending = None;
            return Err("Conflicting duplicate Chrome bookmark snapshot chunk.".into());
        }
        pending.bytes = pending.bytes.saturating_add(chunk_bytes);
        if pending.bytes > MAX_BOOKMARK_SNAPSHOT_BYTES {
            self.pending = None;
            return Err("Chrome bookmark snapshot exceeds the reassembly size limit.".into());
        }
        pending.chunks.insert(chunk.chunk_index, content);
        if pending.chunks.len() != pending.chunk_count as usize {
            return Ok(None);
        }

        let pending = self
            .pending
            .take()
            .expect("completed snapshot assembly exists");
        let mut bookmarks = Vec::new();
        let mut folders = Vec::new();
        for index in 0..pending.chunk_count {
            let Some((chunk_bookmarks, chunk_folders)) = pending.chunks.get(&index) else {
                return Err("Chrome bookmark snapshot is missing a chunk.".into());
            };
            bookmarks.extend(chunk_bookmarks.iter().cloned());
            folders.extend(chunk_folders.iter().cloned());
        }
        let snapshot = BookmarkCollection {
            profile_id: pending.profile_id,
            revision: pending.revision,
            bookmarks,
            folders,
        };
        let snapshot_bytes = serde_json::to_vec(&snapshot)
            .map_err(|error| format!("Could not size reassembled bookmark snapshot: {error}"))?
            .len();
        if snapshot_bytes > MAX_BOOKMARK_SNAPSHOT_BYTES {
            return Err("Reassembled Chrome bookmark snapshot exceeds the size limit.".into());
        }
        self.last_completed = Some((snapshot.profile_id.clone(), snapshot.revision));
        Ok(Some(snapshot))
    }
}

#[derive(Debug, Clone, Copy, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum BookmarkAction {
    #[default]
    Create,
    Delete,
}

/// A bookmark operation queued by MyMedia. Delete carries the Chrome id and the
/// creation timestamp observed when the user acted, so a stale operation cannot
/// delete a different bookmark that now happens to sit at the same id.
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default, deny_unknown_fields)]
pub struct BookmarkOperation {
    pub operation_id: String,
    pub profile_id: String,
    pub action: BookmarkAction,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub bookmark_id: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub parent_id: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub url: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub title: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub expected_date_added_ms: Option<u64>,
}

#[derive(Debug, Clone, Copy, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum BookmarkOperationStatus {
    /// Chrome performed the operation, or the delete target was already gone.
    Applied,
    /// A create was previously confirmed, but a later snapshot no longer has it.
    AppliedMissing,
    /// The bookmark id no longer exists; for a delete this is a successful no-op.
    NotFound,
    /// The target no longer matches the snapshot the operation was based on.
    Conflict,
    /// The bridge or browser was temporarily unavailable.
    RetryableFailure,
    /// The request is invalid or Chrome permanently rejected it.
    #[default]
    PermanentFailure,
    /// The operation belongs to a different profile.
    ProfileMismatch,
    /// Chrome may have executed the operation; automatic replay is unsafe.
    OutcomeUnknown,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct BookmarkOperationResult {
    pub operation_id: String,
    pub profile_id: String,
    pub status: BookmarkOperationStatus,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub bookmark: Option<BookmarkNode>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error: Option<String>,
}

pub fn socket_path() -> PathBuf {
    if let Ok(path) = env::var("WATCHERS_MEDIA_SOCK") {
        if !path.is_empty() {
            return PathBuf::from(path);
        }
    }
    if let Ok(runtime) = env::var("XDG_RUNTIME_DIR") {
        if !runtime.is_empty() {
            return PathBuf::from(runtime).join("watchers-media.sock");
        }
    }
    let uid = unsafe { libc::getuid() };
    PathBuf::from(format!("/tmp/watchers-media-{uid}.sock"))
}

#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq)]
#[serde(default)]
pub struct MediaPlayer {
    pub id: String,
    pub tab_id: i64,
    pub frame_id: i64,
    pub window_id: i64,
    pub site: String,
    pub title: String,
    pub artist: String,
    pub url: String,
    pub playing: bool,
    pub paused: bool,
    pub muted: bool,
    pub live: bool,
    pub can_seek: bool,
    pub position: f64,
    pub duration: f64,
    pub last_played_at_ms: u64,
    pub volume: f64,
    pub playback_rate: f64,
    pub width: u32,
    pub height: u32,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub frame_data_url: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub artwork_url: Option<String>,
    pub updated_at_ms: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum IncomingMessage {
    Hello {
        role: String,
        #[serde(default)]
        subscribe: bool,
    },
    Snapshot {
        players: Vec<MediaPlayer>,
    },
    PlayerUpsert {
        player: MediaPlayer,
    },
    PlayerRemove {
        id: String,
    },
    MusicRequest {
        request_id: String,
        tab_id: i64,
        frame_id: i64,
        action: String,
        payload: serde_json::Value,
    },
    SiteVolumeGet {
        request_id: String,
        hostname: String,
    },
    SiteVolumeSet {
        request_id: String,
        hostname: String,
        #[serde(default)]
        volume: Option<u8>,
    },
    KeyjumpConfigGet {
        request_id: String,
    },
    KeyjumpConfigSet {
        request_id: String,
        key: String,
        value: serde_json::Value,
    },
    BookmarksSnapshot {
        #[serde(default)]
        profile_id: String,
        #[serde(default)]
        revision: u64,
        #[serde(default)]
        bookmarks: Vec<BookmarkNode>,
        #[serde(default)]
        folders: Vec<BookmarkFolder>,
    },
    BookmarksSnapshotChunk {
        profile_id: String,
        revision: u64,
        chunk_index: u32,
        chunk_count: u32,
        bookmarks: Vec<BookmarkNode>,
        folders: Vec<BookmarkFolder>,
    },
    BookmarksApply {
        request_id: String,
        #[serde(default)]
        profile_id: String,
        #[serde(default)]
        session_id: u64,
        operations: Vec<BookmarkOperation>,
    },
    BookmarksResult {
        request_id: String,
        #[serde(default)]
        profile_id: String,
        #[serde(default)]
        session_id: u64,
        results: Vec<BookmarkOperationResult>,
    },
    Command {
        #[serde(default)]
        id: String,
        action: String,
        #[serde(default)]
        value: Option<f64>,
    },
    List,
    Ping,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum DaemonMessage {
    State {
        bridge_connected: bool,
        players: Vec<MediaPlayer>,
    },
    Command {
        id: String,
        action: String,
        #[serde(skip_serializing_if = "Option::is_none")]
        value: Option<f64>,
    },
    Ack {
        ok: bool,
        #[serde(skip_serializing_if = "Option::is_none")]
        error: Option<String>,
    },
    MusicResponse {
        request_id: String,
        tab_id: i64,
        frame_id: i64,
        response: serde_json::Value,
    },
    BookmarksSnapshot {
        bridge_connected: bool,
        profile_id: String,
        revision: u64,
        session_id: u64,
        initialized: bool,
        bookmarks: Vec<BookmarkNode>,
        folders: Vec<BookmarkFolder>,
    },
    BookmarksApply {
        request_id: String,
        profile_id: String,
        session_id: u64,
        operations: Vec<BookmarkOperation>,
    },
    BookmarksResult {
        request_id: String,
        profile_id: String,
        session_id: u64,
        results: Vec<BookmarkOperationResult>,
    },
    BridgeSession {
        accepted: bool,
        session_id: u64,
        profile_id: String,
        #[serde(skip_serializing_if = "Option::is_none")]
        error: Option<String>,
    },
}

/// Holds the active browser players in original discovery order and preserves
/// cached frame previews when lightweight updates omit `frame_data_url`.
#[derive(Debug, Default)]
pub struct MediaStore {
    pub bridge_connected: bool,
    pub bridge_id: u64,
    pub players: HashMap<String, MediaPlayer>,
    order_seq: HashMap<String, u64>,
    next_seq: u64,
}

impl MediaStore {
    pub fn clear(&mut self) {
        self.players.clear();
        self.order_seq.clear();
    }

    pub fn apply_snapshot(&mut self, players: Vec<MediaPlayer>) {
        let previous = std::mem::take(&mut self.players);
        let mut seen = HashMap::with_capacity(players.len());
        for mut player in players {
            if player.id.is_empty() {
                continue;
            }
            if player.frame_data_url.is_none() {
                if let Some(prev) = previous.get(&player.id) {
                    if prev.url == player.url {
                        player.frame_data_url = prev.frame_data_url.clone();
                    }
                }
            }
            let seq = match self.order_seq.get(&player.id).copied() {
                Some(existing) => existing,
                None => {
                    self.next_seq += 1;
                    self.next_seq
                }
            };
            seen.insert(player.id.clone(), seq);
            self.players.insert(player.id.clone(), player);
        }
        self.order_seq = seen;
    }

    pub fn apply_upsert(&mut self, mut player: MediaPlayer) {
        if player.id.is_empty() {
            return;
        }
        if player.frame_data_url.is_none() {
            if let Some(prev) = self.players.get(&player.id) {
                if prev.url == player.url {
                    player.frame_data_url = prev.frame_data_url.clone();
                }
            }
        }
        if !self.order_seq.contains_key(&player.id) {
            self.next_seq += 1;
            self.order_seq.insert(player.id.clone(), self.next_seq);
        }
        self.players.insert(player.id.clone(), player);
    }

    pub fn remove_player(&mut self, id: &str) -> bool {
        self.order_seq.remove(id);
        self.players.remove(id).is_some()
    }

    pub fn sorted_players(&self) -> Vec<MediaPlayer> {
        let now_ms = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|duration| duration.as_millis().min(u64::MAX as u128) as u64)
            .unwrap_or(0);
        let mut list: Vec<&MediaPlayer> = self
            .players
            .values()
            .filter(|player| {
                player.last_played_at_ms > 0
                    && player.last_played_at_ms <= now_ms
                    && now_ms - player.last_played_at_ms <= PLAYER_VISIBLE_WINDOW_MS
            })
            .collect();
        list.sort_by(|a, b| {
            let seq_a = self.order_seq.get(&a.id).copied().unwrap_or(u64::MAX);
            let seq_b = self.order_seq.get(&b.id).copied().unwrap_or(u64::MAX);
            seq_a
                .cmp(&seq_b)
                .then_with(|| a.tab_id.cmp(&b.tab_id))
                .then_with(|| a.id.cmp(&b.id))
        });

        // A YouTube document can contain several video elements that report
        // the same page as their source. Keep the card in its discovery
        // position and use the best candidate's real ID for commands.
        let mut visible = Vec::<&MediaPlayer>::with_capacity(list.len());
        let mut youtube_cards = HashMap::new();
        let priority = |player: &MediaPlayer| {
            (
                player.playing,
                u64::from(player.width) * u64::from(player.height),
                player.last_played_at_ms,
                player.updated_at_ms,
            )
        };
        for player in list {
            if player.site == "youtube" && player.tab_id > 0 && !player.url.is_empty() {
                let card = youtube_cards
                    .entry((player.tab_id, player.frame_id, player.url.as_str()))
                    .or_insert(visible.len());
                if let Some(current) = visible.get_mut(*card) {
                    if priority(player) > priority(current) {
                        *current = player;
                    }
                    continue;
                }
            }
            visible.push(player);
        }
        visible.into_iter().cloned().collect()
    }

    pub fn state_message(&self) -> DaemonMessage {
        DaemonMessage::State {
            bridge_connected: self.bridge_connected,
            players: self.sorted_players(),
        }
    }
}

/// The last bookmark tree reported by the extension. Chrome owns the data;
/// this store only lets MyMedia render it and resolve operation targets.
#[derive(Debug, Default)]
pub struct BookmarkStore {
    pub bridge_connected: bool,
    pub profile_ready: bool,
    pub profile_id: String,
    pub revision: u64,
    pub session_id: u64,
    pub initialized: bool,
    pub bookmarks: Vec<BookmarkNode>,
    pub folders: Vec<BookmarkFolder>,
}

impl BookmarkStore {
    pub fn clear(&mut self) {
        self.bridge_connected = false;
        self.profile_ready = false;
    }

    pub fn apply_snapshot(
        &mut self,
        profile_id: String,
        revision: u64,
        session_id: u64,
        bookmarks: Vec<BookmarkNode>,
        folders: Vec<BookmarkFolder>,
    ) -> bool {
        if profile_id.is_empty() || session_id != self.session_id {
            return false;
        }
        if self.initialized && profile_id == self.profile_id && revision < self.revision {
            return false;
        }
        let mut seen = std::collections::HashSet::new();
        self.bookmarks = bookmarks
            .into_iter()
            .filter(|bookmark| {
                !bookmark.id.is_empty()
                    && !bookmark.url.is_empty()
                    && seen.insert(bookmark.id.clone())
            })
            .collect();
        self.bookmarks.sort_by(|a, b| {
            a.folder_path
                .cmp(&b.folder_path)
                .then_with(|| a.title.cmp(&b.title))
                .then_with(|| a.id.cmp(&b.id))
        });

        let mut seen = std::collections::HashSet::new();
        self.folders = folders
            .into_iter()
            .filter(|folder| !folder.id.is_empty() && seen.insert(folder.id.clone()))
            .collect();
        self.folders.sort_by(|a, b| {
            a.path
                .cmp(&b.path)
                .then_with(|| a.title.cmp(&b.title))
                .then_with(|| a.id.cmp(&b.id))
        });
        self.profile_id = profile_id;
        self.revision = revision;
        self.initialized = true;
        self.profile_ready = true;
        true
    }

    pub fn snapshot_message(&self) -> DaemonMessage {
        DaemonMessage::BookmarksSnapshot {
            bridge_connected: self.bridge_connected && self.profile_ready,
            profile_id: self.profile_id.clone(),
            revision: self.revision,
            session_id: self.session_id,
            initialized: self.initialized,
            bookmarks: self.bookmarks.clone(),
            folders: self.folders.clone(),
        }
    }
}

/// Reads one Chrome Native Messaging frame (4-byte native-endian length prefix + payload).
/// Returns `Ok(None)` on clean EOF at a message boundary.
pub fn read_native_message<R: Read>(reader: &mut R) -> io::Result<Option<Vec<u8>>> {
    let mut len_buf = [0u8; 4];
    let mut filled = 0;
    while filled < 4 {
        match reader.read(&mut len_buf[filled..]) {
            Ok(0) if filled == 0 => return Ok(None),
            Ok(0) => {
                return Err(io::Error::new(
                    io::ErrorKind::UnexpectedEof,
                    "truncated native message header",
                ));
            }
            Ok(n) => filled += n,
            Err(err) if err.kind() == io::ErrorKind::Interrupted => continue,
            Err(err) => return Err(err),
        }
    }

    let len = u32::from_ne_bytes(len_buf) as usize;
    if len == 0 {
        return Ok(Some(Vec::new()));
    }
    if len > MAX_NATIVE_MESSAGE_BYTES_TO_HOST {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!("native message exceeds {MAX_NATIVE_MESSAGE_BYTES_TO_HOST} bytes ({len})"),
        ));
    }

    let mut payload = vec![0u8; len];
    reader.read_exact(&mut payload)?;
    Ok(Some(payload))
}

/// Writes one Chrome Native Messaging frame (4-byte native-endian length prefix + payload).
pub fn write_native_message<W: Write>(writer: &mut W, payload: &[u8]) -> io::Result<()> {
    if payload.len() > MAX_NATIVE_MESSAGE_BYTES_TO_EXTENSION {
        return Err(io::Error::new(
            io::ErrorKind::InvalidInput,
            format!("native message exceeds {MAX_NATIVE_MESSAGE_BYTES_TO_EXTENSION} bytes"),
        ));
    }
    let len = u32::try_from(payload.len())
        .map_err(|_| io::Error::new(io::ErrorKind::InvalidInput, "native message too large"))?;
    writer.write_all(&len.to_ne_bytes())?;
    writer.write_all(payload)?;
    writer.flush()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    #[test]
    fn bookmark_operations_round_trip_and_reject_unknown_actions() {
        let operation = BookmarkOperation {
            operation_id: "op-1".into(),
            action: BookmarkAction::Delete,
            bookmark_id: Some("42".into()),
            expected_date_added_ms: Some(1_700_000_000_000),
            ..BookmarkOperation::default()
        };
        let encoded = serde_json::to_string(&operation).unwrap();
        assert_eq!(
            serde_json::from_str::<BookmarkOperation>(&encoded).unwrap(),
            operation
        );
        assert!(serde_json::from_str::<BookmarkOperation>(
            r#"{"operation_id":"bad","action":"move"}"#
        )
        .is_err());
        assert!(serde_json::from_str::<BookmarkOperation>(
            r#"{"operation_id":"op-1","action":"delete","unexpected":true}"#
        )
        .is_err());
    }

    #[test]
    fn bookmark_store_deduplicates_and_sorts_a_snapshot() {
        let mut store = BookmarkStore {
            bridge_connected: true,
            session_id: 7,
            ..BookmarkStore::default()
        };
        store.apply_snapshot(
            "profile-a".into(),
            1,
            7,
            vec![
                BookmarkNode {
                    id: "2".into(),
                    url: "https://b.invalid".into(),
                    title: "B".into(),
                    folder_path: "Z".into(),
                    ..BookmarkNode::default()
                },
                BookmarkNode {
                    id: "1".into(),
                    url: "https://a.invalid".into(),
                    title: "A".into(),
                    folder_path: "A".into(),
                    ..BookmarkNode::default()
                },
                BookmarkNode {
                    id: "1".into(),
                    url: "https://duplicate.invalid".into(),
                    folder_path: "A".into(),
                    ..BookmarkNode::default()
                },
                BookmarkNode {
                    id: "empty-url".into(),
                    ..BookmarkNode::default()
                },
            ],
            vec![
                BookmarkFolder {
                    id: "f2".into(),
                    title: "Z".into(),
                    path: "Z".into(),
                    ..BookmarkFolder::default()
                },
                BookmarkFolder {
                    id: "f1".into(),
                    title: "A".into(),
                    path: "A".into(),
                    ..BookmarkFolder::default()
                },
                BookmarkFolder {
                    id: "f1".into(),
                    title: "duplicate".into(),
                    path: "A".into(),
                    ..BookmarkFolder::default()
                },
            ],
        );

        assert_eq!(store.bookmarks.len(), 2);
        assert_eq!(store.bookmarks[0].id, "1");
        assert_eq!(store.bookmarks[1].id, "2");
        assert_eq!(store.folders.len(), 2);
        assert_eq!(store.folders[0].id, "f1");
        assert_eq!(store.folders[1].id, "f2");
    }

    #[test]
    fn bookmark_store_accepts_empty_trees_and_rejects_stale_profile_sessions() {
        let mut store = BookmarkStore {
            session_id: 17,
            ..BookmarkStore::default()
        };
        assert!(store.apply_snapshot("profile-a".into(), 5, 17, Vec::new(), Vec::new()));
        assert!(store.initialized);
        assert!(store.bookmarks.is_empty());

        assert!(!store.apply_snapshot("profile-a".into(), 4, 17, Vec::new(), Vec::new()));
        assert!(!store.apply_snapshot("profile-a".into(), 6, 16, Vec::new(), Vec::new()));
        assert!(!store.apply_snapshot("".into(), 6, 17, Vec::new(), Vec::new()));
        assert_eq!(store.revision, 5);
        assert_eq!(store.profile_id, "profile-a");
    }

    #[test]
    fn bookmark_snapshot_chunks_reassemble_out_of_order_and_reject_stale_chunks() {
        let mut assembler = BookmarkSnapshotAssembler::default();
        let second = BookmarkSnapshotChunk {
            profile_id: "profile-a".into(),
            revision: 12,
            chunk_index: 1,
            chunk_count: 2,
            bookmarks: vec![BookmarkNode {
                id: "2".into(),
                url: "https://second.invalid".into(),
                ..BookmarkNode::default()
            }],
            ..BookmarkSnapshotChunk::default()
        };
        assert!(assembler.push(second.clone()).unwrap().is_none());
        assert!(assembler.push(second).unwrap().is_none());
        let snapshot = assembler
            .push(BookmarkSnapshotChunk {
                profile_id: "profile-a".into(),
                revision: 12,
                chunk_index: 0,
                chunk_count: 2,
                bookmarks: vec![BookmarkNode {
                    id: "1".into(),
                    url: "https://first.invalid".into(),
                    ..BookmarkNode::default()
                }],
                folders: vec![BookmarkFolder {
                    id: "folder".into(),
                    ..BookmarkFolder::default()
                }],
            })
            .unwrap()
            .unwrap();

        assert_eq!(snapshot.profile_id, "profile-a");
        assert_eq!(snapshot.revision, 12);
        assert_eq!(snapshot.bookmarks.len(), 2);
        assert_eq!(snapshot.bookmarks[0].id, "1");
        assert_eq!(snapshot.bookmarks[1].id, "2");
        assert_eq!(snapshot.folders.len(), 1);
        assert!(assembler
            .push(BookmarkSnapshotChunk {
                profile_id: "profile-a".into(),
                revision: 11,
                chunk_index: 0,
                chunk_count: 1,
                ..BookmarkSnapshotChunk::default()
            })
            .is_err());
    }

    #[test]
    fn native_messaging_framing_round_trips() {
        let msg = br#"{"type":"command","id":"tab_1","action":"pause"}"#;
        let mut wire = Vec::new();
        write_native_message(&mut wire, msg).unwrap();

        let mut cursor = Cursor::new(wire);
        let decoded = read_native_message(&mut cursor).unwrap().unwrap();
        assert_eq!(decoded, msg);
        assert!(read_native_message(&mut cursor).unwrap().is_none());
    }

    #[test]
    fn truncated_header_is_an_error() {
        let mut cursor = Cursor::new(vec![1u8, 2]);
        let err = read_native_message(&mut cursor).unwrap_err();
        assert_eq!(err.kind(), io::ErrorKind::UnexpectedEof);
    }

    #[test]
    fn store_preserves_cached_frame_on_metadata_update() {
        let mut store = MediaStore::default();
        store.apply_upsert(MediaPlayer {
            id: "tab_1_el_0".into(),
            tab_id: 1,
            url: "https://www.youtube.com/watch?v=abc".into(),
            title: "Video A".into(),
            playing: true,
            frame_data_url: Some("data:image/webp;base64,AAAA".into()),
            updated_at_ms: 100,
            ..MediaPlayer::default()
        });

        // Subsequent timeupdate omits frame_data_url
        store.apply_upsert(MediaPlayer {
            id: "tab_1_el_0".into(),
            tab_id: 1,
            url: "https://www.youtube.com/watch?v=abc".into(),
            title: "Video A".into(),
            playing: false,
            paused: true,
            position: 42.5,
            frame_data_url: None,
            updated_at_ms: 200,
            ..MediaPlayer::default()
        });

        let player = store.players.get("tab_1_el_0").unwrap();
        assert_eq!(
            player.frame_data_url.as_deref(),
            Some("data:image/webp;base64,AAAA")
        );
        assert!(player.paused);
    }

    #[test]
    fn store_drops_cached_frame_when_url_changes() {
        let mut store = MediaStore::default();
        store.apply_upsert(MediaPlayer {
            id: "tab_1_el_0".into(),
            url: "https://www.youtube.com/watch?v=abc".into(),
            frame_data_url: Some("data:image/webp;base64,OLD".into()),
            ..MediaPlayer::default()
        });
        store.apply_upsert(MediaPlayer {
            id: "tab_1_el_0".into(),
            url: "https://www.youtube.com/watch?v=xyz".into(),
            frame_data_url: None,
            ..MediaPlayer::default()
        });

        let player = store.players.get("tab_1_el_0").unwrap();
        assert!(player.frame_data_url.is_none());
    }

    #[test]
    fn players_preserve_original_insertion_order_across_play_pause() {
        let recent_playback_ms = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_millis() as u64;
        let mut store = MediaStore::default();
        store.apply_upsert(MediaPlayer {
            id: "first".into(),
            tab_id: 2,
            playing: false,
            last_played_at_ms: recent_playback_ms,
            updated_at_ms: 100,
            ..MediaPlayer::default()
        });
        store.apply_upsert(MediaPlayer {
            id: "second".into(),
            tab_id: 1,
            playing: true,
            last_played_at_ms: recent_playback_ms,
            updated_at_ms: 200,
            ..MediaPlayer::default()
        });

        store.apply_upsert(MediaPlayer {
            id: "first".into(),
            tab_id: 2,
            playing: true,
            last_played_at_ms: recent_playback_ms,
            updated_at_ms: 900,
            ..MediaPlayer::default()
        });
        store.apply_upsert(MediaPlayer {
            id: "second".into(),
            tab_id: 1,
            playing: false,
            last_played_at_ms: recent_playback_ms,
            updated_at_ms: 950,
            ..MediaPlayer::default()
        });

        let sorted = store.sorted_players();
        assert_eq!(sorted[0].id, "first");
        assert_eq!(sorted[1].id, "second");
    }

    #[test]
    fn youtube_duplicates_share_a_card_but_separate_tabs_keep_their_controls() {
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_millis() as u64;
        let video = MediaPlayer {
            id: "old-element".into(),
            site: "youtube".into(),
            tab_id: 1,
            url: "https://www.youtube.com/watch?v=abc".into(),
            paused: true,
            last_played_at_ms: now,
            position: 15.0,
            ..MediaPlayer::default()
        };
        let mut store = MediaStore::default();
        store.apply_snapshot(vec![
            video.clone(),
            MediaPlayer {
                id: "another-tab".into(),
                tab_id: 2,
                ..video.clone()
            },
            MediaPlayer {
                id: "other-frame".into(),
                frame_id: 1,
                ..video.clone()
            },
            MediaPlayer {
                id: "playing-element".into(),
                playing: true,
                paused: false,
                last_played_at_ms: now - 100,
                position: 33.0,
                ..video
            },
        ]);
        let sorted = store.sorted_players();
        assert_eq!(sorted.len(), 3);
        assert_eq!(sorted[0].id, "playing-element");
        assert_eq!(sorted[0].position, 33.0);
        assert_eq!(sorted[1].id, "another-tab");
        assert_eq!(sorted[2].id, "other-frame");

        store.remove_player("playing-element");
        assert_eq!(store.sorted_players()[0].id, "old-element");
    }
}
