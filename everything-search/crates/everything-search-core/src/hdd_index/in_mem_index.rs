//! In-memory contiguous tree index for instant SIMD searches.
//!
//! This is a compact arena, not a `Vec<String>` of paths:
//!
//! * One flat `Vec<Node>` of fixed-size records (32 bytes each, no `Option`
//!   tags and no padding holes) holds every entry.
//! * Directories are nodes too. An entry stores only its own name plus a
//!   `parent` index, so a directory name is stored **once** no matter how many
//!   entries live below it. A lowercased duplicate of every path is not kept.
//! * All names are concatenated in one `Vec<u8>` — no per-name allocation,
//!   pointer or hash-table overhead. A name's length is the gap to the next
//!   node's offset, so the record does not carry one.
//! * Every node carries a character bloom of its full path (own name OR'd with
//!   all ancestors) so a query mask rejects most entries with a single `AND`.
//! * The rare per-entry extras live in side tables keyed by node id: symlink
//!   targets (18k entries in a home tree) and sizes above 4 GiB (none in a
//!   normal tree). `dev`/`ino` are not kept at all: nothing queries them.
//!
//! Full paths are rebuilt into a recycled thread-local buffer while a candidate
//! is tested, and only materialized into owned strings for the rows that are
//! actually returned.

use std::cell::RefCell;
use std::sync::Arc;

use ahash::AHashMap;
use memchr::memmem;
use rayon::prelude::*;
use rusqlite::{params, Connection};

use crate::hdd_index::{FileKind, HddFileRow, HddTypeFilter};
use crate::matching::{
    compute_char_mask, fold_char, fold_str, is_combining_mark, Matcher, PATH_SEPARATOR_MASK,
};

pub type NodeId = u32;

/// `parent` value of the synthetic `/` root.
pub const NO_PARENT: NodeId = u32::MAX;

const NO_SYMLINK: u32 = u32::MAX;
/// Bound candidate ids retained by each parallel query chunk before trimming
/// the final eligible/ranked selection.
const QUERY_MATCH_CHUNK_SIZE: usize = 65_536;
/// Extracted text kept resident with the arena, newest files first.
///
/// The arena only needs metadata for instant path search; text serves `content:`
/// queries, and a PDF/image library can easily be hundreds of MiB. Keeping all
/// of it resident would make the app's footprint several times the index's
/// metadata. Overflow stays in SQLite: the pipeline already runs `rga` over the
/// indexed paths, which reads those files directly, so a capped file is slower
/// to match but never missing from the results.
const MAX_RESIDENT_TEXT_BYTES: usize = 32 * 1024 * 1024;

/// Fixed-size record for one filesystem entry.
///
/// 72 bytes in the first version (two `Option<u64>` device fields, an `mtime`
/// that duplicated `sorttime`, a per-node symlink index and a `u32` name
/// length). Dropping what nothing reads and packing the rest halves it.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct Node {
    /// Parent directory node, [`NO_PARENT`] for the synthetic `/` root.
    pub parent: NodeId,
    /// Byte offset of this entry's name inside `InMemIndex::names`. The name
    /// ends at the next node's offset, so no length is stored.
    pub name_off: u32,
    /// Last modification time, in seconds since the epoch.
    pub mtime: u32,
    /// Newest of mtime/ctime, in seconds; the sort key. Seconds fit a `u32`
    /// until 2106, and every consumer of this value is a timestamp anyway.
    pub sorttime: u32,
    /// Size in bytes, saturating at `u32::MAX`; a larger file's exact size is
    /// in `InMemIndex::large_sizes`.
    pub size: u32,
    /// [`FileKind`] discriminant.
    pub kind: u8,
    pub flags: u8,
    /// Explicit padding to keep the record compact at 24 bytes; the character
    /// bloom lives in the parallel `InMemIndex::blooms` column (SoA) for
    /// tighter cache density during scans.
    pub pad: [u8; 2],
}

/// A directory node created only to hold children, because no row of its own
/// has been seen yet. It must never be returned as a result.
pub const FLAG_PLACEHOLDER: u8 = 1 << 0;

const _: () = assert!(
    std::mem::size_of::<Node>() == 24,
    "Node layout is performance-critical: it must stay padding-free at 24 bytes"
);

#[inline]
fn packed_time(seconds: i64) -> u32 {
    seconds.clamp(0, u32::MAX as i64) as u32
}

#[inline]
fn packed_size(bytes: u64) -> u32 {
    bytes.min(u32::MAX as u64) as u32
}

impl Node {
    #[inline]
    pub fn file_kind(&self) -> FileKind {
        FileKind::from_i32(self.kind as i32)
    }

    #[inline]
    pub fn is_placeholder(&self) -> bool {
        self.flags & FLAG_PLACEHOLDER != 0
    }
}

/// One row whose extracted text may go into the resident budget, keyed so the
/// text can be fetched after the arena knows the node id.
struct PendingText {
    node: NodeId,
    dir_id: i64,
    mtime: i64,
    name: Box<str>,
    bytes: usize,
    sorttime: u32,
}

/// Values shared by real rows and by directory nodes created on demand.
#[derive(Debug, Clone, Copy)]
struct EntryMeta {
    size: u64,
    mtime: i64,
    sorttime: i64,
    kind: FileKind,
    symlink_idx: u32,
}

impl EntryMeta {
    fn empty_dir() -> Self {
        Self {
            size: 0,
            mtime: 0,
            sorttime: 0,
            kind: FileKind::Dir,
            symlink_idx: NO_SYMLINK,
        }
    }
}

#[derive(Debug, Clone)]
pub struct InMemIndex {
    /// Stable per-arena identity for thread-local path-prefix caches. The
    /// scratch buffer holds a clone so an allocator cannot reuse this address
    /// while a stale cache entry still exists.
    arena_identity: Arc<()>,
    /// Node 0 is the synthetic `/` root; all other nodes are entries.
    pub nodes: Vec<Node>,
    /// Character bloom of each node's full path, indexed by `NodeId`.
    pub blooms: Vec<u64>,
    /// All names concatenated; sliced by `Node::name_off`.
    pub names: Vec<u8>,
    /// Unique symlink target strings.
    pub symlink_targets: Vec<String>,
    /// `(node, index into symlink_targets)`, sorted by node id. Only entries
    /// that are symlinks appear, so a normal tree keeps this near-empty.
    pub symlinks: Vec<(NodeId, u32)>,
    /// `(node, exact size)` for the few files larger than `u32::MAX`, sorted by
    /// node id.
    pub large_sizes: Vec<(NodeId, u64)>,
    /// Extracted text of binary entries (OCR images, PDFs), sorted by node id.
    /// Kept out of `Node` so the fixed-size record stays 32 bytes; most nodes
    /// have no text at all.
    pub image_text: Vec<(NodeId, Box<str>)>,
}

/// Reusable per-thread path buffers. Rebuilding a path never allocates once the
/// rayon worker has seen a path of that length.
#[derive(Default)]
struct Scratch {
    chain: Vec<NodeId>,
    raw_prefix: Vec<u8>,
    /// Folded path of directory `dir`, separator included.
    prefix: Vec<u8>,
    path: Vec<u8>,
    dir: Option<NodeId>,
    /// Raw path of directory `raw_dir`, separator included.
    raw_dir_prefix: Vec<u8>,
    raw_dir: Option<NodeId>,
    chain_rhs: Vec<NodeId>,
    path_rhs: Vec<u8>,
    arena_identity: Option<Arc<()>>,
}

impl Scratch {
    #[inline]
    fn ensure_arena_identity(&mut self, arena_identity: &Arc<()>) {
        if self
            .arena_identity
            .as_ref()
            .is_none_or(|identity| !Arc::ptr_eq(identity, arena_identity))
        {
            self.dir = None;
            self.prefix.clear();
            self.raw_dir = None;
            self.raw_dir_prefix.clear();
            self.arena_identity = Some(Arc::clone(arena_identity));
        }
    }
}

impl Default for InMemIndex {
    fn default() -> Self {
        Self {
            arena_identity: Arc::new(()),
            nodes: Vec::new(),
            blooms: Vec::new(),
            names: Vec::new(),
            symlink_targets: Vec::new(),
            symlinks: Vec::new(),
            large_sizes: Vec::new(),
            image_text: Vec::new(),
        }
    }
}

/// Appends `name` to `out` folded like a query: lowercase, no diacritics.
#[inline]
fn push_folded(out: &mut Vec<u8>, name: &str) {
    if name.is_ascii() {
        let start = out.len();
        out.extend_from_slice(name.as_bytes());
        out[start..].make_ascii_lowercase();
    } else {
        for ch in name.chars() {
            if is_combining_mark(ch) {
                continue;
            }
            for lower in ch.to_lowercase() {
                let mut buf = [0u8; 4];
                out.extend_from_slice(fold_char(lower).encode_utf8(&mut buf).as_bytes());
            }
        }
    }
}

#[inline]
fn ascii_contains_ignore_case(haystack: &[u8], needle: &[u8]) -> bool {
    if needle.is_empty() {
        return true;
    }
    if haystack.len() < needle.len() {
        return false;
    }
    let first_lower = needle[0].to_ascii_lowercase();
    let first_upper = needle[0].to_ascii_uppercase();
    let end = haystack.len() - needle.len();
    for i in memchr::memchr2_iter(first_lower, first_upper, haystack) {
        if i > end {
            break;
        }
        if haystack[i..i + needle.len()].eq_ignore_ascii_case(needle) {
            return true;
        }
    }
    false
}

#[inline]
fn content_matches(
    text: &str,
    needles: &[String],
    finders: &[memmem::Finder<'_>],
    case_sensitive: bool,
) -> bool {
    if needles.is_empty() {
        return true;
    }
    if case_sensitive {
        return finders
            .iter()
            .all(|finder| finder.find(text.as_bytes()).is_some());
    }
    let text_is_ascii = text.is_ascii();
    let text_bytes = text.as_bytes();
    let mut lowered: Option<String> = None;
    for needle in needles {
        let needle_is_ascii = needle.is_ascii();
        if text_is_ascii {
            if !needle_is_ascii || !ascii_contains_ignore_case(text_bytes, needle.as_bytes()) {
                return false;
            }
        } else {
            let hay = lowered.get_or_insert_with(|| text.to_lowercase());
            if !hay.contains(needle.as_str()) {
                return false;
            }
        }
    }
    true
}

thread_local! {
    static SCRATCH: RefCell<Scratch> = RefCell::new(Scratch::default());
}

impl InMemIndex {
    /// Number of indexed entries (the synthetic root is not counted).
    #[inline]
    pub fn len(&self) -> usize {
        self.nodes.len().saturating_sub(1)
    }

    #[inline]
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// Rough heap footprint, for diagnostics.
    pub fn heap_bytes(&self) -> usize {
        let nodes = self.nodes.capacity() * std::mem::size_of::<Node>();
        let blooms = self.blooms.capacity() * std::mem::size_of::<u64>();
        let symlink_strings: usize = self
            .symlink_targets
            .iter()
            .map(|target| target.capacity() + std::mem::size_of::<String>())
            .sum::<usize>()
            + self.symlink_targets.capacity() * std::mem::size_of::<String>();
        let symlink_index = self.symlinks.capacity() * std::mem::size_of::<(NodeId, u32)>();
        let large_sizes = self.large_sizes.capacity() * std::mem::size_of::<(NodeId, u64)>();
        let image_text: usize = self
            .image_text
            .iter()
            .map(|(_, text)| text.len())
            .sum::<usize>()
            + self.image_text.capacity() * std::mem::size_of::<(NodeId, Box<str>)>();
        nodes
            + blooms
            + self.names.capacity()
            + symlink_strings
            + symlink_index
            + large_sizes
            + image_text
    }

    #[inline]
    pub fn node(&self, id: NodeId) -> &Node {
        &self.nodes[id as usize]
    }

    /// Bytes of `id`'s own name.
    ///
    /// Names are appended to `names` in node order, so a node's name runs to
    /// the next node's offset; the last node runs to the end of the arena.
    #[inline]
    fn name_bytes(&self, id: NodeId) -> &[u8] {
        let Some(node) = self.nodes.get(id as usize) else {
            return &[];
        };
        let start = node.name_off as usize;
        if start >= self.names.len() {
            return &[];
        }
        let end = match self.nodes.get(id as usize + 1) {
            Some(next) => (next.name_off as usize).min(self.names.len()),
            None => self.names.len(),
        };
        self.names.get(start..end).unwrap_or(&[])
    }

    /// Symlink target for `id`, when the entry is a link.
    #[inline]
    fn symlink_target_for(&self, id: NodeId) -> Option<&str> {
        if self.symlinks.is_empty() {
            return None;
        }
        let index = self
            .symlinks
            .binary_search_by_key(&id, |(node, _)| *node)
            .ok()?;
        self.symlink_targets
            .get(self.symlinks[index].1 as usize)
            .map(String::as_str)
    }

    #[inline]
    fn size_of(&self, id: NodeId, node: &Node) -> u64 {
        if node.size < u32::MAX {
            return node.size as u64;
        }
        self.large_sizes
            .binary_search_by_key(&id, |(node, _)| *node)
            .ok()
            .map(|index| self.large_sizes[index].1)
            .unwrap_or(u32::MAX as u64)
    }

    #[inline]
    pub fn name(&self, id: NodeId) -> &str {
        std::str::from_utf8(self.name_bytes(id)).unwrap_or("")
    }

    /// Reconstruct the full path of `id` into `chain`/`out` without allocating.
    fn build_path(&self, id: NodeId, chain: &mut Vec<NodeId>, out: &mut Vec<u8>) {
        chain.clear();
        let mut current = id;
        loop {
            let node = &self.nodes[current as usize];
            chain.push(current);
            if node.parent == NO_PARENT {
                break;
            }
            current = node.parent;
        }

        out.clear();
        for &node_id in chain.iter().rev() {
            if node_id == 0 {
                continue; // synthetic root: no name of its own
            }
            out.push(b'/');
            out.extend_from_slice(self.name_bytes(node_id));
        }
        if out.is_empty() {
            out.push(b'/');
        }
    }

    /// Folded (lowercased) full path of `id`, reusing the cached folded prefix
    /// of its parent directory.
    ///
    /// Entries are indexed in walk order, so consecutive candidates almost
    /// always share a parent: the expensive ancestor walk and the fold then
    /// happen once per directory instead of once per file.
    fn raw_path<'a>(&self, id: NodeId, scratch: &'a mut Scratch) -> &'a [u8] {
        scratch.ensure_arena_identity(&self.arena_identity);
        let parent = self.nodes[id as usize].parent;
        if parent == NO_PARENT {
            scratch.path.clear();
            scratch.path.push(b'/');
            return &scratch.path;
        }
        if scratch.raw_dir != Some(parent) {
            self.build_path(parent, &mut scratch.chain, &mut scratch.raw_dir_prefix);
            if scratch.raw_dir_prefix.last() != Some(&b'/') {
                scratch.raw_dir_prefix.push(b'/');
            }
            scratch.raw_dir = Some(parent);
        }

        scratch.path.clear();
        scratch.path.extend_from_slice(&scratch.raw_dir_prefix);
        scratch.path.extend_from_slice(self.name_bytes(id));
        &scratch.path
    }

    fn cmp_node_paths(&self, left: NodeId, right: NodeId) -> std::cmp::Ordering {
        if left == right {
            return std::cmp::Ordering::Equal;
        }
        SCRATCH.with(|cell| {
            let mut guarded = cell.borrow_mut();
            let scratch = &mut *guarded;
            self.build_path(left, &mut scratch.chain, &mut scratch.path);
            self.build_path(right, &mut scratch.chain_rhs, &mut scratch.path_rhs);
            scratch.path.cmp(&scratch.path_rhs)
        })
    }

    fn folded_path<'a>(&self, id: NodeId, scratch: &'a mut Scratch) -> &'a [u8] {
        scratch.ensure_arena_identity(&self.arena_identity);
        let parent = self.nodes[id as usize].parent;
        if scratch.dir != Some(parent) {
            self.build_path(parent, &mut scratch.chain, &mut scratch.raw_prefix);
            scratch.prefix.clear();
            // Fold the prefix too: a file must not be reachable while its
            // directory is not.
            push_folded(
                &mut scratch.prefix,
                &String::from_utf8_lossy(&scratch.raw_prefix),
            );
            if scratch.prefix.last() != Some(&b'/') {
                scratch.prefix.push(b'/');
            }
            scratch.dir = Some(parent);
        }

        scratch.path.clear();
        let (prefix, path) = (&scratch.prefix, &mut scratch.path);
        path.extend_from_slice(prefix);
        push_folded(path, self.name(id));
        &scratch.path
    }

    /// Owned full path, for the handful of rows that leave the index.
    pub fn full_path(&self, id: NodeId) -> String {
        let mut scratch = Scratch::default();
        self.build_path(id, &mut scratch.chain, &mut scratch.path);
        String::from_utf8(scratch.path).unwrap_or_default()
    }

    /// Visit searchable file rows without materializing a second copy of all
    /// paths. Returning `false` stops the walk early.
    pub fn visit_file_rows(&self, mut visitor: impl FnMut(HddFileRow) -> bool) -> bool {
        for id in 1..self.nodes.len() as NodeId {
            let node = &self.nodes[id as usize];
            if node.is_placeholder()
                || !matches!(
                    node.file_kind(),
                    FileKind::File | FileKind::Hardlink | FileKind::Symlink
                )
            {
                continue;
            }
            if !visitor(self.to_hdd_row(id)) {
                return false;
            }
        }
        true
    }

    fn push_root(&mut self) -> NodeId {
        self.nodes.push(Node {
            parent: NO_PARENT,
            name_off: 0,
            mtime: 0,
            sorttime: 0,
            size: 0,
            kind: FileKind::Dir as u8,
            flags: 0,
            pad: [0, 0],
        });
        self.blooms.push(0);
        0
    }

    /// Moves the per-entry extras out of the fixed-size record.
    #[inline]
    fn record_side_data(&mut self, id: NodeId, meta: &EntryMeta) {
        if meta.symlink_idx != NO_SYMLINK {
            self.symlinks.push((id, meta.symlink_idx));
        }
        if meta.size > u32::MAX as u64 {
            self.large_sizes.push((id, meta.size));
        }
    }

    fn push_node(&mut self, parent: NodeId, name: &str, meta: &EntryMeta) -> NodeId {
        let name_off = self.names.len() as u32;
        self.names.extend_from_slice(name.as_bytes());

        // A child always adds one separator to the path; names never contain
        // one, so it has to be folded in here.
        let (parent_bloom, separator) = if parent == NO_PARENT {
            (0, 0)
        } else {
            (self.blooms[parent as usize], PATH_SEPARATOR_MASK)
        };

        self.nodes.push(Node {
            parent,
            name_off,
            mtime: packed_time(meta.mtime),
            sorttime: packed_time(meta.sorttime),
            size: packed_size(meta.size),
            kind: meta.kind as u8,
            flags: 0,
            pad: [0, 0],
        });
        self.blooms
            .push(parent_bloom | separator | compute_char_mask(name));

        let id = (self.nodes.len() - 1) as NodeId;
        self.record_side_data(id, meta);
        id
    }

    /// Fill in a directory node that was created as a placeholder when one of
    /// its children was indexed first.
    fn fill_node(&mut self, id: NodeId, meta: &EntryMeta) {
        let node = &mut self.nodes[id as usize];
        node.size = packed_size(meta.size);
        node.mtime = packed_time(meta.mtime);
        node.sorttime = packed_time(meta.sorttime);
        node.kind = meta.kind as u8;
        node.flags &= !FLAG_PLACEHOLDER;
        self.record_side_data(id, meta);
    }

    /// Return the node for directory `dir`, creating any missing ancestors.
    fn ensure_dir(&mut self, dirs: &mut AHashMap<String, NodeId>, dir: &str) -> NodeId {
        if let Some(&id) = dirs.get(dir) {
            return id;
        }

        let trimmed = dir.trim_end_matches('/');
        if trimmed.is_empty() {
            return 0; // "/"
        }

        let (parent_key, name) = match trimmed.rfind('/') {
            Some(0) => ("/", &trimmed[1..]),
            Some(idx) => (&trimmed[..idx], &trimmed[idx + 1..]),
            None => ("/", trimmed),
        };

        let parent = self.ensure_dir(dirs, parent_key);
        let id = self.push_node(parent, name, &EntryMeta::empty_dir());
        self.nodes[id as usize].flags |= FLAG_PLACEHOLDER;
        dirs.insert(dir.to_string(), id);
        id
    }

    /// Load all non-deleted rows from SQLite into RAM in a single pass.
    ///
    /// Extracted text is joined on the path *and* the mtime the text was read
    /// from, so a rewritten image or PDF never serves text from its previous
    /// contents. Only [`MAX_RESIDENT_TEXT_BYTES`] of it is kept, newest files
    /// first; the rest stays in SQLite for `rga`.
    pub fn load_from_db(conn: &Connection) -> Result<Self, rusqlite::Error> {
        Self::load_from_db_with_text_budget(conn, MAX_RESIDENT_TEXT_BYTES)
    }

    fn load_from_db_with_text_budget(
        conn: &Connection,
        text_budget: usize,
    ) -> Result<Self, rusqlite::Error> {
        // Ordered by directory: consecutive rows then share a parent, which is
        // what the `last_dir` cache below relies on. The directory join is an
        // index seek on `hdd_dirs.id`.
        //
        // Text is not read here: only its length, which decides what fits the
        // budget. The kept rows are fetched individually afterwards, so the
        // text of a discarded file is never held in memory.
        let mut stmt = conn.prepare(
            "SELECT d.path, f.name, f.size, f.mtime, f.sorttime, f.kind,
                    f.symlink_target, f.dir_id, i.mtime,
                    LENGTH(CAST(i.text AS BLOB))
             FROM hdd_files f
             JOIN hdd_dirs d ON d.id = f.dir_id
             LEFT JOIN hdd_images i
                    ON i.dir_id = f.dir_id AND i.name = f.name AND i.mtime = f.mtime
             WHERE f.deleted = 0
             ORDER BY f.dir_id",
        )?;

        let mut index = InMemIndex::default();
        index.push_root();

        // Full directory path -> node. Only alive during the load.
        let mut dirs: AHashMap<String, NodeId> = AHashMap::with_capacity(1 << 16);
        dirs.insert("/".to_string(), 0);
        // Consecutive rows almost always share a dir_id.
        let mut last_dir: Option<(i64, NodeId)> = None;
        let mut full_path_key = String::new();
        // Rows with extracted text, resolved to texts after the arena exists.
        let mut pending_text: Vec<PendingText> = Vec::new();

        let mut rows = stmt.query([])?;
        while let Some(row) = rows.next()? {
            // Keep SQLite's row-backed strings borrowed until they are copied
            // into the arena. Allocating two temporary Strings for every file
            // row during startup materially increases allocator churn and peak
            // RSS.
            let dir = row.get_ref(0)?.as_str()?;
            let name = row.get_ref(1)?.as_str()?;
            let kind = FileKind::from_i32(row.get(5)?);
            let symlink_target = row.get_ref(6)?.as_str()?;
            let dir_id: i64 = row.get(7)?;
            let text_mtime: Option<i64> = row.get(8)?;
            let text_len: Option<i64> = row.get(9)?;

            let parent = match last_dir {
                Some((cached_dir_id, id)) if cached_dir_id == dir_id => id,
                _ => {
                    let id = index.ensure_dir(&mut dirs, dir);
                    last_dir = Some((dir_id, id));
                    id
                }
            };

            let symlink_idx = if symlink_target.is_empty() {
                NO_SYMLINK
            } else {
                index.symlink_targets.push(symlink_target.to_owned());
                (index.symlink_targets.len() - 1) as u32
            };

            let meta = EntryMeta {
                size: row.get::<_, i64>(2)? as u64,
                mtime: row.get(3)?,
                sorttime: row.get(4)?,
                kind,
                symlink_idx,
            };

            let existing = if kind.is_dir_like() {
                join_path(dir, name, &mut full_path_key);
                dirs.get(&full_path_key).copied()
            } else {
                None
            };

            let node_id = match existing {
                // A directory that was already created because one of its
                // children was indexed first: keep the node, fill in metadata.
                Some(id) => {
                    index.fill_node(id, &meta);
                    id
                }
                None => {
                    let id = index.push_node(parent, name, &meta);
                    if kind.is_dir_like() {
                        join_path(dir, name, &mut full_path_key);
                        dirs.insert(full_path_key.clone(), id);
                    }
                    id
                }
            };

            if let (Some(mtime), Some(bytes)) = (text_mtime, text_len) {
                // An empty text is the cached "read, nothing to match" row: it
                // has nothing to offer a content query.
                if bytes > 0 {
                    pending_text.push(PendingText {
                        node: node_id,
                        dir_id,
                        mtime,
                        name: name.into(),
                        bytes: bytes as usize,
                        sorttime: index.nodes[node_id as usize].sorttime,
                    });
                }
            }
        }
        drop(rows);
        drop(stmt);

        // Rows arrive in database order; keep the id-sorted invariant that
        // `image_text_for`, `symlink_target_for` and `size_of` binary-search on.
        index.symlinks.sort_unstable_by_key(|(id, _)| *id);
        index.symlinks.dedup_by_key(|(id, _)| *id);
        index.large_sizes.sort_unstable_by_key(|(id, _)| *id);
        index.large_sizes.dedup_by_key(|(id, _)| *id);

        let total_text_bytes: usize = pending_text.iter().map(|text| text.bytes).sum();
        if total_text_bytes > text_budget {
            // Newest first: a document read this week is the one a content
            // query is most likely after. Ties resolve by node id so a reload
            // keeps the same selection.
            pending_text.sort_unstable_by(|left, right| {
                right
                    .sorttime
                    .cmp(&left.sorttime)
                    .then_with(|| right.node.cmp(&left.node))
            });
        }
        let mut text_bytes = 0usize;
        let mut kept_text: Vec<PendingText> = Vec::new();
        for text in pending_text {
            if text_bytes + text.bytes <= text_budget {
                text_bytes += text.bytes;
                kept_text.push(text);
            }
        }
        // Fetch in `hdd_images`'s WITHOUT ROWID primary-key order `(dir_id, name)`
        // for B-tree locality, then sort back by node id for binary search.
        kept_text.sort_unstable_by(|left, right| {
            left.dir_id
                .cmp(&right.dir_id)
                .then_with(|| left.name.cmp(&right.name))
        });
        let kept_text_files = kept_text.len();

        if !kept_text.is_empty() {
            let mut fetch = conn.prepare_cached(
                "SELECT text FROM hdd_images WHERE dir_id = ?1 AND name = ?2 AND mtime = ?3",
            )?;
            for text in kept_text {
                // A concurrent write may have replaced the row between the two
                // reads; the next arena reload picks the new text up.
                if let Ok(body) = fetch
                    .query_row(params![text.dir_id, &*text.name, text.mtime], |row| {
                        row.get::<_, String>(0)
                    })
                {
                    if !body.is_empty() {
                        index.image_text.push((text.node, body.into_boxed_str()));
                    }
                }
            }
            index.image_text.sort_unstable_by_key(|(node, _)| *node);
        }

        // Growth doubles a large Vec, so a 1.3M-row load used to keep ~1.6x the
        // entries and name bytes it can ever use. Give the spare capacity back:
        // this is resident memory for the whole session.
        index.nodes.shrink_to_fit();
        index.blooms.shrink_to_fit();
        index.names.shrink_to_fit();
        index.symlink_targets.shrink_to_fit();
        index.symlinks.shrink_to_fit();
        index.large_sizes.shrink_to_fit();
        index.image_text.shrink_to_fit();

        let index_bytes = index.heap_bytes() - text_bytes;
        tracing::debug!(
            "In-memory HDD index: {} entries, {} name bytes, ~{} MiB ({} MiB metadata + {} MiB text)",
            index.len(),
            index.names.len(),
            index.heap_bytes() / (1024 * 1024),
            index_bytes / (1024 * 1024),
            text_bytes / (1024 * 1024)
        );
        if total_text_bytes > text_bytes {
            tracing::info!(
                "Resident text capped at {} MiB: kept the {kept_text_files} newest files ({} of {} MiB); the rest stays on disk for rga",
                text_budget / (1024 * 1024),
                text_bytes / (1024 * 1024),
                total_text_bytes / (1024 * 1024)
            );
        }

        Ok(index)
    }

    #[inline]
    pub fn to_hdd_row(&self, id: NodeId) -> HddFileRow {
        let node = &self.nodes[id as usize];
        let full_path = self.full_path(id);
        let name = std::str::from_utf8(self.name_bytes(id))
            .unwrap_or("")
            .to_string();

        // The name sits at the end of the path, right after its separator.
        let dir_len = full_path.len().saturating_sub(name.len());
        let dir = if dir_len > 1 {
            full_path[..dir_len - 1].to_string()
        } else {
            "/".to_string()
        };

        HddFileRow {
            dir,
            name,
            full_path,
            size: self.size_of(id, node),
            mtime: node.mtime as i64,
            sorttime: node.sorttime as i64,
            kind: node.file_kind(),
            symlink_target: self.symlink_target_for(id).unwrap_or_default().to_string(),
            // Not carried by the arena: nothing searches on them, and the
            // device check in `filter_hdd_results` trusts indexed rows.
            dev: None,
            ino: None,
        }
    }

    /// Scans the arena for `tokens`/`basename_groups`, newest first.
    ///
    /// A `content_pattern` restricts the result to entries whose extracted
    /// text (image OCR, PDF text layer) contains every word of the pattern.
    /// Entries without text are rejected, because a content query cannot
    /// match them.
    #[allow(clippy::too_many_arguments)]
    pub fn query_index(
        &self,
        tokens: &[String],
        basename_groups: &[Vec<String>],
        extensions: &[String],
        type_filter: HddTypeFilter,
        fuzzy: bool,
        case_sensitive: bool,
        limit: usize,
        content_pattern: Option<&str>,
    ) -> Vec<HddFileRow> {
        self.query_index_ranked_paths(
            tokens,
            basename_groups,
            extensions,
            type_filter,
            fuzzy,
            case_sensitive,
            limit,
            content_pattern,
            |_| true,
            |_, _| (false, false),
        )
        .0
    }

    /// Like [`query_index`], but applies current eligibility and ranking while
    /// selecting the bounded top-K. The returned count is the complete number
    /// of eligible matcher hits, independent of `limit`.
    #[allow(clippy::too_many_arguments)]
    pub fn query_index_ranked<E, R>(
        &self,
        tokens: &[String],
        basename_groups: &[Vec<String>],
        extensions: &[String],
        type_filter: HddTypeFilter,
        fuzzy: bool,
        case_sensitive: bool,
        limit: usize,
        content_pattern: Option<&str>,
        eligible: E,
        rank: R,
    ) -> (Vec<HddFileRow>, usize)
    where
        E: Fn(&HddFileRow) -> bool + Sync,
        R: Fn(&HddFileRow) -> (bool, bool) + Sync,
    {
        self.query_index_ranked_inner(
            tokens,
            basename_groups,
            extensions,
            type_filter,
            fuzzy,
            case_sensitive,
            limit,
            content_pattern,
            |id, _| eligible(&self.to_hdd_row(id)),
            |id, _, _| rank(&self.to_hdd_row(id)),
        )
    }

    /// Like [`query_index_ranked`], but passes borrowed path and basename slices
    /// from thread-local scratch so only the winning `<= limit` nodes ever
    /// materialize owned `HddFileRow`s.
    #[allow(clippy::too_many_arguments)]
    pub fn query_index_ranked_paths<E, R>(
        &self,
        tokens: &[String],
        basename_groups: &[Vec<String>],
        extensions: &[String],
        type_filter: HddTypeFilter,
        fuzzy: bool,
        case_sensitive: bool,
        limit: usize,
        content_pattern: Option<&str>,
        eligible: E,
        rank: R,
    ) -> (Vec<HddFileRow>, usize)
    where
        E: Fn(&str) -> bool + Sync,
        R: Fn(&str, &str) -> (bool, bool) + Sync,
    {
        self.query_index_ranked_inner(
            tokens,
            basename_groups,
            extensions,
            type_filter,
            fuzzy,
            case_sensitive,
            limit,
            content_pattern,
            |_, path| eligible(path),
            |_, path, basename| rank(path, basename),
        )
    }

    #[allow(clippy::too_many_arguments)]
    fn query_index_ranked_inner<E, R>(
        &self,
        tokens: &[String],
        basename_groups: &[Vec<String>],
        extensions: &[String],
        type_filter: HddTypeFilter,
        fuzzy: bool,
        case_sensitive: bool,
        limit: usize,
        content_pattern: Option<&str>,
        eligible: E,
        rank: R,
    ) -> (Vec<HddFileRow>, usize)
    where
        E: Fn(NodeId, &str) -> bool + Sync,
        R: Fn(NodeId, &str, &str) -> (bool, bool) + Sync,
    {
        if self.is_empty() {
            return (vec![], 0);
        }

        let content_needles: Vec<String> = content_pattern
            .map(|pattern| {
                pattern
                    .split_whitespace()
                    .map(|word| {
                        let word = word.trim_matches('"');
                        if case_sensitive {
                            word.to_owned()
                        } else {
                            word.to_lowercase()
                        }
                    })
                    .filter(|word| !word.is_empty())
                    .collect()
            })
            .unwrap_or_default();
        let filter_content = content_pattern.is_some();
        let content_finders: Vec<memmem::Finder<'_>> = if case_sensitive {
            content_needles
                .iter()
                .map(|needle| memmem::Finder::new(needle.as_bytes()))
                .collect()
        } else {
            Vec::new()
        };

        let clean_tokens_lower: Vec<String> = tokens
            .iter()
            .chain(basename_groups.iter().flatten())
            .map(|t| {
                // Match Matcher::new's path_identity encoding so literal `~`
                // queries match `~~`-escaped arena paths.
                let mut s = fold_str(&crate::path_identity::encode_text(t));
                if s.starts_with('/') {
                    s.remove(0);
                }
                if s.ends_with('/') && !s.is_empty() {
                    s.pop();
                }
                s
            })
            .filter(|s| !s.is_empty())
            .collect();

        // Substring finders are only valid for literal, case-insensitive
        // matching. Fuzzy queries are subsequences and case-sensitive queries
        // need the original path bytes, so both rely on the matcher alone.
        let use_finders = !fuzzy && !case_sensitive;
        let finders: Vec<memmem::Finder<'_>> = if use_finders {
            clean_tokens_lower
                .iter()
                .map(|t| memmem::Finder::new(t.as_bytes()))
                .collect()
        } else {
            Vec::new()
        };

        let raw_query = tokens.join(" ");
        let matcher = Matcher::new(
            &raw_query,
            tokens.to_vec(),
            basename_groups.to_vec(),
            fuzzy,
            case_sensitive,
        )
        .with_extensions(extensions);
        let use_folded_path = !case_sensitive && !matcher.requires_original_path();
        let finders_are_exact = use_folded_path
            && use_finders
            && basename_groups.is_empty()
            && extensions.is_empty()
            && tokens
                .iter()
                .all(|t| !t.starts_with('/') && !t.ends_with('/'));
        let query_mask = matcher.query_mask();

        let nodes = &self.nodes;
        let blooms = &self.blooms;
        let matches_candidate = |id: NodeId, node: &Node| {
            // Skip the synthetic root and ancestor-only directory nodes: they
            // carry no indexed row, so they are not results.
            if id == 0 || node.is_placeholder() {
                return false;
            }

            let is_dir_like = node.file_kind().is_dir_like();
            match type_filter {
                HddTypeFilter::File if is_dir_like => return false,
                HddTypeFilter::Dir if !is_dir_like => return false,
                _ => {}
            }

            if matcher.is_match_all() {
                return true;
            }

            SCRATCH.with(|cell| {
                let mut guarded = cell.borrow_mut();
                let scratch = &mut *guarded;
                let path_bytes = if !use_folded_path {
                    self.raw_path(id, scratch)
                } else {
                    self.folded_path(id, scratch)
                };
                let Ok(path) = std::str::from_utf8(path_bytes) else {
                    return false;
                };

                if use_folded_path {
                    for finder in &finders {
                        if finder.find(path.as_bytes()).is_none() {
                            return false;
                        }
                    }
                    if finders_are_exact {
                        return true;
                    }
                }

                matcher.matches(path)
            })
        };
        type RankedNode = (NodeId, bool, bool, u32);
        let compare = |left: &RankedNode, right: &RankedNode| {
            left.1
                .cmp(&right.1)
                .then_with(|| right.2.cmp(&left.2))
                .then_with(|| right.3.cmp(&left.3))
                .then_with(|| self.cmp_node_paths(left.0, right.0))
        };
        let buffer_limit = limit
            .saturating_mul(16)
            .clamp(4_096, QUERY_MATCH_CHUNK_SIZE);
        let evaluate_candidate = |id: NodeId,
                                  node: &Node,
                                  matched: &mut Vec<RankedNode>,
                                  eligible_count: &mut usize| {
            if !matches_candidate(id, node) {
                return;
            }
            let decision = SCRATCH.with(|cell| {
                let mut guarded = cell.borrow_mut();
                let scratch = &mut *guarded;
                let path_bytes = self.raw_path(id, scratch);
                let Ok(path_str) = std::str::from_utf8(path_bytes) else {
                    return None;
                };
                if !eligible(id, path_str) {
                    return None;
                }
                if limit == 0 {
                    return Some((false, false));
                }
                let basename = self.name(id);
                Some(rank(id, path_str, basename))
            });

            if let Some((deprioritized, match_priority)) = decision {
                *eligible_count += 1;
                if limit == 0 {
                    return;
                }
                matched.push((id, deprioritized, match_priority, node.sorttime));
            }

            if limit > 0 && matched.len() >= buffer_limit && matched.len() > limit {
                matched.select_nth_unstable_by(limit - 1, &compare);
                matched.truncate(limit);
            }
        };
        let merge_chunks = |(mut left, left_count): (Vec<RankedNode>, usize),
                            (mut right, right_count): (Vec<RankedNode>, usize)| {
            left.append(&mut right);
            if limit > 0 && left.len() > limit {
                left.select_nth_unstable_by(limit - 1, &compare);
                left.truncate(limit);
            }
            (left, left_count + right_count)
        };
        let (mut matched_indices, total_eligible): (Vec<RankedNode>, usize) = if filter_content {
            if self.image_text.is_empty() {
                return (vec![], 0);
            }
            self.image_text
                .par_chunks(256)
                .map(|chunk| {
                    let mut matched = Vec::with_capacity(limit.min(buffer_limit));
                    let mut eligible_count = 0;
                    for (id, text) in chunk {
                        let (Some(node), Some(&bloom)) =
                            (nodes.get(*id as usize), blooms.get(*id as usize))
                        else {
                            continue;
                        };
                        if query_mask != 0 && (bloom & query_mask) != query_mask {
                            continue;
                        }
                        if *id == 0 || node.is_placeholder() {
                            continue;
                        }
                        let is_dir_like = node.file_kind().is_dir_like();
                        match type_filter {
                            HddTypeFilter::File if is_dir_like => continue,
                            HddTypeFilter::Dir if !is_dir_like => continue,
                            _ => {}
                        }
                        if !content_matches(text, &content_needles, &content_finders, case_sensitive)
                        {
                            continue;
                        }
                        evaluate_candidate(*id, node, &mut matched, &mut eligible_count);
                    }
                    (matched, eligible_count)
                })
                .reduce(|| (Vec::new(), 0), merge_chunks)
        } else if query_mask != 0 {
            blooms
                .par_chunks(QUERY_MATCH_CHUNK_SIZE)
                .enumerate()
                .map(|(chunk_index, bloom_chunk)| {
                    let mut matched = Vec::with_capacity(limit.min(buffer_limit));
                    let mut eligible_count = 0;
                    let base = chunk_index * QUERY_MATCH_CHUNK_SIZE;
                    for (offset, &bloom) in bloom_chunk.iter().enumerate() {
                        if (bloom & query_mask) != query_mask {
                            continue;
                        }
                        let id = (base + offset) as NodeId;
                        evaluate_candidate(
                            id,
                            &nodes[id as usize],
                            &mut matched,
                            &mut eligible_count,
                        );
                    }
                    (matched, eligible_count)
                })
                .reduce(|| (Vec::new(), 0), merge_chunks)
        } else {
            nodes
                .par_chunks(QUERY_MATCH_CHUNK_SIZE)
                .enumerate()
                .map(|(chunk_index, chunk)| {
                    let mut matched = Vec::with_capacity(limit.min(buffer_limit));
                    let mut eligible_count = 0;
                    let base = chunk_index * QUERY_MATCH_CHUNK_SIZE;
                    for (offset, node) in chunk.iter().enumerate() {
                        let id = (base + offset) as NodeId;
                        evaluate_candidate(id, node, &mut matched, &mut eligible_count);
                    }
                    (matched, eligible_count)
                })
                .reduce(|| (Vec::new(), 0), merge_chunks)
        };

        if matched_indices.is_empty() {
            return (vec![], total_eligible);
        }
        matched_indices.sort_unstable_by(&compare);
        let rows = matched_indices
            .into_iter()
            .map(|(id, _, _, _)| self.to_hdd_row(id))
            .collect();
        (rows, total_eligible)
    }
}

/// `dir` + `/` + `name` into `out`, without the trailing slash a bare root
/// already carries.
fn join_path(dir: &str, name: &str, out: &mut String) {
    out.clear();
    if dir == "/" {
        out.push('/');
        out.push_str(name);
    } else if dir.ends_with('/') {
        out.push_str(dir);
        out.push_str(name);
    } else {
        out.push_str(dir);
        out.push('/');
        out.push_str(name);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hdd_index::{crawl_root_with_excludes, open_db};
    use tempfile::tempdir;

    fn build_index(tree_path: &std::path::Path) -> (InMemIndex, tempfile::TempDir) {
        let db_dir = tempdir().unwrap();
        let db_path = db_dir.path().join("test_inmem.db");
        let conn = open_db(&db_path).unwrap();
        crawl_root_with_excludes(&conn, tree_path.to_str().unwrap(), &[], &[]).unwrap();
        (InMemIndex::load_from_db(&conn).unwrap(), db_dir)
    }

    fn find_row<'a>(rows: &'a [HddFileRow], suffix: &str) -> &'a HddFileRow {
        rows.iter()
            .find(|row| row.full_path.ends_with(suffix))
            .unwrap_or_else(|| panic!("no result ending with {suffix}: {rows:?}"))
    }

    /// Brute-force reference: run the matcher over every indexed path.
    fn brute_force_paths(
        index: &InMemIndex,
        tokens: &[String],
        basename_groups: &[Vec<String>],
        type_filter: HddTypeFilter,
    ) -> Vec<String> {
        let matcher = Matcher::new(
            &tokens.join(" "),
            tokens.to_vec(),
            basename_groups.to_vec(),
            false,
            false,
        );
        let mut out: Vec<String> = (1..index.nodes.len() as NodeId)
            .filter(|&id| !index.node(id).is_placeholder())
            .filter(|&id| {
                let kind = index.node(id).file_kind();
                match type_filter {
                    HddTypeFilter::File if kind.is_dir_like() => false,
                    HddTypeFilter::Dir if !kind.is_dir_like() => false,
                    _ => true,
                }
            })
            .map(|id| index.full_path(id))
            .filter(|path| matcher.matches(path))
            .collect();
        out.sort();
        out
    }

    #[test]
    fn test_in_mem_index_search() {
        let tree = tempdir().unwrap();
        std::fs::write(tree.path().join("file1.txt"), "hello").unwrap();
        std::fs::write(tree.path().join("file2.rs"), "world").unwrap();

        let (idx, _db) = build_index(tree.path());
        assert!(idx.len() >= 2);

        let results = idx.query_index(
            &["file1".to_string()],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            100,
            None,
        );
        assert_eq!(results.len(), 1);
        assert!(results[0].full_path.ends_with("file1.txt"));
    }

    #[test]
    fn test_in_mem_index_fuzzy_query_is_a_subsequence() {
        let tree = tempdir().unwrap();
        std::fs::write(tree.path().join("project-alpha.txt"), "x").unwrap();
        std::fs::write(tree.path().join("unrelated.txt"), "x").unwrap();

        let (idx, _db) = build_index(tree.path());
        let results = idx.query_index(
            &["prjct".to_string()],
            &[],
            &[],
            HddTypeFilter::All,
            true,
            false,
            100,
            None,
        );
        let paths: Vec<&str> = results.iter().map(|row| row.full_path.as_str()).collect();
        assert_eq!(paths.len(), 1, "{paths:?}");
        assert!(paths[0].ends_with("project-alpha.txt"));
    }

    #[test]
    fn test_in_mem_index_case_sensitive_query_uses_original_path() {
        let tree = tempdir().unwrap();
        std::fs::write(tree.path().join("Project-Upper.txt"), "x").unwrap();
        std::fs::write(tree.path().join("project-lower.txt"), "x").unwrap();

        let (idx, _db) = build_index(tree.path());
        let upper = idx.query_index(
            &["Project".to_string()],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            true,
            100,
            None,
        );
        let paths: Vec<&str> = upper.iter().map(|row| row.full_path.as_str()).collect();
        assert_eq!(paths.len(), 1, "{paths:?}");
        assert!(paths[0].ends_with("Project-Upper.txt"));

        let lower = idx.query_index(
            &["project".to_string()],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            true,
            100,
            None,
        );
        let paths: Vec<&str> = lower.iter().map(|row| row.full_path.as_str()).collect();
        assert_eq!(paths.len(), 1, "{paths:?}");
        assert!(paths[0].ends_with("project-lower.txt"));
    }

    #[test]
    fn test_in_mem_index_unicode_case_folding() {
        let tree = tempdir().unwrap();
        std::fs::write(tree.path().join("Österreich.txt"), "data").unwrap();

        let (idx, _db) = build_index(tree.path());
        let results = idx.query_index(
            &["österreich".to_string()],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            100,
            None,
        );
        assert_eq!(results.len(), 1);
        assert!(results[0].full_path.contains("Österreich.txt"));

        // Uppercase query must survive both the bloom and the folded prescreen.
        let results = idx.query_index(
            &["ÖSTERREICH".to_string()],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            100,
            None,
        );
        assert_eq!(results.len(), 1);
    }

    /// Plain spellings still fold across accents; explicitly accented query
    /// terms prefer that spelling, including decomposed filenames.
    #[test]
    fn test_in_mem_index_folds_diacritics() {
        let tree = tempdir().unwrap();
        std::fs::create_dir_all(tree.path().join("Niños")).unwrap();
        for name in [
            "ñandú.txt",
            "nandu.txt",
            "canción.txt",
            "Niños/cuento.txt",
            "nin\u{0303}o.txt",
        ] {
            std::fs::write(tree.path().join(name), "x").unwrap();
        }

        let (idx, _db) = build_index(tree.path());
        let cases: &[(&str, Option<&str>)] = &[
            ("nandu", Some("ñandú.txt")),
            ("ñandú", Some("ñandú.txt")),
            ("canción", Some("canción.txt")),
            ("cancion", Some("canción.txt")),
            ("ninos", Some("Niños/cuento.txt")),
            ("niño", Some("nin\u{0303}o.txt")),
            ("nino", Some("nin\u{0303}o.txt")),
            ("zzz", None),
        ];
        for &(query, expected) in cases {
            let results = idx.query_index(
                &[query.to_string()],
                &[],
                &[],
                HddTypeFilter::All,
                false,
                false,
                100,
                None,
            );
            match expected {
                Some(name) => assert!(
                    results.iter().any(|row| row.full_path.ends_with(name)),
                    "query {query:?} did not find {name:?}: {results:?}"
                ),
                None => assert!(results.is_empty(), "query {query:?}: {results:?}"),
            }
        }
        let accented = idx.query_index(
            &["ñandú".to_string()],
            &[],
            &[],
            HddTypeFilter::File,
            false,
            false,
            100,
            None,
        );
        assert!(accented
            .iter()
            .any(|row| row.full_path.ends_with("ñandú.txt")));
        assert!(!accented
            .iter()
            .any(|row| row.full_path.ends_with("nandu.txt")));
    }

    #[test]
    fn folded_path_cache_is_scoped_to_its_arena() {
        let old_tree = tempdir().unwrap();
        let new_tree = tempdir().unwrap();
        std::fs::create_dir_all(old_tree.path().join("oldsuffix")).unwrap();
        std::fs::create_dir_all(new_tree.path().join("newsuffix")).unwrap();
        std::fs::write(old_tree.path().join("oldsuffix/file.txt"), "x").unwrap();
        std::fs::write(new_tree.path().join("newsuffix/file.txt"), "x").unwrap();
        let (old_index, _old_db) = build_index(old_tree.path());
        let (new_index, _new_db) = build_index(new_tree.path());
        let pool = rayon::ThreadPoolBuilder::new()
            .num_threads(1)
            .build()
            .unwrap();

        pool.install(|| {
            let old_rows = old_index.query_index(
                &["oldsuffix".to_string()],
                &[],
                &[],
                HddTypeFilter::File,
                false,
                false,
                10,
                None,
            );
            assert_eq!(old_rows.len(), 1);

            let new_rows = new_index.query_index(
                &["newsuffix".to_string()],
                &[],
                &[],
                HddTypeFilter::File,
                false,
                false,
                10,
                None,
            );
            assert_eq!(
                new_rows.len(),
                1,
                "the second arena must not inherit the first path prefix"
            );
        });
    }

    /// Paths must be reconstructed from the arena exactly as the crawler stored
    /// them (dir/name/full_path stay consistent).
    #[test]
    fn test_in_mem_index_reconstructs_nested_paths() {
        let tree = tempdir().unwrap();
        std::fs::create_dir_all(tree.path().join("alpha/beta/gamma")).unwrap();
        std::fs::write(tree.path().join("alpha/top.txt"), "x").unwrap();
        std::fs::write(tree.path().join("alpha/beta/mid.txt"), "x").unwrap();
        std::fs::write(tree.path().join("alpha/beta/gamma/deep.txt"), "x").unwrap();

        let (idx, _db) = build_index(tree.path());
        let all = idx.query_index(&[], &[], &[], HddTypeFilter::All, false, false, 100, None);
        assert_eq!(all.len(), 6, "3 dirs + 3 files: {all:?}");

        let deep = find_row(&all, "/alpha/beta/gamma/deep.txt");
        assert!(
            all.iter()
                .all(|row| !row.full_path.ends_with("/alpha/beta") || row.name == "beta"),
            "ancestor nodes without a crawled row must not be returned: {all:?}"
        );
        let expected_dir = format!("{}/alpha/beta/gamma", tree.path().to_string_lossy());
        assert_eq!(deep.full_path, format!("{expected_dir}/deep.txt"));
        assert_eq!(deep.dir, expected_dir);
        assert_eq!(deep.name, "deep.txt");
        assert!(!deep.kind.is_dir_like());

        let gamma = find_row(&all, "/beta/gamma");
        assert_eq!(gamma.name, "gamma");
        assert!(gamma.kind.is_dir_like());
        assert_eq!(
            gamma.dir,
            format!("{}/alpha/beta", tree.path().to_string_lossy())
        );
    }

    /// A directory name is stored once, no matter how many entries live below.
    #[test]
    fn test_in_mem_index_shares_directory_names() {
        let tree = tempdir().unwrap();
        let shared = tree.path().join("a-fairly-long-directory-name");
        std::fs::create_dir_all(&shared).unwrap();
        for i in 0..50 {
            std::fs::write(shared.join(format!("file-{i:02}.txt")), "x").unwrap();
        }

        let (idx, _db) = build_index(tree.path());
        let name_bytes = idx.names.len();
        assert!(
            name_bytes < 50 * "a-fairly-long-directory-name".len() / 2,
            "directory name must not be duplicated per entry (name arena = {name_bytes} bytes)"
        );
        assert!(
            idx.heap_bytes() < 50 * 200,
            "index footprint should stay far below one full path per entry"
        );
    }

    #[test]
    fn test_in_mem_index_bloom_prefilter_is_lossless() {
        let tree = tempdir().unwrap();
        std::fs::create_dir_all(tree.path().join("project/src")).unwrap();
        std::fs::create_dir_all(tree.path().join("Survivor")).unwrap();
        std::fs::write(tree.path().join("project/src/main.rs"), "x").unwrap();
        std::fs::write(tree.path().join("project/README.md"), "x").unwrap();
        std::fs::write(tree.path().join("Survivor/song.mp3"), "x").unwrap();
        std::fs::write(tree.path().join("varied data.txt"), "x").unwrap();
        std::fs::write(tree.path().join("ñandú.txt"), "x").unwrap();

        let (idx, _db) = build_index(tree.path());

        let queries: Vec<(Vec<String>, HddTypeFilter)> = vec![
            (vec!["main".to_string()], HddTypeFilter::All),
            (
                vec!["src".to_string(), "main".to_string()],
                HddTypeFilter::All,
            ),
            (vec!["/Survivor/".to_string()], HddTypeFilter::All),
            (
                vec!["varied".to_string(), "data".to_string()],
                HddTypeFilter::All,
            ),
            (vec!["ÑANDÚ".to_string()], HddTypeFilter::All),
            (vec!["project".to_string()], HddTypeFilter::Dir),
            (vec!["project".to_string()], HddTypeFilter::File),
            (vec!["zzz-nothing".to_string()], HddTypeFilter::All),
        ];

        for (tokens, type_filter) in queries {
            let mut expected = brute_force_paths(&idx, &tokens, &[], type_filter);
            let mut actual: Vec<String> = idx
                .query_index(&tokens, &[], &[], type_filter, false, false, 1_000, None)
                .into_iter()
                .map(|row| row.full_path)
                .collect();
            expected.sort();
            actual.sort();
            assert_eq!(
                expected, actual,
                "bloom/prefilter changed the result set for {tokens:?} ({type_filter:?})"
            );
        }
    }

    #[test]
    fn test_in_mem_index_quoted_basename_groups() {
        let tree = tempdir().unwrap();
        std::fs::create_dir_all(tree.path().join("test/file")).unwrap();
        std::fs::write(tree.path().join("test_file.txt"), "x").unwrap();
        std::fs::write(tree.path().join("test/file/other.txt"), "x").unwrap();

        let (idx, _db) = build_index(tree.path());
        let groups = vec![vec!["test".to_string(), "file".to_string()]];
        let results = idx.query_index(
            &[],
            &groups,
            &[],
            HddTypeFilter::All,
            false,
            false,
            100,
            None,
        );
        let paths: Vec<&str> = results.iter().map(|r| r.full_path.as_str()).collect();
        assert_eq!(paths.len(), 1, "only the basename may match: {paths:?}");
        assert!(paths[0].ends_with("/test_file.txt"));
    }

    #[test]
    fn test_in_mem_index_empty_query_and_limit() {
        let tree = tempdir().unwrap();
        for i in 0..10 {
            std::fs::write(tree.path().join(format!("file-{i}.txt")), "x").unwrap();
        }
        let (idx, _db) = build_index(tree.path());

        assert_eq!(
            idx.query_index(&[], &[], &[], HddTypeFilter::File, false, false, 0, None)
                .len(),
            0
        );
        assert_eq!(
            idx.query_index(&[], &[], &[], HddTypeFilter::File, false, false, 6, None)
                .len(),
            6
        );
        let all = idx.query_index(&[], &[], &[], HddTypeFilter::All, false, false, 1_000, None);
        assert_eq!(all.len(), 10);
        // Newest-first ordering contract.
        assert!(all.windows(2).all(|w| w[0].sorttime >= w[1].sorttime));
    }

    fn flat_index(count: u32, sorttime: impl Fn(u32) -> u32) -> InMemIndex {
        let mut index = InMemIndex::default();
        index.push_root();
        for id in 0..count {
            let name = format!("entry-{id:06}");
            let name_off = index.names.len() as u32;
            index.names.extend_from_slice(name.as_bytes());
            index.nodes.push(Node {
                parent: 0,
                name_off,
                mtime: id,
                sorttime: sorttime(id),
                size: 0,
                kind: FileKind::File as u8,
                flags: 0,
                pad: [0, 0],
            });
            index.blooms.push(0);
        }
        index
    }

    /// Spans several query chunks, so the per-chunk pruning, the merge and the
    /// tie fallback all run instead of one chunk's local selection.
    #[test]
    fn broad_query_keeps_the_global_newest_limit_across_chunks() {
        const COUNT: u32 = 2 * QUERY_MATCH_CHUNK_SIZE as u32;
        const LIMIT: usize = 137;

        let unique = flat_index(COUNT, |id| COUNT - id);
        let rows = unique.query_index(&[], &[], &[], HddTypeFilter::All, false, false, LIMIT, None);
        let expected: Vec<u32> = (0..LIMIT as u32).map(|id| COUNT - id).collect();
        let actual: Vec<u32> = rows.iter().map(|row| row.sorttime as u32).collect();
        assert_eq!(actual, expected);

        // Ties past the limit make the chunked cutoff ambiguous.
        let tied = flat_index(COUNT, |id| id.wrapping_mul(37) % 101);
        let rows = tied.query_index(&[], &[], &[], HddTypeFilter::All, false, false, LIMIT, None);
        let mut expected: Vec<u32> = tied.nodes[1..].iter().map(|node| node.sorttime).collect();
        expected.sort_unstable_by(|a, b| b.cmp(a));
        expected.truncate(LIMIT);
        assert_eq!(rows.len(), LIMIT);
        let mut actual: Vec<u32> = rows.iter().map(|row| row.sorttime as u32).collect();
        actual.sort_unstable_by(|a, b| b.cmp(a));
        assert_eq!(actual, expected);
    }

    #[test]
    fn eligible_ranked_query_applies_filters_before_limit_and_counts_every_hit() {
        let index = flat_index(32, |id| id);
        let (rows, total) = index.query_index_ranked(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            1,
            None,
            |row| !row.name.ends_with("000031"),
            |row| (false, row.name.ends_with("000000")),
        );

        assert_eq!(
            total, 31,
            "count includes every eligible match past the cap"
        );
        assert_eq!(rows.len(), 1);
        assert!(
            rows[0].name.ends_with("000000"),
            "the lower timestamp basename match wins before display pruning: {:?}",
            rows[0].name
        );
    }

    #[test]
    fn test_in_mem_index_extension_filter() {
        let tree = tempdir().unwrap();
        std::fs::write(tree.path().join("photo.PNG"), "x").unwrap();
        std::fs::write(tree.path().join("photo.txt"), "x").unwrap();
        std::fs::write(tree.path().join("notes.md"), "x").unwrap();

        let (idx, _db) = build_index(tree.path());
        let png = idx.query_index(
            &[],
            &[],
            &["png".to_string()],
            HddTypeFilter::All,
            false,
            false,
            100,
            None,
        );
        assert_eq!(png.len(), 1, "{png:?}");
        assert!(png[0].full_path.ends_with("photo.PNG"));

        // Extension + token must both hold.
        let both = idx.query_index(
            &["notes".to_string()],
            &[],
            &["png".to_string()],
            HddTypeFilter::All,
            false,
            false,
            100,
            None,
        );
        assert!(both.is_empty(), "{both:?}");
    }

    /// `content:` queries are answered from extracted text loaded alongside
    /// the arena: only matching entries with text may survive.
    #[test]
    fn test_in_mem_index_content_pattern_matches_image_text() {
        let tree = tempdir().unwrap();
        let receipt = tree.path().join("receipt.png");
        std::fs::write(&receipt, "x").unwrap();
        std::fs::write(tree.path().join("other.png"), "x").unwrap();
        std::fs::write(tree.path().join("notes.txt"), "invoice acme").unwrap();

        let db_dir = tempdir().unwrap();
        let conn = open_db(&db_dir.path().join("inmem_images.db")).unwrap();
        crawl_root_with_excludes(&conn, tree.path().to_str().unwrap(), &[], &[]).unwrap();

        let (dir_id, name, mtime): (i64, String, i64) = conn
            .query_row(
                "SELECT dir_id, name, mtime FROM hdd_files WHERE name = 'receipt.png'",
                [],
                |row| Ok((row.get(0)?, row.get(1)?, row.get(2)?)),
            )
            .unwrap();
        conn.execute(
            "INSERT INTO hdd_images (dir_id, name, mtime, text) VALUES (?1, ?2, ?3, ?4)",
            rusqlite::params![dir_id, name, mtime, "ÉCOLE ACME 42"],
        )
        .unwrap();

        let idx = InMemIndex::load_from_db(&conn).unwrap();

        let hits = idx.query_index(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            Some("école acme"),
        );
        let paths: Vec<&str> = hits.iter().map(|row| row.full_path.as_str()).collect();
        assert_eq!(paths.len(), 1, "{paths:?}");
        assert!(paths[0].ends_with("receipt.png"));

        let case_sensitive_miss = idx.query_index(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            true,
            10,
            Some("école"),
        );
        assert!(case_sensitive_miss.is_empty());
        let case_sensitive_hit = idx.query_index(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            true,
            10,
            Some("ÉCOLE"),
        );
        assert_eq!(case_sensitive_hit.len(), 1);

        // A text *file* containing the words is not an image and must not be
        // returned by the arena's content path (rga covers those).
        let miss = idx.query_index(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            Some("acme 42"),
        );
        assert_eq!(miss.len(), 1);
        assert!(miss[0].full_path.ends_with("receipt.png"));

        let none = idx.query_index(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            Some("not-present"),
        );
        assert!(none.is_empty(), "{none:?}");
    }

    #[test]
    fn test_in_mem_index_symlink_target_roundtrip() {
        let tree = tempdir().unwrap();
        std::fs::write(tree.path().join("target.txt"), "x").unwrap();
        std::os::unix::fs::symlink(tree.path().join("target.txt"), tree.path().join("link.txt"))
            .unwrap();

        let (idx, _db) = build_index(tree.path());
        let results = idx.query_index(
            &["link".to_string()],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            None,
        );
        assert_eq!(results.len(), 1);
        assert!(results[0].symlink_target.ends_with("target.txt"));
        // The arena keeps only the target string: `dev`/`ino` stay in SQLite.
        assert!(results[0].dev.is_none());
        assert!(results[0].ino.is_none());
    }

    /// Stores extracted text for `name` at the mtime the arena joins on.
    fn add_text(conn: &Connection, name: &str, text: &str) {
        let (dir_id, stored_name, mtime): (i64, String, i64) = conn
            .query_row(
                "SELECT dir_id, name, mtime FROM hdd_files WHERE name = ?1",
                [name],
                |row| Ok((row.get(0)?, row.get(1)?, row.get(2)?)),
            )
            .unwrap();
        conn.execute(
            "INSERT INTO hdd_images (dir_id, name, mtime, text) VALUES (?1, ?2, ?3, ?4)",
            params![dir_id, stored_name, mtime, text],
        )
        .unwrap();
    }

    fn text_fixture() -> (tempfile::TempDir, Connection) {
        let tree = tempdir().unwrap();
        std::fs::write(tree.path().join("oldest.pdf"), "x").unwrap();
        std::fs::write(tree.path().join("middle.pdf"), "x").unwrap();
        std::fs::write(tree.path().join("newest.pdf"), "x").unwrap();

        let db_dir = tempdir().unwrap();
        let conn = open_db(&db_dir.path().join("inmem_text_budget.db")).unwrap();
        crawl_root_with_excludes(&conn, tree.path().to_str().unwrap(), &[], &[]).unwrap();
        add_text(&conn, "oldest.pdf", "applesauce");
        add_text(&conn, "middle.pdf", "blueberries");
        add_text(&conn, "newest.pdf", "cheesecake");
        // The crawl stamps every fixture with the same recency; the budget's
        // newest-first order needs distinct sort keys.
        for (name, sorttime) in [("oldest.pdf", 1), ("middle.pdf", 2), ("newest.pdf", 3)] {
            conn.execute(
                "UPDATE hdd_files SET sorttime = ?1 WHERE name = ?2",
                params![sorttime, name],
            )
            .unwrap();
        }
        (tree, conn)
    }

    /// Text is resident only within the budget, newest files first. A file
    /// whose text did not fit is not in the arena — `rga` still reads it from
    /// disk — so it must not answer a content query on its own.
    #[test]
    fn resident_text_budget_keeps_the_newest_files() {
        let (_tree, conn) = text_fixture();
        // 10 + 11 bytes fit; the oldest 10 do not.
        let index = InMemIndex::load_from_db_with_text_budget(&conn, 21).unwrap();
        assert_eq!(index.image_text.len(), 2);

        let content = |needle: &str| {
            index.query_index(
                &[],
                &[],
                &[],
                HddTypeFilter::All,
                false,
                false,
                10,
                Some(needle),
            )
        };
        let newest = content("cheesecake");
        assert_eq!(newest.len(), 1, "{newest:?}");
        assert!(newest[0].full_path.ends_with("newest.pdf"));
        let middle = content("blueberries");
        assert_eq!(middle.len(), 1, "{middle:?}");
        assert!(middle[0].full_path.ends_with("middle.pdf"));
        assert!(
            content("applesauce").is_empty(),
            "text beyond the budget must not be matched from RAM"
        );

        // The budget only bounds the arena; the database keeps every text row
        // for the rga pass that covers the capped files.
        let stored: i64 = conn
            .query_row("SELECT COUNT(*) FROM hdd_images", [], |row| row.get(0))
            .unwrap();
        assert_eq!(stored, 3, "the budget must not delete extracted text");
    }

    /// A budget smaller than the smallest row keeps nothing instead of
    /// overshooting it for the first file.
    #[test]
    fn resident_text_budget_is_a_hard_cap() {
        let (_tree, conn) = text_fixture();
        let index = InMemIndex::load_from_db_with_text_budget(&conn, 4).unwrap();
        assert!(index.image_text.is_empty());
        let hits = index.query_index(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            Some("cheesecake"),
        );
        assert!(hits.is_empty(), "{hits:?}");
    }

    #[test]
    fn ranked_paths_breaks_sorttime_ties_without_losing_order() {
        let index = flat_index(16, |id| if id < 8 { 100 } else { 200 });
        let (rows, total) = index.query_index_ranked_paths(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            3,
            None,
            |path| !path.ends_with("000015"),
            |path, basename| {
                (
                    path.ends_with("000014"),
                    basename.ends_with("000002") || basename.ends_with("000010"),
                )
            },
        );

        assert_eq!(total, 15);
        assert_eq!(rows.len(), 3);
        assert!(rows[0].name.ends_with("000010"));
        assert!(rows[1].name.ends_with("000002"));
        assert!(rows[2].name.ends_with("000008"));

        let (empty, total_zero) = index.query_index_ranked_paths(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            0,
            None,
            |_| true,
            |_, _| panic!("rank must not run when limit is zero"),
        );
        assert!(empty.is_empty());
        assert_eq!(total_zero, 16);
    }

    /// The arena lives for the whole session, so it must not keep the spare
    /// capacity `Vec` growth leaves behind after a large load.
    #[test]
    fn loaded_arena_keeps_no_spare_capacity() {
        let tree = tempdir().unwrap();
        std::fs::create_dir_all(tree.path().join("folder")).unwrap();
        for file in 0..300 {
            std::fs::write(tree.path().join(format!("folder/file-{file:03}.txt")), "x").unwrap();
        }

        let (index, _db) = build_index(tree.path());
        assert!(
            index.nodes.len() > 256,
            "the fixture must grow past the first powers of two"
        );
        assert_eq!(index.nodes.capacity(), index.nodes.len());
        assert_eq!(index.blooms.capacity(), index.blooms.len());
        assert_eq!(index.names.capacity(), index.names.len());
        assert_eq!(index.symlinks.capacity(), index.symlinks.len());
        assert_eq!(index.large_sizes.capacity(), index.large_sizes.len());
        assert_eq!(index.image_text.capacity(), index.image_text.len());
    }
}
