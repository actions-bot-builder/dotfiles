//! Warm metadata index backed by SQLite and an in-memory SIMD flat buffer.
//!
//! This module provides:
//! - Schema creation and reset when its revision changes.
//! - A crawler that walks every search root (home, extra roots, HDD roots) and
//!   populates the DB. SQLite is the durable, on-disk truth; it is *not* the
//!   query engine.
//! - An in-memory contiguous SIMD cache (`InMemIndex`) that answers keystrokes
//!   in a few milliseconds.
//! - Optional extracted text for binary files — OCR for images, the text layer
//!   for configured PDFs — matched by `content:` queries from the same
//!   in-memory structure.

use std::path::{Path, PathBuf};
use std::sync::{Arc, RwLock};
use std::time::{SystemTime, UNIX_EPOCH};

use ahash::{AHashMap, AHashSet};
use once_cell::sync::Lazy;
use rusqlite::{params, Connection, OpenFlags};
use tracing::{debug, info, warn};

use crate::search::{
    get_config, get_exclude_path_prefixes, get_exclude_patterns, normalize_path,
    CompiledExcludeHandle,
};

mod crawler;
pub mod in_mem_index;
mod pdf_text;
pub use in_mem_index::InMemIndex;

struct LoadedInMemIndex {
    db_path: PathBuf,
    index: Arc<InMemIndex>,
    coverage_signature: String,
    coverage_complete: bool,
}

static HDD_IN_MEM_INDEX: Lazy<RwLock<Option<LoadedInMemIndex>>> = Lazy::new(|| RwLock::new(None));

fn normalized_db_path(path: &Path) -> PathBuf {
    std::fs::canonicalize(path).unwrap_or_else(|_| {
        if path.is_absolute() {
            path.to_path_buf()
        } else {
            std::env::current_dir().unwrap_or_default().join(path)
        }
    })
}

fn configured_db_path_changed(current: &Path, selected: &Path) -> bool {
    normalized_db_path(current) != normalized_db_path(selected)
}

fn configured_coverage_signature() -> String {
    let config = get_config();
    serde_json::to_string(&(
        &config.hdd_roots,
        &config.extra_roots,
        &config.follow_symlinks_roots,
        &config.exclude_patterns,
        &config.exclude_path_prefixes,
    ))
    .unwrap_or_default()
}

const INDEX_COVERAGE_SIGNATURE_KEY: &str = "coverage_config_signature";

fn persisted_coverage_signature(conn: &Connection) -> Option<String> {
    conn.query_row(
        "SELECT value FROM settings WHERE key = ?1",
        [INDEX_COVERAGE_SIGNATURE_KEY],
        |row| row.get(0),
    )
    .ok()
}

fn persisted_coverage_matches_config(conn: &Connection) -> bool {
    let current = configured_coverage_signature();
    persisted_coverage_signature(conn).as_deref() == Some(current.as_str())
}

fn store_coverage_signature(conn: &Connection, signature: &str) -> Result<(), rusqlite::Error> {
    conn.execute(
        "INSERT OR REPLACE INTO settings (key, value) VALUES (?1, ?2)",
        params![INDEX_COVERAGE_SIGNATURE_KEY, signature],
    )?;
    Ok(())
}

fn successful_index_roots(conn: &Connection) -> AHashSet<String> {
    let mut roots = AHashSet::new();
    if let Ok(mut stmt) = conn.prepare("SELECT DISTINCT root FROM index_runs WHERE success = 1") {
        if let Ok(rows) = stmt.query_map([], |row| row.get::<_, String>(0)) {
            roots.extend(rows.filter_map(Result::ok));
        }
    }
    roots
}
/// Memory-mapped window on the index file. Mapped pages count as resident for
/// the process (and against its cgroup), so this stays small: the arena serves
/// queries from RAM anyway and the window only has to cover the crawl's
/// sequential reads.
const SQLITE_MMAP_SIZE: i64 = 16 * 1024 * 1024;

/// Returns this thread's freed heap pages to the kernel.
///
/// Loading the arena allocates and drops a directory map, a statement row
/// buffer and a page cache; glibc keeps those pages in its arenas instead of
/// handing them back, so the process keeps looking as large as its load peak.
/// Trimming after the load is what turns the arena's smaller footprint into a
/// smaller resident size. Other allocators do not need it and are skipped.
#[cfg(all(target_os = "linux", target_env = "gnu"))]
fn release_freed_heap() {
    // SAFETY: `malloc_trim` only walks allocator metadata; 0 means "all arenas".
    unsafe {
        libc::malloc_trim(0);
    }
}

#[cfg(not(all(target_os = "linux", target_env = "gnu")))]
fn release_freed_heap() {}

/// Image formats OCR can read. Kept in sync with `is_image_path`.
const OCR_IMAGE_EXTENSIONS: &[&str] = &["png", "jpg", "jpeg", "gif", "webp", "bmp", "tif", "tiff"];
/// Images larger than this are never handed to tesseract.
const MAX_OCR_IMAGE_BYTES: u64 = 20 * 1024 * 1024;
/// Images smaller than this are icons and sprites: a 1.3M-row home tree holds
/// thousands of them under `.local/share/icons` alone, they OCR to nothing, and
/// they would otherwise fill the per-run cap ahead of real screenshots.
const MIN_OCR_IMAGE_BYTES: u64 = 2 * 1024;
/// Text kept per image, in bytes.
const MAX_OCR_TEXT_BYTES: usize = 16 * 1024;
/// OCR is CPU bound and incremental: a run stops after this many new images so
/// a first crawl of a screenshot-heavy home cannot run for hours.
const MAX_IMAGES_PER_RUN: usize = 1_500;
const OCR_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(20);

/// Language tesseract will be asked to read, or `None` when the engine or its
/// language data is missing. English is preferred; any installed non-orientation
/// pack is a working fallback so a minimal install still yields searchable text.
static OCR_LANGUAGE: Lazy<Option<String>> = Lazy::new(|| {
    let output = std::process::Command::new("tesseract")
        .arg("--list-langs")
        .stdout(std::process::Stdio::piped())
        .stderr(std::process::Stdio::null())
        .output()
        .ok()?;
    if !output.status.success() {
        return None;
    }
    let languages: Vec<String> = String::from_utf8_lossy(&output.stdout)
        .lines()
        .map(str::trim)
        .filter(|line| !line.is_empty())
        .filter(|line| !line.starts_with("List of available"))
        .filter(|line| !line.eq_ignore_ascii_case("osd"))
        .map(str::to_string)
        .collect();
    if languages.iter().any(|language| language == "eng") {
        return Some("eng".to_string());
    }
    languages.into_iter().next()
});

// ---------------------------------------------------------------------------
// In-Memory Index Global Helpers
// ---------------------------------------------------------------------------

/// Reload or update the in-memory flat index from the persistent SQLite database.
pub fn reload_in_memory_index(db_path: &Path) {
    let warm_changes_sequence = crate::search::live_changes_snapshot_sequence();
    // Opening read-write resets an index with a different schema revision. A
    // read-only connection cannot create the current schema or rebuild rows,
    // so only open read-write when the stored schema actually differs.
    if db_path.exists() {
        let schema_current = open_db_readonly(db_path).is_some_and(|conn| {
            conn.query_row(
                "SELECT value FROM settings WHERE key='schema_version'",
                [],
                |row| row.get::<_, String>(0),
            )
            .ok()
            .and_then(|version| version.parse::<i64>().ok())
                == Some(SCHEMA_VERSION)
        });
        if !schema_current {
            if let Err(error) = open_db(db_path) {
                warn!(
                    "Could not reset warm index at {} before loading: {}",
                    db_path.display(),
                    error
                );
            }
        }
    }
    if let Some(conn) = open_db_readonly(db_path) {
        match InMemIndex::load_from_db(&conn) {
            Ok(idx) => {
                let count = idx.len();
                let footprint_mib = idx.heap_bytes() / (1024 * 1024);
                let indexed_roots = successful_index_roots(&conn);
                let required_roots = configured_crawl_roots();
                let saved_signature = persisted_coverage_signature(&conn).unwrap_or_default();
                let coverage_complete = persisted_coverage_matches_config(&conn)
                    && required_roots
                        .iter()
                        .filter(|root| crate::path_identity::decode_path(root).is_dir())
                        .all(|root| indexed_roots.contains(root));
                crate::search::reconcile_live_changes_after_snapshot(warm_changes_sequence);
                let mut guard = HDD_IN_MEM_INDEX
                    .write()
                    .unwrap_or_else(|poisoned| poisoned.into_inner());
                *guard = Some(LoadedInMemIndex {
                    db_path: normalized_db_path(db_path),
                    index: Arc::new(idx),
                    coverage_signature: saved_signature,
                    coverage_complete,
                });
                info!(
                    "In-memory HDD index pre-loaded with {} entries (~{} MiB)",
                    count, footprint_mib
                );
            }
            Err(e) => {
                warn!("Failed to load in-memory HDD index: {}", e);
            }
        }
    }
    // The load's page cache and directory map have been freed; without this
    // the OS keeps counting them as the process's resident pages.
    release_freed_heap();
}

/// A newly created, uncrawled database has no entries to serve. Keep the
/// live fallback available even if loading that empty database succeeded.
pub fn is_in_memory_index_loaded() -> bool {
    in_memory_index_len() > 0
}

/// Whether the selected database has a warm arena for the current effective
/// roots and exclusion settings, including successful coverage for every
/// configured crawl root.
pub fn configured_index_coverage_ready() -> bool {
    let Some(active_db_path) = configured_db_path() else {
        return false;
    };
    HDD_IN_MEM_INDEX
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .as_ref()
        .is_some_and(|loaded| {
            loaded_matches_current_config(loaded, &active_db_path)
                && loaded.coverage_complete
                && loaded.coverage_signature == configured_coverage_signature()
        })
}

/// Number of entries currently held by the warm index, or `0` when it is not
/// loaded. The GUI shows this so the user can see the index is warm.
pub fn in_memory_index_len() -> usize {
    let Some(active_db_path) = configured_db_path() else {
        return 0;
    };
    HDD_IN_MEM_INDEX
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .as_ref()
        .filter(|loaded| loaded_matches_current_config(loaded, &active_db_path))
        .map(|loaded| loaded.index.len())
        .unwrap_or(0)
}

fn loaded_matches_current_config(loaded: &LoadedInMemIndex, active_db_path: &Path) -> bool {
    loaded.db_path == normalized_db_path(active_db_path)
}

#[cfg(test)]
pub(crate) fn with_test_loaded_index<T>(db_path: &Path, test: impl FnOnce() -> T) -> T {
    let conn = open_db_readonly(db_path).expect("test index database");
    let index = Arc::new(InMemIndex::load_from_db(&conn).expect("test arena load"));
    drop(conn);
    let loaded = LoadedInMemIndex {
        db_path: normalized_db_path(db_path),
        index,
        coverage_signature: configured_coverage_signature(),
        coverage_complete: true,
    };
    let previous = HDD_IN_MEM_INDEX
        .write()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .replace(loaded);
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(test));
    *HDD_IN_MEM_INDEX
        .write()
        .unwrap_or_else(|poisoned| poisoned.into_inner()) = previous;
    match result {
        Ok(result) => result,
        Err(payload) => std::panic::resume_unwind(payload),
    }
}

/// Query the in-memory HDD index directly using SIMD matching (0ms disk I/O).
///
/// `content_pattern` restricts the result to nodes whose extracted text (image
/// OCR, PDF text layer) contains every word of the pattern.
#[allow(clippy::too_many_arguments)]
pub fn query_hdd_in_memory(
    tokens: &[String],
    basename_groups: &[Vec<String>],
    extensions: &[String],
    type_filter: HddTypeFilter,
    fuzzy: bool,
    case_sensitive: bool,
    limit: usize,
    content_pattern: Option<&str>,
) -> Option<Vec<HddFileRow>> {
    let active_db_path = configured_db_path()?;
    let guard = HDD_IN_MEM_INDEX
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    guard
        .as_ref()
        .filter(|loaded| loaded_matches_current_config(loaded, &active_db_path))
        .map(|loaded| {
            loaded.index.query_index(
                tokens,
                basename_groups,
                extensions,
                type_filter,
                fuzzy,
                case_sensitive,
                limit,
                content_pattern,
            )
        })
}

#[allow(clippy::too_many_arguments)]
pub fn query_hdd_in_memory_ranked<E, R>(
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
) -> Option<(Vec<HddFileRow>, usize)>
where
    E: Fn(&HddFileRow) -> bool + Sync,
    R: Fn(&HddFileRow) -> (bool, bool) + Sync,
{
    let active_db_path = configured_db_path()?;
    let guard = HDD_IN_MEM_INDEX
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    guard
        .as_ref()
        .filter(|loaded| loaded_matches_current_config(loaded, &active_db_path))
        .map(|loaded| {
            loaded.index.query_index_ranked(
                tokens,
                basename_groups,
                extensions,
                type_filter,
                fuzzy,
                case_sensitive,
                limit,
                content_pattern,
                eligible,
                rank,
            )
        })
}

#[allow(clippy::too_many_arguments)]
pub(crate) fn query_hdd_in_memory_ranked_paths<E, R>(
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
) -> Option<(Vec<HddFileRow>, usize)>
where
    E: Fn(&str) -> bool + Sync,
    R: Fn(&str, &str) -> (bool, bool) + Sync,
{
    let active_db_path = configured_db_path()?;
    let guard = HDD_IN_MEM_INDEX
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    guard
        .as_ref()
        .filter(|loaded| loaded_matches_current_config(loaded, &active_db_path))
        .map(|loaded| {
            loaded.index.query_index_ranked_paths(
                tokens,
                basename_groups,
                extensions,
                type_filter,
                fuzzy,
                case_sensitive,
                limit,
                content_pattern,
                eligible,
                rank,
            )
        })
}

// ---------------------------------------------------------------------------
// Schema
// ---------------------------------------------------------------------------

const SCHEMA_VERSION: i64 = 13;

/// Directories are rows of their own and files point at them.
///
/// Storing `dir` and `full_path` on every file meant ~150 bytes of repeated
/// text per row, and an index that duplicated every full path: 167 MiB of text
/// and a 100 MiB index for 735k entries, where 72k directories hold them. With
/// `dir_id` the same tree is a third of the size and the per-directory lookups
/// the refresh needs are an index seek instead of a path range scan.
const CREATE_SCHEMA: &str = r#"
CREATE TABLE IF NOT EXISTS settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS hdd_dirs (
    id INTEGER PRIMARY KEY,
    root TEXT NOT NULL,
    path TEXT NOT NULL UNIQUE,
    mtime INTEGER NOT NULL DEFAULT 0,
    mtime_ns INTEGER NOT NULL DEFAULT 0,
    link_ctime_ns INTEGER NOT NULL DEFAULT 0,
    refreshed_at INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_hdd_dirs_root ON hdd_dirs(root);

CREATE TABLE IF NOT EXISTS hdd_files (
    id INTEGER PRIMARY KEY,
    dir_id INTEGER NOT NULL,
    name TEXT NOT NULL,
    size INTEGER NOT NULL,
    mtime INTEGER NOT NULL,
    ctime_ns INTEGER NOT NULL DEFAULT 0,
    sorttime INTEGER NOT NULL,
    kind INTEGER NOT NULL,
    symlink_target TEXT NOT NULL DEFAULT '',
    dev INTEGER,
    ino INTEGER,
    indexed_at INTEGER NOT NULL,
    deleted INTEGER NOT NULL DEFAULT 0
);

CREATE UNIQUE INDEX IF NOT EXISTS idx_hdd_files_dir_name_live
ON hdd_files(dir_id, name) WHERE deleted = 0;

CREATE INDEX IF NOT EXISTS idx_hdd_files_sorttime_live
ON hdd_files(sorttime DESC) WHERE deleted = 0;

CREATE INDEX IF NOT EXISTS idx_hdd_files_deleted
ON hdd_files(deleted) WHERE deleted = 1;

CREATE TABLE IF NOT EXISTS index_runs (
    run_id INTEGER PRIMARY KEY AUTOINCREMENT,
    started_at INTEGER NOT NULL,
    finished_at INTEGER,
    root TEXT NOT NULL,
    file_count INTEGER NOT NULL DEFAULT 0,
    success INTEGER NOT NULL DEFAULT 0,
    error_text TEXT
);

-- Extracted text for binary rows — OCR of images, the text layer of PDFs —
-- keyed like the file rows. `mtime` stamps the version the text was read from,
-- so a rewritten file is re-read instead of serving stale text. An empty text
-- means "read, nothing to match" (a blank image, a PDF that was never OCR'd)
-- and is skipped when the arena is loaded.
CREATE TABLE IF NOT EXISTS hdd_images (
    dir_id INTEGER NOT NULL,
    name TEXT NOT NULL,
    mtime INTEGER NOT NULL,
    text TEXT NOT NULL,
    PRIMARY KEY (dir_id, name)
) WITHOUT ROWID;

CREATE TABLE IF NOT EXISTS hdd_image_failures (
    dir_id INTEGER NOT NULL,
    name TEXT NOT NULL,
    mtime INTEGER NOT NULL,
    attempts INTEGER NOT NULL DEFAULT 1,
    last_attempt_at INTEGER NOT NULL,
    PRIMARY KEY (dir_id, name)
) WITHOUT ROWID;
"#;

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum FileKind {
    File = 0,
    Dir = 1,
    Symlink = 2,
    SymlinkDir = 3,
    BrokenSymlink = 4,
    Hardlink = 5,
    Pipe = 6,
    Socket = 7,
    BlockDev = 8,
    CharDev = 9,
    Unknown = 10,
}

impl FileKind {
    pub fn from_i32(v: i32) -> Self {
        match v {
            0 => Self::File,
            1 => Self::Dir,
            2 => Self::Symlink,
            3 => Self::SymlinkDir,
            4 => Self::BrokenSymlink,
            5 => Self::Hardlink,
            6 => Self::Pipe,
            7 => Self::Socket,
            8 => Self::BlockDev,
            9 => Self::CharDev,
            _ => Self::Unknown,
        }
    }

    pub fn is_dir_like(self) -> bool {
        matches!(self, Self::Dir | Self::SymlinkDir)
    }

    pub fn symbol(self) -> &'static str {
        match self {
            Self::Symlink | Self::SymlinkDir => "\u{2192} ",
            Self::BrokenSymlink => "\u{00d7} ",
            Self::Pipe => "\u{240a} ",
            Self::Socket => "\u{1f5a7} ",
            Self::BlockDev => "\u{1f5b4} ",
            Self::CharDev => "\u{2328} ",
            _ => "",
        }
    }

    pub fn kind_str(self) -> &'static str {
        match self {
            Self::File => "file",
            Self::Dir => "directory",
            Self::Symlink => "symlink",
            Self::SymlinkDir => "symlink (dir)",
            Self::BrokenSymlink => "broken symlink",
            Self::Hardlink => "hardlink",
            Self::Pipe => "pipe",
            Self::Socket => "socket",
            Self::BlockDev => "block device",
            Self::CharDev => "char device",
            Self::Unknown => "unknown",
        }
    }
}

#[derive(Debug, Clone)]
pub struct HddFileRow {
    pub dir: String,
    pub name: String,
    pub full_path: String,
    pub size: u64,
    pub mtime: i64,
    pub sorttime: i64,
    pub kind: FileKind,
    pub symlink_target: String,
    pub dev: Option<u64>,
    pub ino: Option<u64>,
}

#[derive(Debug, Clone)]
pub struct HddQuery {
    pub tokens: Vec<String>,
    pub type_filter: HddTypeFilter,
    pub limit: usize,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HddTypeFilter {
    All,
    File,
    Dir,
}

// ---------------------------------------------------------------------------
// Database management
// ---------------------------------------------------------------------------

pub fn default_db_path() -> PathBuf {
    dirs::data_dir()
        .unwrap_or_else(|| {
            PathBuf::from(std::env::var("HOME").unwrap_or_default()).join(".local/share")
        })
        .join("everything-search")
        .join("hdd_index.db")
}

pub fn configured_db_path() -> Option<PathBuf> {
    let config = get_config();
    if let Some(ref p) = config.hdd_index_path {
        if !p.is_empty() {
            return Some(PathBuf::from(p).join("hdd_index.db"));
        }
    }
    Some(default_db_path())
}

pub fn open_db(path: &Path) -> Result<Connection, rusqlite::Error> {
    open_db_with_budget(path, 16 * 1024, SQLITE_MMAP_SIZE)
}

/// Connection for the long-lived background jobs of the running app.
///
/// A thread that only re-reads one directory per second does not need the
/// crawl's page cache at all; the arena answers every query from RAM, so these
/// budgets only have to cover a handful of pages per tick.
pub fn open_db_light(path: &Path) -> Result<Connection, rusqlite::Error> {
    open_db_with_budget(path, 4 * 1024, 4 * 1024 * 1024)
}

fn open_db_with_budget(
    path: &Path,
    cache_kib: i64,
    mmap_bytes: i64,
) -> Result<Connection, rusqlite::Error> {
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent).ok();
    }
    let conn = Connection::open_with_flags(
        path,
        OpenFlags::SQLITE_OPEN_READ_WRITE
            | OpenFlags::SQLITE_OPEN_CREATE
            | OpenFlags::SQLITE_OPEN_NO_MUTEX,
    )?;
    conn.execute_batch(&format!(
        "PRAGMA journal_mode=WAL;
         PRAGMA synchronous=NORMAL;
         PRAGMA temp_store=MEMORY;
         PRAGMA cache_size=-{cache_kib};
         PRAGMA busy_timeout=5000;
         PRAGMA analysis_limit=400;
         PRAGMA journal_size_limit=16777216;
         PRAGMA wal_autocheckpoint=2000;"
    ))?;
    conn.pragma_update(None, "mmap_size", mmap_bytes)?;

    let version: i64 = conn
        .query_row(
            "SELECT COALESCE((SELECT value FROM settings WHERE key='schema_version'), '0')",
            [],
            |r| r.get::<_, String>(0),
        )
        .unwrap_or_else(|_| "0".to_string())
        .parse()
        .unwrap_or(0);

    // This database is derived from the filesystem. If its schema is not the
    // one this binary owns, rebuild it from scratch on the next crawl.
    if version != SCHEMA_VERSION {
        reset_schema(&conn)?;
    }
    conn.execute_batch(CREATE_SCHEMA)?;
    Ok(conn)
}

/// Recreates the derived index when its schema revision changes.
fn reset_schema(conn: &Connection) -> Result<(), rusqlite::Error> {
    conn.execute_batch("BEGIN IMMEDIATE")?;
    conn.execute_batch(
        "DROP TABLE IF EXISTS hdd_files_old;
         DROP TABLE IF EXISTS hdd_images_old;
         DROP TABLE IF EXISTS dir_mtimes;
         DROP TABLE IF EXISTS hdd_fts;
         DROP TABLE IF EXISTS hdd_image_failures;
         DROP TABLE IF EXISTS hdd_images;
         DROP TABLE IF EXISTS hdd_files;
         DROP TABLE IF EXISTS hdd_dirs;
         DROP TABLE IF EXISTS index_runs;
         DROP TABLE IF EXISTS settings;",
    )?;
    conn.execute_batch(CREATE_SCHEMA)?;
    conn.execute(
        "INSERT INTO settings (key, value) VALUES ('schema_version', ?1)",
        params![SCHEMA_VERSION.to_string()],
    )?;
    conn.execute_batch("COMMIT")?;
    // The index can be recreated from disk, so release space held by the old
    // schema instead of carrying it into the fresh crawl.
    conn.execute_batch("VACUUM;").ok();
    Ok(())
}

pub fn open_db_readonly(path: &Path) -> Option<Connection> {
    open_db_readonly_with_timeout(path, std::time::Duration::from_secs(5))
}

pub(crate) fn open_db_readonly_with_timeout(
    path: &Path,
    timeout: std::time::Duration,
) -> Option<Connection> {
    if !path.exists() {
        return None;
    }
    let conn = Connection::open_with_flags(
        path,
        OpenFlags::SQLITE_OPEN_READ_ONLY | OpenFlags::SQLITE_OPEN_NO_MUTEX,
    )
    .ok()?;
    conn.busy_timeout(timeout).ok()?;
    conn.execute_batch(
        "PRAGMA query_only=ON;
         PRAGMA temp_store=MEMORY;
         PRAGMA cache_size=-8192;",
    )
    .ok();
    conn.pragma_update(None, "mmap_size", SQLITE_MMAP_SIZE).ok();
    Some(conn)
}

// ---------------------------------------------------------------------------
// Crawler
// ---------------------------------------------------------------------------

pub fn crawl_root(conn: &Connection, root: &str) -> Result<CrawlStats, String> {
    let exclude_patterns = get_exclude_patterns();
    let exclude_prefixes = get_exclude_path_prefixes();
    crawl_root_with_excludes(conn, root, &exclude_patterns, &exclude_prefixes)
}

pub fn crawl_root_with_excludes(
    conn: &Connection,
    root: &str,
    exclude_patterns: &[String],
    exclude_prefixes: &[String],
) -> Result<CrawlStats, String> {
    let root = crate::path_identity::encode_text(&normalize_path(root));
    crawl_root_with_excludes_opts(conn, &root, exclude_patterns, exclude_prefixes, true)
}

/// Same crawl as [`crawl_root_with_excludes`], but skipping the trailing
/// `ANALYZE`. Used by the warm metadata index, which queries the in-memory
/// arena instead of SQLite, so planner statistics are dead weight.
pub fn crawl_root_with_excludes_no_fts(
    conn: &Connection,
    root: &str,
    exclude_patterns: &[String],
    exclude_prefixes: &[String],
) -> Result<CrawlStats, String> {
    crawl_root_with_excludes_opts(conn, root, exclude_patterns, exclude_prefixes, false)
}

fn crawl_root_with_excludes_opts(
    conn: &Connection,
    root: &str,
    exclude_patterns: &[String],
    exclude_prefixes: &[String],
    analyze: bool,
) -> Result<CrawlStats, String> {
    let root_path = crate::path_identity::decode_path(&normalize_path(root));
    let root = crate::path_identity::encode_os_path(&root_path);
    if !root_path.is_dir() {
        return Err(format!("Root '{}' is not a directory or not mounted", root));
    }

    let run_ts = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_millis() as i64;

    conn.execute(
        "INSERT INTO index_runs (started_at, root) VALUES (?1, ?2)",
        params![run_ts, &root],
    )
    .map_err(|e| e.to_string())?;
    let run_id: i64 = conn.last_insert_rowid();

    let mut stats = CrawlStats::default();

    conn.execute_batch(
        "CREATE TEMP TABLE IF NOT EXISTS crawl_seen_dirs (id INTEGER PRIMARY KEY);
         DELETE FROM crawl_seen_dirs;",
    )
    .map_err(|e| e.to_string())?;

    let batch_size = 10_000;
    let mut batch = Vec::with_capacity(batch_size);

    let excludes = CompiledExcludeHandle::from_patterns(exclude_patterns, exclude_prefixes);

    // The root itself is a directory row: entries directly inside it point at it.
    crawler::ensure_dir_row(
        conn,
        &root,
        &root,
        crawler::dir_mtime(&root_path),
        crawler::dir_mtime_ns(&root_path),
        crawler::dir_link_ctime_ns(&root_path),
        run_ts,
    )
    .map_err(|e| e.to_string())?;

    crawler::walk_and_index(
        &root_path, &root, &excludes, run_ts, &mut batch, batch_size, conn, &mut stats,
    )
    .map_err(|e| e.to_string())?;

    if !batch.is_empty() {
        crawler::insert_batch(conn, &batch, &mut stats).map_err(|e| e.to_string())?;
    }

    let swept =
        sweep_stale_entries(conn, &root, &stats.unreadable_dirs).map_err(|e| e.to_string())?;
    if swept > 0 {
        info!(
            "Dropped {} stale entries for '{}' ({} unreadable dirs kept)",
            swept,
            root,
            stats.unreadable_dirs.len()
        );
    }

    purge_tombstones(conn);

    if analyze {
        if let Err(e) = conn.execute_batch("ANALYZE hdd_files;") {
            warn!("ANALYZE hdd_files failed (non-fatal): {}", e);
        }
    }

    let finished_at = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_millis() as i64;
    let success = stats.errors == 0 && stats.dirs_visited > 0;
    let error_text = (!success).then(|| {
        format!(
            "incomplete crawl: {} errors across {} directories",
            stats.errors, stats.dirs_visited
        )
    });
    conn.execute(
        "UPDATE index_runs SET finished_at = ?1, file_count = ?2, success = ?3,
             error_text = ?4 WHERE run_id = ?5",
        params![
            finished_at,
            stats.files_indexed,
            success,
            error_text,
            run_id
        ],
    )
    .map_err(|e| e.to_string())?;

    let elapsed_secs = (finished_at - run_ts) as f64 / 1000.0;
    info!(
        "Crawl of '{}': {} indexed, {} dirs, {} errors, {:.1}s",
        root, stats.files_indexed, stats.dirs_visited, stats.errors, elapsed_secs
    );

    Ok(stats)
}

#[derive(Debug, Default, Clone)]
pub struct CrawlStats {
    pub files_indexed: u64,
    pub dirs_visited: u64,
    pub errors: u64,
    /// Directories whose contents could not be listed this run. Their previous
    /// rows are kept by the sweep, since the crawl cannot say they are gone.
    pub unreadable_dirs: Vec<String>,
}

impl CrawlStats {
    pub fn complete(&self) -> bool {
        self.errors == 0 && self.dirs_visited > 0
    }
}

pub fn crawl_partial_summary(results: &[(String, CrawlStats)]) -> Option<String> {
    let incomplete: Vec<_> = results
        .iter()
        .filter(|(_, stats)| !stats.complete())
        .collect();
    if incomplete.is_empty() {
        return None;
    }
    let completed = results.len() - incomplete.len();
    let details = incomplete
        .iter()
        .map(|(root, stats)| format!("{} ({} errors)", root, stats.errors))
        .collect::<Vec<_>>()
        .join(", ");
    Some(format!(
        "Partial crawl: {completed}/{} roots completed; incomplete roots: {details}.",
        results.len()
    ))
}

/// Deletes rows the crawl did not see this run, i.e. files that were deleted or
/// are now excluded, then the directory rows that no longer exist.
///
/// Entries under a directory the crawl could not read are kept: a permission
/// error on one folder used to cancel the sweep for the whole root, so excluded
/// and deleted rows lived on forever.
fn sweep_stale_entries(
    conn: &Connection,
    root: &str,
    unreadable_dirs: &[String],
) -> Result<usize, rusqlite::Error> {
    // Always created (usually empty): both sweeps below reference it.
    conn.execute_batch(
        "CREATE TEMP TABLE IF NOT EXISTS crawl_unreadable (dir TEXT PRIMARY KEY);\n         DELETE FROM crawl_unreadable;",
    )?;
    if !unreadable_dirs.is_empty() {
        let mut insert =
            conn.prepare("INSERT OR IGNORE INTO crawl_unreadable (dir) VALUES (?1)")?;
        for dir in unreadable_dirs {
            insert.execute(params![dir])?;
        }
    }

    // Files first: their `dir_id` may belong to a directory row deleted below.
    let deleted_files = conn.execute(
        "DELETE FROM hdd_files
          WHERE dir_id IN (
                SELECT d.id FROM hdd_dirs d
                 WHERE d.root = ?1
                   AND NOT EXISTS (
                       SELECT 1 FROM crawl_seen_dirs seen WHERE seen.id = d.id)
                   AND NOT EXISTS (
                       SELECT 1 FROM crawl_unreadable u
                        WHERE d.path = u.dir
                           OR (u.dir = '/' AND substr(d.path, 1, 1) = '/')
                           OR substr(d.path, 1, length(u.dir) + 1) = u.dir || '/'))",
        params![root],
    )?;

    // OCR text has no foreign key to the file row, so it would otherwise live on
    // forever after the image itself is swept.
    let deleted_images = conn.execute(
        "DELETE FROM hdd_images
          WHERE NOT EXISTS (
              SELECT 1 FROM hdd_files f
               WHERE f.dir_id = hdd_images.dir_id
                 AND f.name = hdd_images.name
                 AND f.deleted = 0)",
        [],
    )?;

    let deleted_dirs = conn.execute(
        "DELETE FROM hdd_dirs
          WHERE root = ?1
            AND NOT EXISTS (
                SELECT 1 FROM crawl_seen_dirs seen WHERE seen.id = hdd_dirs.id)
            AND NOT EXISTS (
                SELECT 1 FROM crawl_unreadable u
                 WHERE hdd_dirs.path = u.dir
                    OR (u.dir = '/' AND substr(hdd_dirs.path, 1, 1) = '/')
                    OR substr(hdd_dirs.path, 1, length(u.dir) + 1) = u.dir || '/')",
        params![root],
    )?;

    Ok(deleted_files + deleted_images + deleted_dirs)
}

/// Deletes legacy tombstone rows (`deleted = 1`).
///
/// Removals used to be recorded by flipping `deleted` and never purging, so
/// every rename or delete left a dead row behind forever. The index is derived
/// from the filesystem, so dead rows carry no information worth keeping.
pub fn purge_deleted_rows(conn: &Connection) -> Result<usize, rusqlite::Error> {
    conn.execute("DELETE FROM hdd_files WHERE deleted = 1", [])
}

/// A large tombstone purge is followed by `VACUUM` once so the file shrinks
/// back after rows are removed; smaller purges do not justify rewriting it.
const PURGE_VACUUM_MIN_ROWS: usize = 4_096;

fn purge_tombstones(conn: &Connection) -> usize {
    match purge_deleted_rows(conn) {
        Ok(0) => 0,
        Ok(removed) => {
            info!("Purged {} deleted index rows", removed);
            if removed >= PURGE_VACUUM_MIN_ROWS {
                if let Err(error) = conn.execute_batch("VACUUM;") {
                    warn!("VACUUM after index purge failed (non-fatal): {}", error);
                }
            }
            removed
        }
        Err(error) => {
            warn!("Could not purge deleted index rows: {}", error);
            0
        }
    }
}

pub fn compute_sorttime(mtime: i64, ctime: Option<i64>, btime: Option<i64>) -> i64 {
    let mut st = mtime;
    if let Some(c) = ctime {
        st = st.max(c);
    }
    if let Some(b) = btime {
        st = st.max(b);
    }
    st
}

// ---------------------------------------------------------------------------
// Query (SQLite Fallback Path)
// ---------------------------------------------------------------------------

/// Registers `es_fold(text)` for `query_hdd_index`: SQLite's `LIKE` knows no
/// diacritics, so both sides are folded or the fallback disagrees with the arena.
fn ensure_fold_function(conn: &Connection) {
    use rusqlite::functions::FunctionFlags;
    let flags = FunctionFlags::SQLITE_UTF8 | FunctionFlags::SQLITE_DETERMINISTIC;
    if let Err(e) = conn.create_scalar_function("es_fold", 1, flags, |ctx| {
        let text: String = ctx.get(0)?;
        Ok(crate::matching::fold_str(&text))
    }) {
        warn!("HDD query could not fold accents: {}", e);
    }
}

/// SQLite fallback used only while the warm index is not loaded yet (cold
/// start, or a database the arena refused). Substring matching is a full scan,
/// so the arena is the path that matters for keystroke latency.
pub fn query_hdd_index(conn: &Connection, query: &HddQuery) -> Vec<HddFileRow> {
    ensure_fold_function(conn);
    // The path is `dir` + '/' + `name` again; matching it needs the join, which
    // is fine for a fallback that only runs while the arena is still loading.
    let mut sql = String::from(
        "SELECT d.path, f.name, f.size, f.mtime, f.sorttime,
                f.kind, f.symlink_target, f.dev, f.ino
         FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
         WHERE f.deleted = 0",
    );
    let mut param_values: Vec<String> = Vec::new();

    match query.type_filter {
        HddTypeFilter::File => {
            sql.push_str(" AND f.kind IN (0, 2, 5)");
        }
        HddTypeFilter::Dir => {
            sql.push_str(" AND f.kind IN (1, 3)");
        }
        HddTypeFilter::All => {}
    }

    const PATH: &str =
        "(CASE WHEN d.path = '/' THEN '/' || f.name ELSE d.path || '/' || f.name END)";
    if !query.tokens.is_empty() {
        for token in &query.tokens {
            // The path is folded in SQL, so the token is folded the same way.
            let t = crate::matching::fold_str(token);
            let has_leading = t.starts_with('/');
            let has_trailing = t.ends_with('/');

            if has_leading || has_trailing {
                let mut clean = t.as_str();
                if has_leading {
                    clean = &clean[1..];
                }
                if has_trailing && !clean.is_empty() {
                    clean = &clean[..clean.len() - 1];
                }
                if !clean.is_empty() {
                    if has_leading && has_trailing {
                        sql.push_str(&format!(" AND es_fold({PATH}) LIKE ?"));
                        param_values.push(format!("%/{}/%", clean));
                    } else if has_leading {
                        sql.push_str(&format!(" AND es_fold({PATH}) LIKE ?"));
                        param_values.push(format!("%/{}%", clean));
                    } else {
                        sql.push_str(&format!(" AND es_fold({PATH}) LIKE ?"));
                        param_values.push(format!("%{}/%", clean));
                    }
                }
            } else {
                sql.push_str(&format!(" AND es_fold({PATH}) LIKE ?"));
                param_values.push(format!("%{}%", t));
            }
        }
    }

    sql.push_str(" ORDER BY f.sorttime DESC LIMIT ?");
    param_values.push(query.limit.to_string());

    let mut stmt = match conn.prepare_cached(&sql) {
        Ok(s) => s,
        Err(e) => {
            warn!("HDD query prepare error: {}", e);
            return vec![];
        }
    };

    let param_refs: Vec<&dyn rusqlite::types::ToSql> = param_values
        .iter()
        .map(|s| s as &dyn rusqlite::types::ToSql)
        .collect();

    let rows = stmt.query_map(param_refs.as_slice(), |row| {
        let dir: String = row.get(0)?;
        let name: String = row.get(1)?;
        let full_path = if dir == "/" {
            format!("/{name}")
        } else {
            format!("{dir}/{name}")
        };
        Ok(HddFileRow {
            dir,
            name,
            full_path,
            size: row.get::<_, i64>(2)? as u64,
            mtime: row.get(3)?,
            sorttime: row.get(4)?,
            kind: FileKind::from_i32(row.get(5)?),
            symlink_target: row.get(6)?,
            dev: row.get::<_, Option<i64>>(7)?.map(|v| v as u64),
            ino: row.get::<_, Option<i64>>(8)?.map(|v| v as u64),
        })
    });

    match rows {
        Ok(mapped) => mapped.filter_map(|r| r.ok()).collect(),
        Err(e) => {
            warn!("HDD query execution error: {}", e);
            vec![]
        }
    }
}

/// Cold-query fallback that evaluates the real matcher, current eligibility
/// and ranking before retaining a bounded top-K. SQL intentionally scans the
/// selected type instead of applying a lossy substring prefilter.
pub fn query_hdd_index_ranked<M, E, R>(
    conn: &Connection,
    type_filter: HddTypeFilter,
    limit: usize,
    mut matches: M,
    eligible: E,
    rank: R,
) -> (Vec<HddFileRow>, usize)
where
    M: FnMut(&str) -> bool,
    E: Fn(&HddFileRow) -> bool,
    R: Fn(&HddFileRow) -> (bool, bool),
{
    let type_clause = match type_filter {
        HddTypeFilter::File => " AND f.kind IN (0, 2, 5)",
        HddTypeFilter::Dir => " AND f.kind IN (1, 3)",
        HddTypeFilter::All => "",
    };
    let sql = format!(
        "SELECT d.path, f.name, f.size, f.mtime, f.sorttime,
                f.kind, f.symlink_target, f.dev, f.ino
         FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
         WHERE f.deleted = 0{type_clause}
         ORDER BY f.sorttime DESC"
    );
    let mut stmt = match conn.prepare_cached(&sql) {
        Ok(stmt) => stmt,
        Err(error) => {
            warn!("HDD ranked query prepare error: {}", error);
            return (vec![], 0);
        }
    };
    let rows = match stmt.query_map([], |row| {
        let dir: String = row.get(0)?;
        let name: String = row.get(1)?;
        let full_path = if dir == "/" {
            format!("/{name}")
        } else {
            format!("{dir}/{name}")
        };
        Ok(HddFileRow {
            dir,
            name,
            full_path,
            size: row.get::<_, i64>(2)? as u64,
            mtime: row.get(3)?,
            sorttime: row.get(4)?,
            kind: FileKind::from_i32(row.get(5)?),
            symlink_target: row.get(6)?,
            dev: row.get::<_, Option<i64>>(7)?.map(|value| value as u64),
            ino: row.get::<_, Option<i64>>(8)?.map(|value| value as u64),
        })
    }) {
        Ok(rows) => rows,
        Err(error) => {
            warn!("HDD ranked query execution error: {}", error);
            return (vec![], 0);
        }
    };

    let compare = |left: &(HddFileRow, bool, bool), right: &(HddFileRow, bool, bool)| {
        left.1
            .cmp(&right.1)
            .then_with(|| right.2.cmp(&left.2))
            .then_with(|| right.0.sorttime.cmp(&left.0.sorttime))
            .then_with(|| left.0.full_path.cmp(&right.0.full_path))
    };
    let mut best: Vec<(HddFileRow, bool, bool)> = Vec::with_capacity(limit.min(4_096));
    let mut total = 0;
    let retain_limit = limit.saturating_mul(2).max(4_096);
    for row in rows {
        let row = match row {
            Ok(row) => row,
            Err(error) => {
                warn!("HDD ranked query row error: {}", error);
                return (vec![], 0);
            }
        };
        if !matches(&row.full_path) || !eligible(&row) {
            continue;
        }
        total += 1;
        if limit == 0 {
            continue;
        }
        let (deprioritized, match_priority) = rank(&row);
        best.push((row, deprioritized, match_priority));
        if best.len() >= retain_limit && best.len() > limit {
            best.select_nth_unstable_by(limit - 1, &compare);
            best.truncate(limit);
        }
    }
    best.sort_unstable_by(&compare);
    best.truncate(limit);
    (best.into_iter().map(|(row, _, _)| row).collect(), total)
}

pub fn last_indexed_at(conn: &Connection, root: &str) -> Option<i64> {
    conn.query_row(
        "SELECT finished_at FROM index_runs WHERE root = ?1 AND success = 1 ORDER BY run_id DESC LIMIT 1",
        params![root],
        |row| row.get(0),
    )
    .ok()
}

fn index_finished_is_stale(finished_at: Option<i64>, now_ms: i64, max_age_ms: i64) -> bool {
    finished_at.is_none_or(|finished_at| now_ms.saturating_sub(finished_at) > max_age_ms)
}

fn is_mounted_root(root: &Path) -> bool {
    use rustix::fs::{statx, AtFlags, StatxFlags, CWD};

    if !root.is_dir() {
        return false;
    }
    let Some(parent) = root.parent() else {
        return false;
    };
    let Ok(root_stat) = statx(CWD, root, AtFlags::empty(), StatxFlags::MNT_ID) else {
        return false;
    };
    let Ok(parent_stat) = statx(CWD, parent, AtFlags::empty(), StatxFlags::MNT_ID) else {
        return false;
    };

    // Direct mount point (e.g. /run/media/user/DRIVE or /mnt/hdd when mounted)
    if root_stat.stx_mnt_id != parent_stat.stx_mnt_id {
        return true;
    }

    // Subdirectory within a mounted filesystem (an ancestor is a mountpoint)
    let mut current = parent;
    while let Some(ancestor_parent) = current.parent() {
        if let (Ok(curr_stat), Ok(ancestor_parent_stat)) = (
            statx(CWD, current, AtFlags::empty(), StatxFlags::MNT_ID),
            statx(CWD, ancestor_parent, AtFlags::empty(), StatxFlags::MNT_ID),
        ) {
            if curr_stat.stx_mnt_id != ancestor_parent_stat.stx_mnt_id
                && current != Path::new("/tmp")
                && current != Path::new("/run")
            {
                return true;
            }
        }
        current = ancestor_parent;
    }

    false
}

pub fn stale_hdd_roots(max_age: std::time::Duration) -> Vec<String> {
    let config = get_config();
    let mounted_roots: Vec<String> = config
        .hdd_roots
        .into_iter()
        .map(|root| crate::path_identity::encode_text(&normalize_path(&root)))
        .filter(|root| is_mounted_root(&crate::path_identity::decode_path(root)))
        .collect();
    if mounted_roots.is_empty() {
        return vec![];
    }
    let Some(db_path) = configured_db_path() else {
        return mounted_roots;
    };
    let Some(conn) = open_db_readonly(&db_path) else {
        return mounted_roots;
    };
    let now_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as i64;
    let max_age_ms = max_age.as_millis().min(i64::MAX as u128) as i64;

    mounted_roots
        .into_iter()
        .filter(|root| index_finished_is_stale(last_indexed_at(&conn, root), now_ms, max_age_ms))
        .collect()
}

/// Every root the warm index covers: the home tree, the extra/followed search
/// roots and the HDD roots. Nested roots are folded into their parent so no
/// subtree is crawled twice, and roots under an excluded prefix are skipped.
///
/// This mirrors what `fd` would scan live, so a keystroke can be
/// answered from RAM instead of walking the filesystem again.
pub fn warm_index_roots() -> Vec<String> {
    plan_index_roots(false)
}

/// Roots requested by configuration, including unavailable HDD mount points.
/// Full crawls try those paths so an unavailable configured drive is reported
/// as a partial run instead of disappearing from the coverage plan.
fn configured_crawl_roots() -> Vec<String> {
    plan_index_roots(true)
}

fn plan_index_roots(include_unavailable: bool) -> Vec<String> {
    let config = get_config();
    let mut roots: Vec<(String, bool)> = Vec::new();

    if let Some(home) = dirs::home_dir() {
        roots.push((crate::path_identity::encode_os_path(&home), false));
    }
    for root in &config.extra_roots {
        for expanded in crate::search::expand_roots(std::slice::from_ref(root)) {
            if crate::path_identity::decode_path(&expanded).is_dir() {
                roots.push((normalize_path(&expanded), false));
            }
        }
    }
    for root in &config.follow_symlinks_roots {
        for expanded in crate::search::expand_roots(std::slice::from_ref(root)) {
            if crate::path_identity::decode_path(&expanded).is_dir() {
                roots.push((normalize_path(&expanded), true));
            }
        }
    }
    for root in &config.hdd_roots {
        roots.push((crate::path_identity::encode_text(root), false));
    }

    let excludes = CompiledExcludeHandle::from_patterns(&[], &config.exclude_path_prefixes);
    roots.retain(|(root, _)| {
        !root.is_empty()
            && (include_unavailable || crate::path_identity::decode_path(root).is_dir())
            && !excludes.is_excluded(root)
    });
    // Shallowest first. Explicit followed roots stay separate even when they
    // sit under a normal root: the normal crawl records the alias itself but
    // deliberately does not descend through symlinked directories.
    roots.sort_by_key(|(root, _)| root.len());

    let mut kept: Vec<String> = Vec::with_capacity(roots.len());
    let mut explicit_followed: AHashSet<String> = AHashSet::new();
    for (root, follow) in roots {
        if follow {
            if explicit_followed.insert(root.clone()) && !kept.contains(&root) {
                kept.push(root);
            }
            continue;
        }
        let covered = kept.iter().any(|parent| {
            *parent == "/" || root == *parent || root.starts_with(&format!("{parent}/"))
        });
        if !covered && !kept.contains(&root) {
            kept.push(root);
        }
    }
    kept
}

/// Crawls every warm root into `db_path` and reloads the in-memory arena.
///
/// The old trigram FTS pass is gone: the arena answers queries, so the crawl
/// only pays for metadata plus the incremental text extraction pass.
pub fn crawl_all_roots(db_path: &Path) -> Result<Vec<(String, CrawlStats)>, String> {
    crawl_all_roots_inner(db_path, true)
}

/// Root crawl for the one-shot indexer.
///
/// That process exits as soon as the crawl finishes, so building the query
/// arena would allocate the whole index — and its resident text — for nothing.
/// The GUI loads the arena on its own schedule.
pub fn crawl_all_roots_without_arena(db_path: &Path) -> Result<Vec<(String, CrawlStats)>, String> {
    crawl_all_roots_inner(db_path, false)
}

fn crawl_all_roots_inner(
    db_path: &Path,
    reload_arena: bool,
) -> Result<Vec<(String, CrawlStats)>, String> {
    let conn = open_db(db_path).map_err(|e| e.to_string())?;
    let coverage_signature = configured_coverage_signature();
    // The refresh keeps its own progress between ticks; a full crawl has just
    // re-read every directory, so its sweep starts over from the top.
    reset_refresh_cursor(&conn);
    let exclude_patterns = get_exclude_patterns();
    let exclude_prefixes = get_exclude_path_prefixes();
    let roots = configured_crawl_roots();
    let mut results = Vec::new();

    for root in &roots {
        match crawl_root_with_excludes_no_fts(&conn, root, &exclude_patterns, &exclude_prefixes) {
            Ok(stats) => results.push((root.clone(), stats)),
            Err(e) => {
                warn!("Failed to crawl root '{}': {}", root, e);
                results.push((
                    root.clone(),
                    CrawlStats {
                        errors: 1,
                        ..Default::default()
                    },
                ));
            }
        }
    }

    // Extracted text is shared with the GUI's own loop: whoever takes the
    // index lock does the pass, so a crawl and the running app never read the
    // same screenshots or PDFs twice.
    match try_lock_index(db_path) {
        Some(_lock) => {
            match index_image_text(&conn, &ocr_roots(), MAX_IMAGES_PER_RUN) {
                Ok(count) if count > 0 => info!("OCR: indexed text of {} image(s)", count),
                Ok(_) => {}
                Err(e) => warn!("Image OCR pass failed (non-fatal): {}", e),
            }
            if let Err(e) = pdf_text::index_pdf_text(&conn, pdf_text::MAX_PDFS_PER_RUN) {
                warn!("PDF text pass failed (non-fatal): {}", e);
            }
        }
        None => info!("Another index job is running; text extraction is left to it"),
    }

    if !results.is_empty()
        && coverage_signature == configured_coverage_signature()
        && results.iter().all(|(_, stats)| stats.complete())
    {
        if let Err(error) = store_coverage_signature(&conn, &coverage_signature) {
            warn!("Could not record completed index coverage: {}", error);
        }
    }

    purge_tombstones(&conn);
    conn.execute_batch("PRAGMA optimize;").ok();
    if reload_arena {
        reload_in_memory_index(db_path);
    }
    Ok(results)
}

// ---------------------------------------------------------------------------
// Incremental refresh (freshness between full crawls)
// ---------------------------------------------------------------------------

const REFRESH_CURSOR_KEY: &str = "refresh_cursor_path";
/// Directories stat'ed per tick while changes are still being found. A full
/// pass over a home-sized tree is a few hundred thousand `stat` calls, so the
/// sweep is sliced across ticks instead of blocking the loop for that long:
/// 40k keeps a catch-up tick near 200 ms.
const REFRESH_ACTIVE_BATCH: usize = 40_000;
/// The idle sweep is deliberately much smaller and slower. Re-stat'ing an
/// unchanging 100k-directory tree every second pins several cores for nothing;
/// 10k directories every 10 seconds still covers the tree in ~90 seconds while
/// using only a few percent of one core.
const REFRESH_IDLE_BATCH: usize = 10_000;
const REFRESH_ACTIVE_INTERVAL: std::time::Duration = std::time::Duration::from_secs(1);
const REFRESH_IDLE_INTERVAL: std::time::Duration = std::time::Duration::from_secs(10);
const ARENA_RELOAD_INTERVAL: std::time::Duration = std::time::Duration::from_secs(5 * 60);
/// Sweep-reported changes that force an arena rebuild at the next check.
///
/// The live overlay bridges rows the arena has not loaded yet, but it is capped
/// (`live_watch::OVERLAY_CAP`, 20k entries) and drops its oldest entries first.
/// Folding a batch this size into the arena keeps those rows durable there with
/// room to spare, so an evicted overlay entry can never hide an indexed file.
const SWEEP_CHANGES_BEFORE_ARENA_RELOAD: usize = 1_000;
// The bridge must have room for at least four reload batches; a smaller overlay
// would evict rows the arena has not loaded yet.
const _: () = assert!(SWEEP_CHANGES_BEFORE_ARENA_RELOAD * 4 <= crate::live_watch::OVERLAY_CAP);
/// How often the parked loop checks whether the window has regained focus.
const REFRESH_PAUSED_POLL: std::time::Duration = std::time::Duration::from_secs(1);
/// A GUI session can also be searching while the directory sweep runs. Keep
/// metadata fan-out bounded so scanning does not borrow every Rayon worker or
/// issue a burst of tens of thousands of concurrent filesystem stats.
static REFRESH_POOL: Lazy<rayon::ThreadPool> = Lazy::new(|| {
    rayon::ThreadPoolBuilder::new()
        .num_threads(2)
        .thread_name(|index| format!("es-refresh-{index}"))
        .build()
        .expect("failed to build bounded index-refresh pool")
});

/// Paths added and removed since the last tick, plus whether this tick reached
/// the end of the directory table (and therefore completed a full sweep).
#[derive(Debug, Default)]
pub struct RefreshReport {
    pub added: Vec<String>,
    pub removed: Vec<String>,
    pub reached_end: bool,
}

fn now_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as i64
}

fn read_refresh_cursor(conn: &Connection) -> String {
    conn.query_row(
        "SELECT value FROM settings WHERE key = ?1",
        [REFRESH_CURSOR_KEY],
        |row| row.get(0),
    )
    .unwrap_or_default()
}

fn write_refresh_cursor(conn: &Connection, cursor: &str) {
    if let Err(e) = conn.execute(
        "INSERT OR REPLACE INTO settings (key, value) VALUES (?1, ?2)",
        params![REFRESH_CURSOR_KEY, cursor],
    ) {
        warn!("Could not store refresh cursor: {}", e);
    }
}

/// Forgets where the sweep got to, so the next tick starts from the beginning.
/// Used after a full crawl, which has just re-read everything anyway.
pub fn reset_refresh_cursor(conn: &Connection) {
    write_refresh_cursor(conn, "");
}

/// Re-indexes the directories whose mtime moved since the index last read them.
///
/// Adding or removing a file stamps its directory with the current time, and
/// the index stores that stamp for every directory it has read. Comparing the
/// two finds exactly the folders that changed -- no watermark to get wrong (a
/// stored mtime is by definition never *newer* than the scan that wrote it, so
/// a time-based filter would never select anything) and no need to walk the
/// tree. The sweep is sliced by path across ticks so it stays cheap.
///
/// Roots are directory rows like any other now, so a file created directly in a
/// root is found by the same comparison.
pub fn refresh_changed_directories(conn: &Connection) -> Result<RefreshReport, String> {
    refresh_changed_directories_with_batch(conn, REFRESH_ACTIVE_BATCH)
}

fn refresh_changed_directories_with_batch(
    conn: &Connection,
    sweep_batch: usize,
) -> Result<RefreshReport, String> {
    use rayon::prelude::*;
    use std::os::unix::fs::MetadataExt;

    let started = now_ms();
    let cursor = read_refresh_cursor(conn);

    let mut stmt = conn
        .prepare_cached(
            "SELECT path, root, mtime, mtime_ns, link_ctime_ns FROM hdd_dirs
             WHERE path > ?1
             ORDER BY path ASC LIMIT ?2",
        )
        .map_err(|e| e.to_string())?;
    let sweep: Vec<(String, String, i64, i64, i64)> = stmt
        .query_map(params![cursor, sweep_batch as i64], |row| {
            Ok((
                row.get(0)?,
                row.get(1)?,
                row.get(2)?,
                row.get(3)?,
                row.get(4)?,
            ))
        })
        .map_err(|e| e.to_string())?
        .filter_map(Result::ok)
        .collect();

    let reached_end = sweep.len() < sweep_batch;
    write_refresh_cursor(
        conn,
        if reached_end {
            ""
        } else {
            sweep
                .last()
                .map(|(path, _, _, _, _)| path.as_str())
                .unwrap_or("")
        },
    );

    // Directory stamps are nanosecond precise. Keep recently indexed folders
    // warm for one second so a burst of creates is reconciled promptly.
    let now_ns = started * 1_000_000;
    let directories: Vec<(String, String)> = REFRESH_POOL.install(|| {
        sweep
            .into_par_iter()
            .filter_map(
                |(path, root, _stored_mtime, stored_mtime_ns, stored_link_ctime_ns)| {
                    let fs_path = crate::path_identity::decode_path(&path);
                    let metadata = std::fs::metadata(&fs_path).ok()?;
                    let disk_mtime_ns = metadata.mtime() * 1_000_000_000 + metadata.mtime_nsec();
                    let disk_link_ctime_ns = crawler::dir_link_ctime_ns(&fs_path);
                    (disk_mtime_ns != stored_mtime_ns
                        || disk_link_ctime_ns != stored_link_ctime_ns
                        || stored_mtime_ns >= now_ns - 1_000_000_000)
                        .then_some((path, root))
                },
            )
            .collect()
    });

    if directories.is_empty() {
        purge_tombstones(conn);
        return Ok(RefreshReport {
            reached_end,
            ..Default::default()
        });
    }

    let excludes = CompiledExcludeHandle::from_config_cache();
    let run_ts = started;
    let mut stats = CrawlStats::default();
    let mut added: Vec<String> = Vec::new();
    let mut removed: Vec<String> = Vec::new();
    let mut batch: Vec<crawler::CrawlEntry> = Vec::with_capacity(1024);

    for (dir, root) in &directories {
        if let Err(e) = refresh_one_directory(
            conn,
            &crate::path_identity::decode_path(dir),
            root,
            &excludes,
            run_ts,
            &mut batch,
            &mut added,
            &mut removed,
            &mut stats,
        ) {
            warn!("Could not refresh {}: {}", dir, e);
        }
    }
    if !batch.is_empty() {
        crawler::insert_batch(conn, &batch, &mut stats).map_err(|e| e.to_string())?;
    }

    added.sort_unstable();
    added.dedup();
    removed.sort_unstable();
    removed.dedup();
    purge_tombstones(conn);
    Ok(RefreshReport {
        added,
        removed,
        reached_end,
    })
}

/// Re-reads one directory's direct entries and walks any subdirectory the
/// index has never seen (a newly created or moved-in tree).
#[allow(clippy::too_many_arguments)]
fn refresh_one_directory(
    conn: &Connection,
    dir: &Path,
    root: &str,
    excludes: &CompiledExcludeHandle,
    run_ts: i64,
    batch: &mut Vec<crawler::CrawlEntry>,
    added: &mut Vec<String>,
    removed: &mut Vec<String>,
    stats: &mut CrawlStats,
) -> Result<(), rusqlite::Error> {
    // The directory's own *file* row is written by its parent being re-read,
    // which does not happen here. Without this its mtime (and so its place in
    // "newest" ordering) would stay at the value the last full crawl saw.
    if let Ok(metadata) = std::fs::symlink_metadata(dir) {
        if let Some(parent) = dir.parent().and_then(|parent| parent.to_str()) {
            let parent_id: Option<i64> = conn
                .query_row("SELECT id FROM hdd_dirs WHERE path = ?1", [parent], |row| {
                    row.get(0)
                })
                .ok();
            // A root has no parent row (the crawl starts at it), so it is
            // skipped here, exactly like during a crawl.
            if let Some(parent_id) = parent_id {
                let name = dir
                    .file_name()
                    .unwrap_or_default()
                    .to_string_lossy()
                    .to_string();
                let is_dir = metadata.file_type().is_dir();
                let is_symlink = metadata.file_type().is_symlink();
                let kind = crawler::file_kind(dir, &metadata, is_dir, is_symlink);
                batch.push(crawler::entry_for_path(
                    parent_id, dir, name, &metadata, kind, run_ts,
                ));
            }
        }
    }

    let mut subdirs: Vec<PathBuf> = Vec::new();
    index_directory_entries(
        conn,
        dir,
        root,
        excludes,
        run_ts,
        batch,
        added,
        removed,
        stats,
        &mut subdirs,
    )?;

    for subdir in subdirs {
        let Some(path) = subdir.to_str() else {
            continue;
        };
        let known: i64 = conn
            .query_row(
                "SELECT EXISTS(SELECT 1 FROM hdd_dirs WHERE path = ?1)",
                [path],
                |row| row.get(0),
            )
            .unwrap_or(0);
        if known == 0 {
            index_subtree(
                conn, &subdir, root, excludes, run_ts, batch, added, removed, stats,
            )?;
        }
    }
    Ok(())
}

#[allow(clippy::too_many_arguments)]
fn index_subtree(
    conn: &Connection,
    top: &Path,
    root: &str,
    excludes: &CompiledExcludeHandle,
    run_ts: i64,
    batch: &mut Vec<crawler::CrawlEntry>,
    added: &mut Vec<String>,
    removed: &mut Vec<String>,
    stats: &mut CrawlStats,
) -> Result<(), rusqlite::Error> {
    let mut stack = vec![top.to_path_buf()];
    while let Some(current) = stack.pop() {
        let mut nested: Vec<PathBuf> = Vec::new();
        index_directory_entries(
            conn,
            &current,
            root,
            excludes,
            run_ts,
            batch,
            added,
            removed,
            stats,
            &mut nested,
        )?;
        stack.extend(nested);
    }
    Ok(())
}

/// Re-reads one directory and writes only what differs from the index.
///
/// The comparison is what keeps the refresh cheap and, more importantly, what
/// keeps `added` honest: reporting every entry of every re-read directory would
/// flood the live overlay with paths that have been indexed for hours (a busy
/// `/tmp` alone churns thousands of them per tick), pushing genuinely new files
/// out of it before a query can see them.
#[allow(clippy::too_many_arguments)]
fn index_directory_entries(
    conn: &Connection,
    dir: &Path,
    root: &str,
    excludes: &CompiledExcludeHandle,
    run_ts: i64,
    batch: &mut Vec<crawler::CrawlEntry>,
    added: &mut Vec<String>,
    removed: &mut Vec<String>,
    stats: &mut CrawlStats,
    subdirs: &mut Vec<PathBuf>,
) -> Result<(), rusqlite::Error> {
    use std::os::unix::fs::MetadataExt;

    stats.dirs_visited += 1;
    let dir_str = dir.to_string_lossy().to_string();
    let entries = match std::fs::read_dir(dir) {
        Ok(entries) => entries,
        Err(error) => {
            debug!("Cannot read dir {}: {}", dir.display(), error);
            stats.errors += 1;
            return Ok(());
        }
    };

    // The directory row itself: its stamp is what the sweep compares, so it has
    // to be refreshed here or the same folder is re-read on every tick.
    let initial_mtime = crawler::dir_mtime(dir);
    let initial_mtime_ns = crawler::dir_mtime_ns(dir);
    let initial_link_ctime_ns = crawler::dir_link_ctime_ns(dir);
    let dir_id = crawler::ensure_dir_row(
        conn,
        root,
        &dir_str,
        initial_mtime,
        initial_mtime_ns,
        initial_link_ctime_ns,
        run_ts,
    )?;

    // name -> (mtime, size, ctime_ns, kind) as the index currently has it. Entries still
    // in this map once the directory has been walked no longer exist.
    let mut known: AHashMap<String, (i64, i64, i64, i32)> = AHashMap::new();
    {
        let mut stmt = conn.prepare_cached(
            "SELECT name, mtime, size, ctime_ns, kind FROM hdd_files WHERE deleted = 0 AND dir_id = ?1",
        )?;
        let mut rows = stmt.query([dir_id])?;
        while let Some(row) = rows.next()? {
            known.insert(
                row.get(0)?,
                (row.get(1)?, row.get(2)?, row.get(3)?, row.get(4)?),
            );
        }
    }

    let mut complete = true;
    for entry in entries {
        let entry = match entry {
            Ok(entry) => entry,
            Err(error) => {
                debug!("Could not read an entry in {}: {}", dir.display(), error);
                stats.errors += 1;
                complete = false;
                continue;
            }
        };
        let path = entry.path();
        let Some(path_str) = path.to_str().map(str::to_string) else {
            stats.errors += 1;
            complete = false;
            continue;
        };
        if excludes.is_excluded(&path_str) {
            continue;
        }
        let name = path
            .file_name()
            .unwrap_or_default()
            .to_string_lossy()
            .to_string();
        let previous = known.remove(&name);
        let metadata = match std::fs::symlink_metadata(&path) {
            Ok(metadata) => metadata,
            Err(_) => {
                stats.errors += 1;
                complete = false;
                continue;
            }
        };
        let file_type = metadata.file_type();
        let is_dir = file_type.is_dir();
        let is_symlink = file_type.is_symlink();
        let kind = crawler::file_kind(&path, &metadata, is_dir, is_symlink);

        let mtime = metadata.mtime();
        let ctime_ns = metadata.ctime() * 1_000_000_000 + metadata.ctime_nsec();
        let size = if is_dir { 0 } else { metadata.len() as i64 };
        if let Some((known_mtime, known_size, known_ctime_ns, known_kind)) = previous {
            if known_mtime == mtime
                && known_size == size
                && known_ctime_ns == ctime_ns
                && known_kind == kind as i32
            {
                continue;
            }
        } else {
            // Not indexed before: this is the news the live overlay needs.
            added.push(path_str.clone());
        }

        if is_dir && !is_symlink {
            subdirs.push(path.clone());
        }
        batch.push(crawler::entry_for_path(
            dir_id,
            &path,
            name.clone(),
            &metadata,
            kind,
            run_ts,
        ));

        if batch.len() >= 1024 {
            crawler::insert_batch(conn, batch, stats)?;
            batch.clear();
        }
    }

    let final_mtime_ns = crawler::dir_mtime_ns(dir);
    let final_link_ctime_ns = crawler::dir_link_ctime_ns(dir);
    if final_mtime_ns != initial_mtime_ns || final_link_ctime_ns != initial_link_ctime_ns {
        complete = false;
        stats.errors += 1;
    }
    if complete {
        conn.execute(
            "UPDATE hdd_dirs SET mtime = ?1, mtime_ns = ?2, link_ctime_ns = ?3,
                 refreshed_at = ?4 WHERE id = ?5",
            params![
                crawler::dir_mtime(dir),
                final_mtime_ns,
                final_link_ctime_ns,
                run_ts,
                dir_id
            ],
        )?;

        for (name, (_, _, _, kind)) in known {
            conn.execute(
                "DELETE FROM hdd_files WHERE dir_id = ?1 AND name = ?2",
                params![dir_id, name],
            )?;
            conn.execute(
                "DELETE FROM hdd_images WHERE dir_id = ?1 AND name = ?2",
                params![dir_id, name],
            )?;
            let prefix = dir_str.trim_end_matches('/');
            let child_path = format!("{prefix}/{name}");
            removed.push(child_path.clone());

            // Use a literal path-boundary predicate; LIKE treats `_`, `%`, and
            // ASCII case as pattern syntax and can delete sibling directories.
            if FileKind::from_i32(kind).is_dir_like() {
                conn.execute(
                    "DELETE FROM hdd_files
                      WHERE dir_id IN (
                            SELECT id FROM hdd_dirs
                             WHERE path = ?1
                                OR (?1 = '/' AND substr(path, 1, 1) = '/')
                                OR substr(path, 1, length(?1) + 1) = ?1 || '/')",
                    [&child_path],
                )?;
                conn.execute(
                    "DELETE FROM hdd_images
                      WHERE dir_id IN (
                          SELECT id FROM hdd_dirs
                           WHERE path = ?1
                              OR (?1 = '/' AND substr(path, 1, 1) = '/')
                              OR substr(path, 1, length(?1) + 1) = ?1 || '/')",
                    [&child_path],
                )?;
                conn.execute(
                    "DELETE FROM hdd_dirs
                      WHERE path = ?1
                         OR (?1 = '/' AND substr(path, 1, 1) = '/')
                         OR substr(path, 1, length(?1) + 1) = ?1 || '/'",
                    [&child_path],
                )?;
            }
        }
    } else {
        // Preserve every possibly-live row and retry this folder next sweep.
        conn.execute(
            "UPDATE hdd_dirs SET mtime = 0, mtime_ns = 0, link_ctime_ns = 0 WHERE id = ?1",
            [dir_id],
        )?;
    }
    Ok(())
}

/// Whether the running arena has to be rebuilt at this check.
///
/// A rebuild re-reads the whole index and holds the new arena alongside the old
/// one, so it is only worth doing when the answers would change: another
/// connection committed (`PRAGMA data_version` moves for other connections
/// only), or the sweep has reported enough of its own changes that the live
/// overlay must hand them over before it starts evicting. The first check after
/// a (re)connect has no previous version and rebuilds to be safe; a pragma that
/// cannot be read does the same rather than pinning a stale arena.
fn arena_needs_reload(
    previous_data_version: Option<i64>,
    current_data_version: Option<i64>,
    pending_sweep_changes: usize,
) -> bool {
    let committed_elsewhere = match (previous_data_version, current_data_version) {
        (None, _) => true,
        (Some(previous), Some(current)) => previous != current,
        (Some(_), None) => true,
    };
    committed_elsewhere || pending_sweep_changes >= SWEEP_CHANGES_BEFORE_ARENA_RELOAD
}

/// Background freshness loop: applies the incremental refresh and, on its
/// periodic check, folds a full crawl from the systemd timer — or a batch of
/// its own sweep changes — back into a long-running GUI session's arena.
///
/// The sweep is adaptive. While changes are being found it runs every second so
/// recent files show up quickly; once a complete pass is quiet it drops to a
/// small idle batch every ten seconds. The old fixed 40k-directories-per-second
/// sweep kept several cores busy forever on an otherwise idle app.
pub fn run_incremental_refresh_loop(db_path: PathBuf) {
    let mut db_path = db_path;
    let mut conn = open_db_light(&db_path).ok();
    let mut last_reload = std::time::Instant::now();
    // `PRAGMA data_version` of the last arena reload, from this connection.
    // Only another connection's commit changes it.
    let mut arena_data_version: Option<i64> = None;
    // Change paths the sweep reported since the last rebuild; they are in the
    // database and the overlay, but not yet in the arena.
    let mut pending_sweep_changes: usize = 0;
    let mut last_coverage_attempt = None;
    let mut active = true;
    loop {
        // Unfocused window: park before doing any stat/SQLite work. Sleeping in
        // short slices keeps refocus responsive without a condvar.
        if !crate::ffi::ui_is_active() {
            active = true;
            std::thread::sleep(REFRESH_PAUSED_POLL);
            continue;
        }
        // Wait for the startup arena load before inspecting coverage or opening
        // a write connection; otherwise configured_index_coverage_ready() reads
        // None and starts a full crawl on every launch.
        if crate::ffi::initial_index_loading() {
            std::thread::sleep(std::time::Duration::from_millis(50));
            continue;
        }

        if let Some(selected_db_path) = configured_db_path() {
            if configured_db_path_changed(&db_path, &selected_db_path) {
                info!(
                    "Switching warm-index refresh to configured database {}",
                    selected_db_path.display()
                );
                db_path = selected_db_path;
                conn = None;
                arena_data_version = None;
                reload_in_memory_index(&db_path);
                last_reload = std::time::Instant::now()
                    .checked_sub(ARENA_RELOAD_INTERVAL)
                    .unwrap_or_else(std::time::Instant::now);
                last_coverage_attempt = None;
                active = true;
            }
        }

        if conn.is_none() {
            match open_db_light(&db_path) {
                Ok(opened) => conn = Some(opened),
                Err(error) => {
                    warn!("Could not open selected warm-index DB: {}", error);
                    std::thread::sleep(REFRESH_PAUSED_POLL);
                    continue;
                }
            }
        }

        let coverage_retry = std::time::Duration::from_secs(10 * 60);
        let coverage_due = last_coverage_attempt
            .is_none_or(|last: std::time::Instant| last.elapsed() >= coverage_retry);
        if coverage_due && !configured_index_coverage_ready() {
            last_coverage_attempt = Some(std::time::Instant::now());
            match try_lock_index(&db_path) {
                Some(_lock) => match crawl_all_roots(&db_path) {
                    Ok(results) => {
                        if let Some(summary) = crawl_partial_summary(&results) {
                            warn!("Configured index coverage remains partial: {}", summary);
                        } else {
                            info!("Configured index roots refreshed successfully");
                        }
                        conn = open_db_light(&db_path).ok();
                        arena_data_version = None;
                        last_reload = std::time::Instant::now();
                        active = true;
                    }
                    Err(error) => warn!("Configured index refresh failed: {}", error),
                },
                None => debug!("Another index job is active; deferring configured-root refresh"),
            }
            std::thread::sleep(REFRESH_ACTIVE_INTERVAL);
            continue;
        }

        let tick_started = std::time::Instant::now();
        let base_interval = if active {
            REFRESH_ACTIVE_INTERVAL
        } else {
            REFRESH_IDLE_INTERVAL
        };
        let batch = if active {
            REFRESH_ACTIVE_BATCH
        } else {
            REFRESH_IDLE_BATCH
        };

        let Some(conn) = conn.as_ref() else {
            std::thread::sleep(REFRESH_PAUSED_POLL);
            continue;
        };
        match refresh_changed_directories_with_batch(conn, batch) {
            Ok(report) => {
                let changed = !report.added.is_empty() || !report.removed.is_empty();
                if changed {
                    crate::search::record_live_changes(&report.added, &report.removed);
                    pending_sweep_changes += report.added.len() + report.removed.len();
                }
                // Stay fast while work is arriving; only back off after a full
                // sweep has seen no changes at all.
                if changed {
                    active = true;
                } else if report.reached_end {
                    active = false;
                }
            }
            Err(e) => warn!("Warm-index refresh failed: {}", e),
        }

        if last_reload.elapsed() >= ARENA_RELOAD_INTERVAL {
            last_reload = std::time::Instant::now();
            // Rebuilding the arena doubles its resident size while the old copy
            // still serves queries, so it is driven by what would change the
            // answers rather than by the clock: see `arena_needs_reload`.
            let version = conn
                .query_row("PRAGMA data_version", [], |row| row.get::<_, i64>(0))
                .ok();
            let changed = arena_needs_reload(arena_data_version, version, pending_sweep_changes);
            arena_data_version = version;
            if changed {
                pending_sweep_changes = 0;
                reload_in_memory_index(&db_path);
            }
        }
        // A sweep over a very large tree can cost more than the interval; stay
        // idle for several times its own duration so the background thread
        // cannot pin a core, at the price of a slower cadence on huge indexes.
        let idle = base_interval.max(tick_started.elapsed().saturating_mul(4));
        std::thread::sleep(idle);
    }
}

// ---------------------------------------------------------------------------
// Extracted-text schedule
// ---------------------------------------------------------------------------

/// How often the app re-reads image and PDF text on its own, on top of the
/// hourly systemd crawl.
const TEXT_INDEX_INTERVAL: std::time::Duration = std::time::Duration::from_secs(60 * 60);
/// A pass is capped, so a backlog is worked off in follow-up passes.
const TEXT_INDEX_FOLLOW_UP_INTERVAL: std::time::Duration = std::time::Duration::from_secs(2 * 60);
const TEXT_INDEX_RETRY_INTERVAL: std::time::Duration = std::time::Duration::from_secs(10 * 60);

/// Exclusive lock shared by index jobs, so the hourly crawl and a running GUI
/// never read the same images or PDFs at the same time (both are CPU bound).
///
/// The lock lives next to the database and is released when the file handle is
/// dropped, including on process death.
pub struct IndexJobLock {
    _file: std::fs::File,
}

fn index_lock_path(db_path: &Path) -> PathBuf {
    db_path.with_file_name("hdd_index.lock")
}

/// Takes the index-job lock without waiting. `None` means another crawl or text
/// pass already holds it.
pub fn try_lock_index(db_path: &Path) -> Option<IndexJobLock> {
    let file = std::fs::OpenOptions::new()
        .create(true)
        .write(true)
        .truncate(false)
        .open(index_lock_path(db_path))
        .map_err(|e| warn!("Cannot open index lock: {}", e))
        .ok()?;
    rustix::fs::flock(&file, rustix::fs::FlockOperation::NonBlockingLockExclusive).ok()?;
    Some(IndexJobLock { _file: file })
}

/// Reads text out of binary files once at startup and then hourly: OCR for
/// images under the home tree, the text layer for the PDFs under
/// `pdf_text_roots`.
///
/// The pass is skipped while another index job holds the lock: that job runs
/// the same extraction itself, so there is nothing to duplicate.
pub fn run_index_text_loop(db_path: PathBuf) {
    let mut db_path = db_path;
    let mut next_at = std::time::Instant::now();
    let mut last_pdf_roots: Vec<String> = Vec::new();
    loop {
        if let Some(selected_db_path) = configured_db_path() {
            db_path = selected_db_path;
        }
        // Picking a PDF directory in Settings must not wait for the next hourly
        // tick, and clearing the list has to purge its text right away.
        let pdf_roots = pdf_text::pdf_text_roots();
        if pdf_roots != last_pdf_roots {
            last_pdf_roots = pdf_roots;
            next_at = std::time::Instant::now();
        }
        if ocr_roots().is_empty() && last_pdf_roots.is_empty() {
            // Nothing is selected: keep watching for a settings change.
            std::thread::sleep(std::time::Duration::from_secs(30));
            continue;
        }
        // No extraction while the window is unfocused or the initial arena load
        // is running: tesseract and pdftotext are CPU bound and the backlog is
        // just as well worked off once the window is ready.
        if !crate::ffi::ui_is_active() || crate::ffi::initial_index_loading() {
            std::thread::sleep(std::time::Duration::from_secs(5));
            continue;
        }
        if std::time::Instant::now() >= next_at {
            let interval = match try_lock_index(&db_path) {
                // The connection only lives for the pass, so an idle app keeps
                // no page cache or mmap window for an hourly job.
                Some(_lock) => match open_db_light(&db_path) {
                    Ok(conn) => run_text_index_pass(&conn),
                    Err(e) => {
                        warn!("Text indexing disabled: {}", e);
                        TEXT_INDEX_INTERVAL
                    }
                },
                None => {
                    debug!("Index job already running; skipping text extraction");
                    TEXT_INDEX_RETRY_INTERVAL
                }
            };
            next_at = std::time::Instant::now() + interval;
        }
        std::thread::sleep(std::time::Duration::from_secs(30));
    }
}

/// Runs both extraction passes and reports how long to wait before the next
/// attempt: a pass that hit its per-run cap needs a quick follow-up, while a
/// finished one waits for the hourly tick.
fn run_text_index_pass(conn: &Connection) -> std::time::Duration {
    let mut ran_out = false;
    let image_roots = ocr_roots();
    if !image_roots.is_empty() {
        match index_image_text(conn, &image_roots, MAX_IMAGES_PER_RUN) {
            Ok(0) => {}
            Ok(count) => {
                info!("OCR: indexed text of {} image(s)", count);
                ran_out |= count >= MAX_IMAGES_PER_RUN;
            }
            Err(e) => {
                warn!("Image OCR pass failed: {}", e);
                return TEXT_INDEX_RETRY_INTERVAL;
            }
        }
    }
    match pdf_text::index_pdf_text(conn, pdf_text::MAX_PDFS_PER_RUN) {
        Ok(count) => ran_out |= count >= pdf_text::MAX_PDFS_PER_RUN,
        Err(e) => {
            warn!("PDF text pass failed: {}", e);
            return TEXT_INDEX_RETRY_INTERVAL;
        }
    }
    if ran_out {
        TEXT_INDEX_FOLLOW_UP_INTERVAL
    } else {
        TEXT_INDEX_INTERVAL
    }
}

fn is_image_path(path: &str) -> bool {
    Path::new(path)
        .extension()
        .and_then(|ext| ext.to_str())
        .map(|ext| {
            OCR_IMAGE_EXTENSIONS
                .iter()
                .any(|known| ext.eq_ignore_ascii_case(known))
        })
        .unwrap_or(false)
}

/// Reads the text inside one image with `program`. A successful blank result is
/// distinct from a failed or timed out helper so the latter remains retryable.
fn ocr_image_text_with(program: &Path, language: &str, path: &Path) -> Result<String, ()> {
    use std::io::Read;

    let mut child = std::process::Command::new(program)
        .arg(path)
        .args(["stdout", "-l", language])
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::piped())
        .stderr(std::process::Stdio::null())
        .spawn()
        .map_err(|_| ())?;

    // Drain stdout on a helper thread first: tesseract can emit more than a
    // pipe buffer, and waiting for it to exit before reading would deadlock.
    let mut stdout = child.stdout.take().ok_or(())?;
    let reader = std::thread::spawn(move || {
        let mut bytes = Vec::with_capacity(4096);
        stdout
            .by_ref()
            .take(MAX_OCR_TEXT_BYTES as u64 + 1)
            .read_to_end(&mut bytes)
            .map(|_| bytes)
    });

    let deadline = std::time::Instant::now() + OCR_TIMEOUT;
    let status = loop {
        match child.try_wait() {
            Ok(Some(status)) => break Some(status),
            Ok(None) if std::time::Instant::now() < deadline => {
                std::thread::sleep(std::time::Duration::from_millis(20));
            }
            Ok(None) => {
                let _ = child.kill();
                let _ = child.wait();
                break None;
            }
            Err(_) => {
                let _ = child.kill();
                break None;
            }
        }
    };

    let bytes = reader.join().map_err(|_| ())?.map_err(|_| ())?;
    if !status.is_some_and(|status| status.success()) {
        return Err(());
    }

    let mut text = String::from_utf8_lossy(&bytes).into_owned();
    text = text.split_whitespace().collect::<Vec<_>>().join(" ");
    if text.len() > MAX_OCR_TEXT_BYTES {
        // `truncate` panics on a non-char boundary: walk back to one first.
        let mut end = MAX_OCR_TEXT_BYTES;
        while end > 0 && !text.is_char_boundary(end) {
            end -= 1;
        }
        text.truncate(end);
        if let Some(boundary) = text.rfind(' ') {
            text.truncate(boundary);
        }
    }
    Ok(text.trim().to_string())
}

/// The only root image text is read from: the home tree.
///
/// Screenshots, scans and notes live there. The other indexed roots (`/tmp`,
/// `/dev/shm`, media mounts) are churn and caches; OCR'ing them would cost
/// minutes per pass and answer nothing worth searching.
pub fn ocr_roots() -> Vec<String> {
    let Some(home) = dirs::home_dir() else {
        return vec![];
    };
    let home = crate::path_identity::encode_os_path(&home);
    if crate::path_identity::decode_path(&home).is_dir() {
        vec![home]
    } else {
        Vec::new()
    }
}

/// OCRs newly added or modified images under `roots`, up to `max_images` per
/// run. Unchanged images are skipped by their stored mtime, so a repeated
/// hourly pass costs one indexed lookup per image and no OCR at all.
fn index_image_text(
    conn: &Connection,
    roots: &[String],
    max_images: usize,
) -> Result<usize, rusqlite::Error> {
    let Some(language) = OCR_LANGUAGE.as_deref() else {
        return Ok(0);
    };
    index_image_text_with(conn, roots, max_images, Path::new("tesseract"), language)
}

fn index_image_text_with(
    conn: &Connection,
    roots: &[String],
    max_images: usize,
    program: &Path,
    language: &str,
) -> Result<usize, rusqlite::Error> {
    if max_images == 0 {
        return Ok(0);
    }

    let extension_filter = OCR_IMAGE_EXTENSIONS
        .iter()
        .map(|ext| format!("f.name LIKE '%{ext}'"))
        .collect::<Vec<_>>()
        .join(" OR ");
    // Newest first: a screenshot taken a minute ago matters more than the
    // backlog of old images, and the run is capped.
    //
    // The path is needed by tesseract, so it is rebuilt here once per candidate
    // instead of being stored on every row.
    let sql = format!(
        "SELECT d.path, f.name, f.dir_id, f.mtime, f.size
           FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
           LEFT JOIN hdd_image_failures x ON x.dir_id = f.dir_id AND x.name = f.name
          WHERE f.deleted = 0 AND d.root = ?1 AND f.kind IN (0, 5) AND ({extension_filter})
            AND (x.last_attempt_at IS NULL OR ?2 - x.last_attempt_at >= 3600000)
          ORDER BY f.mtime DESC"
    );

    let mut seen = conn.prepare("SELECT mtime FROM hdd_images WHERE dir_id = ?1 AND name = ?2")?;
    let mut candidates: Vec<(String, i64)> = Vec::new();
    let mut keys: Vec<(i64, String)> = Vec::new();
    let now_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as i64;

    for root in roots {
        let mut stmt = conn.prepare_cached(&sql)?;
        let mut rows = stmt.query(params![root, now_ms])?;
        while let Some(row) = rows.next()? {
            if candidates.len() >= max_images {
                break;
            }
            let dir: String = row.get(0)?;
            let name: String = row.get(1)?;
            let dir_id: i64 = row.get(2)?;
            let mtime: i64 = row.get(3)?;
            let size: i64 = row.get(4)?;
            let path = if dir == "/" {
                format!("/{name}")
            } else {
                format!("{dir}/{name}")
            };
            if (size as u64) < MIN_OCR_IMAGE_BYTES
                || size as u64 > MAX_OCR_IMAGE_BYTES
                || !is_image_path(&path)
            {
                continue;
            }
            let already_done = seen
                .query_row(params![dir_id, name], |row| row.get::<_, i64>(0))
                .map(|stored| stored == mtime)
                .unwrap_or(false);
            if !already_done {
                candidates.push((path, mtime));
                keys.push((dir_id, name));
            }
        }
    }

    if candidates.is_empty() {
        return Ok(0);
    }

    // Tesseract costs ~150 ms and a few hundred MiB per process. The indexer
    // runs under a memory cap in its systemd unit, so OCR is limited to a
    // couple of workers instead of one per core.
    use rayon::prelude::*;
    let ocr_pool = rayon::ThreadPoolBuilder::new()
        .num_threads(2)
        .thread_name(|i| format!("es-ocr-{i}"))
        .build();
    let texts: Vec<Result<String, ()>> = match ocr_pool {
        Ok(pool) => pool.install(|| {
            candidates
                .par_iter()
                .map(|(path, _)| {
                    ocr_image_text_with(program, language, &crate::path_identity::decode_path(path))
                })
                .collect()
        }),
        Err(_) => candidates
            .iter()
            .map(|(path, _)| {
                ocr_image_text_with(program, language, &crate::path_identity::decode_path(path))
            })
            .collect(),
    };

    let transaction = conn.unchecked_transaction()?;
    let mut indexed = 0;
    {
        let mut insert = transaction.prepare(
            "INSERT OR REPLACE INTO hdd_images (dir_id, name, mtime, text)
             VALUES (?1, ?2, ?3, ?4)",
        )?;
        let mut record_failure = transaction.prepare(
            "INSERT INTO hdd_image_failures (dir_id, name, mtime, attempts, last_attempt_at)
             VALUES (?1, ?2, ?3, 1, ?4)
             ON CONFLICT(dir_id, name) DO UPDATE SET
                 mtime = excluded.mtime,
                 attempts = hdd_image_failures.attempts + 1,
                 last_attempt_at = excluded.last_attempt_at",
        )?;
        let mut clear_failure = transaction
            .prepare("DELETE FROM hdd_image_failures WHERE dir_id = ?1 AND name = ?2")?;
        for (((_, mtime), (dir_id, name)), text) in candidates.iter().zip(keys.iter()).zip(texts) {
            match text {
                Ok(text) => {
                    insert.execute(params![dir_id, name, mtime, text])?;
                    clear_failure.execute(params![dir_id, name])?;
                    indexed += 1;
                }
                Err(()) => {
                    record_failure.execute(params![dir_id, name, mtime, now_ms])?;
                }
            }
        }
    }
    transaction.commit()?;

    Ok(indexed)
}

struct PrecomputedHddRoot {
    root: String,
    slash: String,
    dev: Option<u64>,
}

/// `warm_index_roots()` expands globbed roots, which walks the filesystem.
/// Filtering runs on every keystroke, so the device snapshot is cached briefly.
type FilterRootSnapshot = (std::time::Instant, Arc<Vec<PrecomputedHddRoot>>);
static FILTER_ROOTS: Lazy<RwLock<Option<FilterRootSnapshot>>> = Lazy::new(|| RwLock::new(None));

pub struct HddResultFilter {
    excludes: CompiledExcludeHandle,
    roots: Arc<Vec<PrecomputedHddRoot>>,
}

impl HddResultFilter {
    pub fn allows(&self, row: &HddFileRow) -> bool {
        hdd_row_is_allowed(row, &self.excludes, &self.roots)
    }

    pub fn allows_path(&self, full_path: &str) -> bool {
        hdd_path_is_allowed(full_path, &self.excludes, &self.roots)
    }
}

/// Drops the cached root snapshot; called whenever the configuration changes.
pub fn invalidate_filter_roots() {
    *FILTER_ROOTS
        .write()
        .unwrap_or_else(|poisoned| poisoned.into_inner()) = None;
}

fn filter_roots() -> Arc<Vec<PrecomputedHddRoot>> {
    if let Some((checked_at, roots)) = FILTER_ROOTS
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .as_ref()
    {
        if checked_at.elapsed() < std::time::Duration::from_secs(5) {
            return Arc::clone(roots);
        }
    }

    let mut roots: Vec<PrecomputedHddRoot> = warm_index_roots()
        .into_iter()
        .map(|norm| {
            use std::os::unix::fs::MetadataExt;

            let dev = std::fs::metadata(crate::path_identity::decode_path(&norm))
                .ok()
                .map(|metadata| metadata.dev());
            // A root of "/" must keep a single separator: "//" is not a prefix
            // of any real absolute path.
            let slash = if norm == "/" {
                norm.clone()
            } else {
                format!("{}/", norm)
            };
            PrecomputedHddRoot {
                root: norm,
                slash,
                dev,
            }
        })
        .collect();
    roots.sort_by_key(|root| std::cmp::Reverse(root.root.len()));

    let roots = Arc::new(roots);
    *FILTER_ROOTS
        .write()
        .unwrap_or_else(|poisoned| poisoned.into_inner()) =
        Some((std::time::Instant::now(), Arc::clone(&roots)));
    roots
}

pub fn filter_hdd_results(rows: Vec<HddFileRow>) -> Vec<HddFileRow> {
    if rows.is_empty() {
        return rows;
    }
    let current_filter = current_hdd_result_filter();

    rows.into_iter()
        .filter(|row| current_filter.allows(row))
        .collect()
}

pub fn current_hdd_result_filter() -> HddResultFilter {
    HddResultFilter {
        excludes: CompiledExcludeHandle::from_config_cache(),
        roots: filter_roots(),
    }
}

fn hdd_path_is_allowed(
    full_path: &str,
    excludes: &CompiledExcludeHandle,
    configured_roots: &[PrecomputedHddRoot],
) -> bool {
    if excludes.is_excluded(full_path) {
        return false;
    }
    for root in configured_roots {
        if full_path == root.root || full_path.starts_with(&root.slash) {
            return root.dev.is_some();
        }
    }
    false
}

fn hdd_row_is_allowed(
    row: &HddFileRow,
    excludes: &CompiledExcludeHandle,
    configured_roots: &[PrecomputedHddRoot],
) -> bool {
    if excludes.is_excluded(&row.full_path) {
        return false;
    }
    for root in configured_roots {
        if row.full_path == root.root || row.full_path.starts_with(&root.slash) {
            // A root that is not mounted has no device: its indexed rows are
            // stale and must not be shown. Arena rows carry no device and are
            // trusted because the crawl only indexed live roots.
            return root.dev.is_some() && row.dev.is_none_or(|dev| Some(dev) == root.dev);
        }
    }
    false
}

/// Walks all searchable warm-index files, respecting current root and exclude
/// policy. The callback can stop early, keeping broad content queries bounded.
pub fn visit_in_memory_file_rows(mut visitor: impl FnMut(HddFileRow) -> bool) -> bool {
    let Some(active_db_path) = configured_db_path() else {
        return true;
    };
    let Some(index) = HDD_IN_MEM_INDEX
        .read()
        .unwrap_or_else(|p| p.into_inner())
        .as_ref()
        .filter(|loaded| loaded_matches_current_config(loaded, &active_db_path))
        .map(|loaded| Arc::clone(&loaded.index))
    else {
        return true;
    };
    let current_filter = current_hdd_result_filter();
    index.visit_file_rows(|row| current_filter.allows(&row) && visitor(row))
}

/// Reads file paths from the active saved index while the arena is cold. This
/// lets explicit content queries use rga on older indexed HDD files without a
/// directory walk. The visitor controls its working-set bound.
pub fn visit_saved_file_rows(mut visitor: impl FnMut(HddFileRow) -> bool) -> bool {
    let Some(path) = configured_db_path() else {
        return false;
    };
    let Some(conn) = open_db_readonly(&path) else {
        return false;
    };
    let current_filter = current_hdd_result_filter();
    let mut stmt = match conn.prepare(
        "SELECT d.path, f.name, f.size, f.mtime, f.sorttime,
                f.kind, f.symlink_target, f.dev, f.ino
           FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
          WHERE f.deleted = 0 AND f.kind IN (0, 2, 5)
          ORDER BY f.sorttime DESC",
    ) {
        Ok(stmt) => stmt,
        Err(error) => {
            warn!("Could not enumerate saved content candidates: {}", error);
            return false;
        }
    };
    let rows = match stmt.query_map([], |row| {
        let dir: String = row.get(0)?;
        let name: String = row.get(1)?;
        let full_path = if dir == "/" {
            format!("/{name}")
        } else {
            format!("{dir}/{name}")
        };
        Ok(HddFileRow {
            dir,
            name,
            full_path,
            size: row.get::<_, i64>(2)? as u64,
            mtime: row.get(3)?,
            sorttime: row.get(4)?,
            kind: FileKind::from_i32(row.get(5)?),
            symlink_target: row.get(6)?,
            dev: row.get::<_, Option<i64>>(7)?.map(|value| value as u64),
            ino: row.get::<_, Option<i64>>(8)?.map(|value| value as u64),
        })
    }) {
        Ok(rows) => rows,
        Err(error) => {
            warn!("Could not read saved content candidates: {}", error);
            return false;
        }
    };
    for row in rows {
        match row {
            Ok(row) if current_filter.allows(&row) => {
                if !visitor(row) {
                    return false;
                }
            }
            Ok(_) => {}
            Err(error) => {
                warn!("Could not read saved content candidate: {}", error);
                return false;
            }
        }
    }
    true
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

#[cfg(test)]
mod tests {
    use super::*;
    use crate::path_identity;
    use std::fs;
    use std::os::unix::fs::PermissionsExt;
    use std::sync::{Mutex, MutexGuard};
    use tempfile::tempdir;

    static TEST_CONFIG_LOCK: Mutex<()> = Mutex::new(());

    fn tempdir_under_tmp() -> tempfile::TempDir {
        // The release workflow sets TMPDIR to a bind-mounted artifact directory.
        // Keep mount-detection fixtures under /tmp so that mount is not mistaken
        // for a configured HDD root.
        tempfile::tempdir_in("/tmp").unwrap()
    }

    fn setup_test_db() -> (tempfile::TempDir, Connection) {
        let dir = tempdir().unwrap();
        let db_path = dir.path().join("test_hdd.db");
        let conn = open_db(&db_path).unwrap();
        (dir, conn)
    }

    #[test]
    fn schema_revision_change_rebuilds_the_index_from_scratch() {
        let dir = tempdir().unwrap();
        let db_path = dir.path().join("outdated_schema.db");
        {
            let conn = open_db(&db_path).unwrap();
            conn.execute(
                "INSERT INTO hdd_dirs (root, path) VALUES ('/tmp', '/tmp')",
                [],
            )
            .unwrap();
            let dir_id = conn.last_insert_rowid();
            conn.execute(
                "INSERT INTO hdd_files (dir_id, name, size, mtime, sorttime, kind, indexed_at)
                 VALUES (?1, 'old.txt', 3, 10, 10, 0, 1)",
                [dir_id],
            )
            .unwrap();
            conn.execute(
                "INSERT INTO hdd_images (dir_id, name, mtime, text)
                 VALUES (?1, 'old.png', 10, 'old text')",
                [dir_id],
            )
            .unwrap();
            conn.execute(
                "INSERT INTO index_runs (started_at, root) VALUES (1, '/tmp')",
                [],
            )
            .unwrap();
            conn.execute_batch(
                "CREATE TABLE hdd_files_old (full_path TEXT);
                 CREATE TABLE hdd_images_old (path TEXT);
                 CREATE TABLE dir_mtimes (path TEXT);
                 CREATE TABLE hdd_fts (path TEXT);",
            )
            .unwrap();
            conn.execute(
                "UPDATE settings SET value = ?1 WHERE key = 'schema_version'",
                params![(SCHEMA_VERSION - 1).to_string()],
            )
            .unwrap();
        }

        let conn = open_db(&db_path).unwrap();
        for table in [
            "hdd_dirs",
            "hdd_files",
            "hdd_images",
            "hdd_image_failures",
            "index_runs",
        ] {
            let count: i64 = conn
                .query_row(&format!("SELECT COUNT(*) FROM {table}"), [], |row| {
                    row.get(0)
                })
                .unwrap();
            assert_eq!(count, 0, "{table} should be rebuilt from disk");
        }
        let old_tables: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM sqlite_master
                 WHERE type = 'table' AND name IN
                    ('hdd_files_old', 'hdd_images_old', 'dir_mtimes', 'hdd_fts')",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(old_tables, 0, "old schema tables should be removed");

        let version: String = conn
            .query_row(
                "SELECT value FROM settings WHERE key = 'schema_version'",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(version, SCHEMA_VERSION.to_string());
    }

    #[test]
    fn partial_crawl_summary_distinguishes_healthy_and_incomplete_roots() {
        let complete = CrawlStats {
            dirs_visited: 3,
            files_indexed: 8,
            ..Default::default()
        };
        assert!(crawl_partial_summary(&[("/healthy".into(), complete.clone())]).is_none());

        let partial = CrawlStats {
            dirs_visited: 4,
            errors: 2,
            ..Default::default()
        };
        let unavailable = CrawlStats {
            errors: 1,
            ..Default::default()
        };
        let message = crawl_partial_summary(&[
            ("/healthy".into(), complete),
            ("/partial".into(), partial),
            ("/offline".into(), unavailable),
        ])
        .unwrap();
        assert!(message.starts_with("Partial crawl: 1/3 roots completed;"));
        assert!(message.contains("/partial (2 errors)"));
        assert!(message.contains("/offline (1 errors)"));
    }

    fn test_crawl(conn: &Connection, root: &str) -> Result<CrawlStats, String> {
        crawl_root_with_excludes(conn, root, &[], &[])
    }

    /// Points the warm-index roots at `root` for the duration of a refresh test.
    ///
    /// The refresh walks every configured root, so without this a test would
    /// also re-read the machine's real `/tmp` and `/dev/shm` (both are roots in
    /// this project's config) and its assertions would see their churn.
    struct IsolatedConfig {
        original: crate::search::Config,
        _guard: MutexGuard<'static, ()>,
    }

    impl IsolatedConfig {
        fn for_root(root: &str) -> Self {
            Self::for_root_with_excludes(root, &[])
        }

        fn for_root_with_excludes(root: &str, exclude_patterns: &[String]) -> Self {
            let guard = TEST_CONFIG_LOCK
                .lock()
                .unwrap_or_else(|poisoned| poisoned.into_inner());
            let original = get_config();
            let mut config = original.clone();
            config.extra_roots = vec![];
            config.follow_symlinks_roots = vec![];
            config.exclude_path_prefixes = vec![];
            config.exclude_patterns = exclude_patterns.to_vec();
            config.hdd_roots = vec![root.to_string()];
            crate::search::update_config(config);
            Self {
                original,
                _guard: guard,
            }
        }
    }

    impl Drop for IsolatedConfig {
        fn drop(&mut self) {
            crate::search::update_config(self.original.clone());
        }
    }

    #[test]
    fn startup_snapshot_serves_extra_roots_without_an_hdd_and_requires_usable_rows() {
        use crate::pipeline::recent_index_results;
        let tree = tempdir().unwrap();
        let root = tree.path().to_str().unwrap();
        let _restore = IsolatedConfig::for_root(root);
        let mut config = get_config();
        config.extra_roots = vec![root.to_owned()];
        config.hdd_roots.clear();
        crate::search::update_config(config);

        let db_dir = tempdir().unwrap();
        let db = db_dir.path().join("startup.db");
        assert!(recent_index_results(&db, 1).is_none());
        assert!(!db.exists());
        fs::write(&db, b"invalid database").unwrap();
        assert!(recent_index_results(&db, 1).is_none());
        fs::remove_file(&db).unwrap();
        let conn = open_db(&db).unwrap();
        assert!(recent_index_results(&db, 1).is_none());

        fs::write(tree.path().join("older"), "old").unwrap();
        fs::write(tree.path().join("newer"), "new").unwrap();
        test_crawl(&conn, root).unwrap();
        conn.execute("UPDATE hdd_files SET sorttime = 10 + (name = 'newer')", [])
            .unwrap();
        let (rows, total) = recent_index_results(&db, 1).unwrap();
        assert_eq!(rows.len(), 1);
        assert_eq!(total, 2);
        assert_eq!(rows[0].name, "newer");
        crate::search::record_paths_removed(&[rows[0].full_path.clone()]);
        let (remaining, remaining_total) = recent_index_results(&db, 20).unwrap();
        assert_eq!(remaining_total, 1);
        assert!(remaining.iter().any(|row| row.name == "older"));
        assert!(remaining.iter().all(|row| row.name != "newer"));
    }

    #[test]
    fn test_index_staleness_uses_last_successful_finish_time() {
        assert!(index_finished_is_stale(None, 10_000, 2_000));
        assert!(index_finished_is_stale(Some(7_999), 10_000, 2_000));
        assert!(!index_finished_is_stale(Some(8_000), 10_000, 2_000));
        assert!(!index_finished_is_stale(Some(11_000), 10_000, 2_000));
    }

    #[test]
    fn ordinary_directory_is_not_treated_as_mounted_root() {
        let directory = tempdir_under_tmp();
        fs::write(directory.path().join("existing-entry"), "content").unwrap();
        assert!(!is_mounted_root(directory.path()));
    }

    #[test]
    fn test_stale_hdd_roots_ignores_non_mount_directory() {
        let tree = tempdir_under_tmp();
        fs::write(tree.path().join("file.txt"), "hello").unwrap();
        let root_str = tree.path().to_str().unwrap().to_string();

        let orig = get_config();
        let mut cfg = orig.clone();
        cfg.hdd_roots = vec![root_str.clone()];
        crate::search::update_config(cfg);

        let stale = stale_hdd_roots(std::time::Duration::from_secs(2 * 60 * 60));
        assert!(
            stale.is_empty(),
            "An ordinary directory is not a mounted HDD root"
        );

        crate::search::update_config(orig);
    }

    #[test]
    fn test_stale_hdd_roots_ignores_unmounted_path() {
        let orig = get_config();
        let mut cfg = orig.clone();
        cfg.hdd_roots = vec!["/nonexistent_unmounted_drive_dir_9999".to_string()];
        crate::search::update_config(cfg);

        let stale = stale_hdd_roots(std::time::Duration::from_secs(2 * 60 * 60));
        assert!(
            stale.is_empty(),
            "Unmounted nonexistent drive path must not be reported as stale"
        );

        crate::search::update_config(orig);
    }

    #[test]
    fn test_configured_db_path_defaults_when_empty() {
        let orig = get_config();
        let mut cfg = orig.clone();
        cfg.hdd_index_path = None;
        crate::search::update_config(cfg);

        assert_eq!(configured_db_path(), Some(default_db_path()));

        let mut cfg2 = orig.clone();
        cfg2.hdd_index_path = Some("".to_string());
        crate::search::update_config(cfg2);

        assert_eq!(configured_db_path(), Some(default_db_path()));

        crate::search::update_config(orig);
    }

    #[test]
    fn config_database_switch_does_not_serve_the_previous_warm_arena() {
        let _guard = TEST_CONFIG_LOCK
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        let original = get_config();
        let db_dir_a = tempdir().unwrap();
        let db_dir_b = tempdir().unwrap();
        assert!(configured_db_path_changed(
            &db_dir_a.path().join("hdd_index.db"),
            &db_dir_b.path().join("hdd_index.db"),
        ));
        assert!(configured_db_path_changed(
            &db_dir_a.path().join("hdd_index.db"),
            &db_dir_b.path().join("hdd_index.db"),
        ));

        let mut config = original.clone();
        config.extra_roots = vec!["/tmp/covered-root".into()];
        config.exclude_patterns = vec!["private".into()];
        config.hdd_index_path = Some(db_dir_a.path().to_string_lossy().into_owned());
        crate::search::update_config(config.clone());

        let db_a = configured_db_path().unwrap();
        let previous = {
            let mut guard = HDD_IN_MEM_INDEX
                .write()
                .unwrap_or_else(|poisoned| poisoned.into_inner());
            guard.replace(LoadedInMemIndex {
                db_path: normalized_db_path(&db_a),
                index: Arc::new(InMemIndex::default()),
                coverage_signature: configured_coverage_signature(),
                coverage_complete: true,
            })
        };
        assert!(query_hdd_in_memory_ranked(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            None,
            |_| true,
            |_| (false, true),
        )
        .is_some());

        {
            let mut guard = HDD_IN_MEM_INDEX.write().unwrap_or_else(|p| p.into_inner());
            guard.as_mut().unwrap().coverage_complete = false;
        }
        assert!(!configured_index_coverage_ready());
        assert!(
            query_hdd_in_memory_ranked(
                &[],
                &[],
                &[],
                HddTypeFilter::All,
                false,
                false,
                10,
                None,
                |_| true,
                |_| (false, true),
            )
            .is_some(),
            "partial coverage must not disable the usable arena"
        );

        let mut switched_db = config.clone();
        switched_db.hdd_index_path = Some(db_dir_b.path().to_string_lossy().into_owned());
        crate::search::update_config(switched_db);
        assert!(!configured_index_coverage_ready());
        assert!(query_hdd_in_memory_ranked(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            None,
            |_| true,
            |_| (false, true),
        )
        .is_none());

        crate::search::update_config(config.clone());
        let mut added_root = config.clone();
        added_root.extra_roots.push("/tmp/new-root".into());
        crate::search::update_config(added_root);
        assert!(!configured_index_coverage_ready());
        assert!(query_hdd_in_memory_ranked(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            None,
            |_| true,
            |_| (false, true),
        )
        .is_some());

        let mut removed_exclusion = config.clone();
        removed_exclusion.exclude_patterns.clear();
        crate::search::update_config(removed_exclusion);
        assert!(!configured_index_coverage_ready());
        assert!(query_hdd_in_memory_ranked(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            None,
            |_| true,
            |_| (false, true),
        )
        .is_some());
        crate::search::update_config(original);
        let mut guard = HDD_IN_MEM_INDEX
            .write()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        *guard = previous;
    }

    #[test]
    fn persisted_coverage_signature_detects_root_addition_and_exclusion_removal() {
        let _guard = TEST_CONFIG_LOCK
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        let original = get_config();
        let mut config = original.clone();
        config.extra_roots = vec!["/tmp/covered-root".into()];
        config.exclude_patterns = vec!["private".into()];
        crate::search::update_config(config.clone());

        let db_dir = tempdir().unwrap();
        let conn = open_db(&db_dir.path().join("coverage.db")).unwrap();
        let saved_signature = configured_coverage_signature();
        store_coverage_signature(&conn, &saved_signature).unwrap();
        assert!(persisted_coverage_matches_config(&conn));

        let mut added_root = config.clone();
        added_root.extra_roots.push("/tmp/new-root".into());
        crate::search::update_config(added_root);
        assert!(!persisted_coverage_matches_config(&conn));

        let mut removed_exclusion = config.clone();
        removed_exclusion.exclude_patterns.clear();
        crate::search::update_config(removed_exclusion);
        assert!(!persisted_coverage_matches_config(&conn));
        crate::search::update_config(original);
    }

    #[test]
    fn full_crawl_plan_keeps_unavailable_configured_hdd_roots() {
        let _guard = TEST_CONFIG_LOCK
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        let original = get_config();
        let unavailable = "/tmp/everything-search-unavailable-root-regression";
        let mut config = original.clone();
        config.hdd_roots = vec![unavailable.into()];
        config.extra_roots.clear();
        config.follow_symlinks_roots.clear();
        config.exclude_path_prefixes.clear();
        crate::search::update_config(config);

        assert!(configured_crawl_roots()
            .iter()
            .any(|root| root == unavailable));
        assert!(!warm_index_roots().iter().any(|root| root == unavailable));
        crate::search::update_config(original);
    }

    #[test]
    fn missing_extra_roots_do_not_block_the_crawl_plan() {
        let _guard = TEST_CONFIG_LOCK.lock().unwrap_or_else(|p| p.into_inner());
        let original = get_config();
        let tree = tempdir().unwrap();
        let missing = tree.path().join("missing");
        let mut config = original.clone();
        config.extra_roots = vec![
            missing.to_string_lossy().into_owned(),
            tree.path().to_string_lossy().into_owned(),
        ];
        config.hdd_roots.clear();
        config.follow_symlinks_roots.clear();
        config.exclude_path_prefixes.clear();
        crate::search::update_config(config);
        let roots = configured_crawl_roots();
        assert!(!roots.contains(&missing.to_string_lossy().into_owned()));
        assert!(roots.contains(&tree.path().to_string_lossy().into_owned()));
        crate::search::update_config(original);
    }

    #[test]
    fn test_compute_sorttime_mtime_only() {
        assert_eq!(compute_sorttime(1000, None, None), 1000);
    }

    #[test]
    fn test_compute_sorttime_with_ctime() {
        assert_eq!(compute_sorttime(1000, Some(2000), None), 2000);
        assert_eq!(compute_sorttime(3000, Some(2000), None), 3000);
    }

    #[test]
    fn test_compute_sorttime_with_btime() {
        assert_eq!(compute_sorttime(1000, Some(2000), Some(3000)), 3000);
        assert_eq!(compute_sorttime(5000, Some(2000), Some(3000)), 5000);
    }

    #[test]
    fn test_crawl_tempdir() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("file1.txt"), "hello").unwrap();
        fs::write(tree.path().join("file2.rs"), "world").unwrap();
        fs::create_dir(tree.path().join("subdir")).unwrap();
        fs::write(tree.path().join("subdir/nested.md"), "nested").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        let stats = test_crawl(&conn, root_str).unwrap();

        assert!(stats.files_indexed >= 4);
        assert_eq!(stats.errors, 0);

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(results.len() >= 4);
    }

    #[test]
    fn crawler_preserves_non_utf8_and_boundary_sensitive_filenames() {
        use std::os::unix::ffi::{OsStrExt, OsStringExt};

        let tree = tempdir().unwrap();
        let names: [&[u8]; 6] = [
            b"same-\xff.txt",
            b"same-\xfe.txt",
            b"same-~xFF.txt",
            b"line\nbreak.txt",
            b"carriage\r.txt",
            b"trailing .txt",
        ];
        let expected_paths: Vec<_> = names
            .iter()
            .map(|name| {
                let path = tree
                    .path()
                    .join(std::ffi::OsString::from_vec(name.to_vec()));
                fs::write(&path, b"path identity").unwrap();
                (path_identity::encode_os_path(&path), path)
            })
            .collect();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();
        let rows = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        let stored: AHashSet<String> = rows.into_iter().map(|row| row.full_path).collect();

        for (encoded_path, native_path) in &expected_paths {
            assert!(stored.contains(encoded_path), "missing {encoded_path:?}");
            assert_eq!(
                path_identity::decode_path(encoded_path)
                    .as_os_str()
                    .as_bytes(),
                native_path.as_os_str().as_bytes()
            );
        }
        assert_ne!(expected_paths[0].0, expected_paths[1].0);
        assert_ne!(expected_paths[0].0, expected_paths[2].0);
    }

    #[test]
    fn crawler_preserves_trailing_space_in_root_paths() {
        let tree = tempdir().unwrap();
        let root = tree.path().join("root ");
        fs::create_dir(&root).unwrap();
        let file = root.join("kept.txt");
        fs::write(&file, b"root path with trailing space").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_text = root.to_string_lossy().into_owned();
        crawl_root_with_excludes(&conn, &root_text, &[], &[]).unwrap();

        let rows = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(rows
            .iter()
            .any(|row| { row.full_path == path_identity::encode_os_path(&file) }));
    }

    #[test]
    fn unchanged_crawl_keeps_directory_rows_and_avoids_rewriting_visit_stamps() {
        let tree = tempdir().unwrap();
        fs::create_dir(tree.path().join("nested")).unwrap();
        fs::write(tree.path().join("nested/keep.txt"), b"keep").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
        conn.execute("UPDATE hdd_dirs SET refreshed_at = 123", [])
            .unwrap();

        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();

        let (directory_count, preserved_stamps): (i64, i64) = conn
            .query_row(
                "SELECT COUNT(*), SUM(refreshed_at = 123) FROM hdd_dirs WHERE root = ?1",
                params![root],
                |row| Ok((row.get(0)?, row.get(1)?)),
            )
            .unwrap();
        assert_eq!(directory_count, 2);
        assert_eq!(preserved_stamps, directory_count);
        assert!(row_exists(
            &conn,
            &tree.path().join("nested/keep.txt").to_string_lossy()
        ));
    }

    #[test]
    fn test_query_by_name() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("important.txt"), "data").unwrap();
        fs::write(tree.path().join("other.txt"), "stuff").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["important".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(results.len(), 1);
        assert_eq!(results[0].name, "important.txt");
    }

    #[test]
    fn cold_ranked_query_filters_and_ranks_before_its_limit() {
        let tree = tempdir().unwrap();
        fs::create_dir_all(tree.path().join(".git")).unwrap();
        fs::create_dir_all(tree.path().join("a")).unwrap();
        fs::create_dir_all(tree.path().join("excluded")).unwrap();
        fs::write(tree.path().join(".git/rankneedle.txt"), "x").unwrap();
        fs::write(tree.path().join("a/rankneedle.txt"), "x").unwrap();
        fs::write(tree.path().join("excluded/rankneedle.txt"), "x").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_str().unwrap();
        test_crawl(&conn, root).unwrap();
        let (rows, total) = query_hdd_index_ranked(
            &conn,
            HddTypeFilter::File,
            1,
            |path| path.contains("rankneedle"),
            |row| !row.full_path.contains("/excluded/"),
            |row| {
                (
                    row.full_path.contains("/.git/"),
                    row.name.contains("rankneedle"),
                )
            },
        );

        assert_eq!(total, 2, "excluded rows do not inflate the total");
        assert_eq!(rows.len(), 1);
        assert!(rows[0].full_path.ends_with("/a/rankneedle.txt"));
    }

    /// Either spelling finds both files, warm index or not, including accents
    /// that live in a directory name.
    #[test]
    fn test_query_folds_diacritics() {
        let tree = tempdir().unwrap();
        fs::create_dir(tree.path().join("Niños")).unwrap();
        fs::write(tree.path().join("Niños/ñandú.txt"), "x").unwrap();
        fs::write(tree.path().join("Niños/plain.txt"), "x").unwrap();
        fs::write(tree.path().join("nandu.txt"), "x").unwrap();
        fs::write(tree.path().join("nando.txt"), "x").unwrap();

        let (_db_dir, conn) = setup_test_db();
        test_crawl(&conn, tree.path().to_str().unwrap()).unwrap();

        let cases: &[(&str, &[&str])] = &[
            ("nandu", &["Niños/ñandú.txt", "nandu.txt"]),
            ("ñandú", &["Niños/ñandú.txt", "nandu.txt"]),
            ("NANDÚ", &["Niños/ñandú.txt", "nandu.txt"]),
            ("ninos/plain", &["Niños/plain.txt"]),
        ];
        for &(token, found) in cases {
            let results = query_hdd_index(
                &conn,
                &HddQuery {
                    tokens: vec![token.to_string()],
                    type_filter: HddTypeFilter::All,
                    limit: 100,
                },
            );
            let paths: Vec<&str> = results.iter().map(|row| row.full_path.as_str()).collect();
            for name in found {
                assert!(
                    paths.iter().any(|path| path.ends_with(name)),
                    "token {token:?} did not match {name:?}: {paths:?}"
                );
            }
            assert!(
                !paths.iter().any(|path| path.ends_with("nando.txt")),
                "token {token:?} matched an unrelated name: {paths:?}"
            );
        }

        // Every token of a multi-token query folds, not just the first.
        let multi = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["ninos".to_string(), "plain".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(
            multi
                .iter()
                .any(|row| row.full_path.ends_with("Niños/plain.txt")),
            "{multi:?}"
        );
    }

    #[test]
    fn test_query_type_filter() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("file.txt"), "data").unwrap();
        fs::create_dir(tree.path().join("mydir")).unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let files = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::File,
                limit: 100,
            },
        );
        assert!(files.iter().all(|r| !r.kind.is_dir_like()));

        let dirs = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::Dir,
                limit: 100,
            },
        );
        assert!(dirs.iter().all(|r| r.kind.is_dir_like()));
    }

    #[test]
    fn sql_fallback_joins_files_under_the_root_without_a_double_slash() {
        let (_db_dir, conn) = setup_test_db();
        conn.execute(
            "INSERT INTO hdd_dirs (root, path, mtime, refreshed_at) VALUES ('/', '/', 0, 0)",
            [],
        )
        .unwrap();
        let dir_id = conn.last_insert_rowid();
        conn.execute(
            "INSERT INTO hdd_files
                (dir_id, name, size, mtime, sorttime, kind, symlink_target, indexed_at)
             VALUES (?1, 'root-entry.txt', 1, 0, 0, 0, '', 0)",
            params![dir_id],
        )
        .unwrap();

        let rows = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["root-entry".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(rows.len(), 1, "{rows:?}");
        assert_eq!(rows[0].full_path, "/root-entry.txt");
    }

    #[test]
    fn test_mark_and_sweep_deletes_removed_files() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("keep.txt"), "keep").unwrap();
        fs::write(tree.path().join("remove.txt"), "remove").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let all = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(all.iter().any(|r| r.name == "remove.txt"));

        fs::remove_file(tree.path().join("remove.txt")).unwrap();
        std::thread::sleep(std::time::Duration::from_millis(2));
        test_crawl(&conn, root_str).unwrap();

        let after = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(!after.iter().any(|r| r.name == "remove.txt"));
        assert!(after.iter().any(|r| r.name == "keep.txt"));
    }

    #[test]
    fn prefix_below_a_root_sweeps_its_rows() {
        let tree = tempdir().unwrap();
        let kept = tree.path().join("keep.txt");
        let skipped_dir = tree.path().join("skip");
        fs::create_dir(&skipped_dir).unwrap();
        let skipped = skipped_dir.join("drop.bin");
        fs::write(&kept, "keep").unwrap();
        fs::write(&skipped, "drop").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_str().unwrap().to_string();
        let _config = IsolatedConfig::for_root(&root);
        test_crawl(&conn, &root).unwrap();
        assert!(row_exists(&conn, &skipped.to_string_lossy()));

        // The sweep compares run timestamps, so the second crawl needs its own.
        std::thread::sleep(std::time::Duration::from_millis(2));

        // The prefix sits *below* the root: it has to win over the root.
        test_crawl_with_prefixes(&conn, &root, &[skipped_dir.to_string_lossy().to_string()])
            .unwrap();

        assert!(!row_exists(&conn, &skipped.to_string_lossy()));
        assert!(row_exists(&conn, &kept.to_string_lossy()));
    }

    #[test]
    fn unreadable_directory_keeps_its_rows_while_the_sweep_runs() {
        let tree = tempdir().unwrap();
        let locked = tree.path().join("locked");
        fs::create_dir(&locked).unwrap();
        let inside = locked.join("old.txt");
        let gone = tree.path().join("gone.txt");
        fs::write(&inside, "old").unwrap();
        fs::write(&gone, "gone").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_str().unwrap().to_string();
        let _config = IsolatedConfig::for_root(&root);
        test_crawl(&conn, &root).unwrap();

        // Reading the directory fails, so the crawler cannot tell whether its
        // contents were deleted; the sweep must not treat them as gone.
        let mut perms = fs::metadata(&locked).unwrap().permissions();
        perms.set_mode(0o000);
        fs::set_permissions(&locked, perms).unwrap();
        if fs::read_dir(&locked).is_ok() {
            let mut perms = fs::metadata(&locked).unwrap().permissions();
            perms.set_mode(0o755);
            fs::set_permissions(&locked, perms).unwrap();
            return; // running as root: the permission error cannot happen
        }

        fs::remove_file(&gone).unwrap();
        std::thread::sleep(std::time::Duration::from_millis(2));
        let stats = test_crawl(&conn, &root).unwrap();

        let mut perms = fs::metadata(&locked).unwrap().permissions();
        perms.set_mode(0o755);
        fs::set_permissions(&locked, perms).unwrap();

        assert_eq!(
            stats.unreadable_dirs,
            vec![locked.to_string_lossy().to_string()]
        );
        assert!(
            row_exists(&conn, &inside.to_string_lossy()),
            "rows under an unreadable directory must survive the sweep"
        );
        assert!(
            !row_exists(&conn, &gone.to_string_lossy()),
            "the sweep still has to drop rows it can prove are gone"
        );
    }

    /// Does the index hold this path? Paths are `dir` + `name` again, so the
    /// lookup joins the directory row, exactly like the refresh does.
    fn row_exists(conn: &Connection, path: &str) -> bool {
        conn.query_row(
            "SELECT COUNT(*) FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
              WHERE (d.path || '/' || f.name) = ?1 AND f.deleted = 0",
            params![path],
            |row| row.get::<_, i64>(0),
        )
        .unwrap_or(0)
            > 0
    }

    /// Extracted text (image OCR, PDF text layer) indexed for `path`, if any.
    fn image_text_for(conn: &Connection, path: &str) -> Option<String> {
        conn.query_row(
            "SELECT i.text FROM hdd_images i JOIN hdd_dirs d ON d.id = i.dir_id
              WHERE (d.path || '/' || i.name) = ?1",
            params![path],
            |row| row.get(0),
        )
        .ok()
    }

    fn test_crawl_with_prefixes(
        conn: &Connection,
        root: &str,
        prefixes: &[String],
    ) -> Result<CrawlStats, String> {
        crawl_root_with_excludes(conn, root, &[], prefixes)
    }

    #[test]
    fn test_sorttime_ranking() {
        let tree = tempdir().unwrap();
        let old_file = tree.path().join("old.txt");
        let new_file = tree.path().join("new.txt");
        fs::write(&old_file, "old").unwrap();
        fs::write(&new_file, "new").unwrap();

        let old_time = filetime::FileTime::from_unix_time(1_000_000, 0);
        filetime::set_file_mtime(&old_file, old_time).unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::File,
                limit: 100,
            },
        );
        assert!(results.len() >= 2);
        assert!(results[0].sorttime >= results[1].sorttime);
    }

    #[test]
    fn test_symlink_target_stored_at_crawl_time() {
        let tree = tempdir().unwrap();
        let target = tree.path().join("target.txt");
        fs::write(&target, "data").unwrap();
        let link = tree.path().join("link.txt");
        std::os::unix::fs::symlink(&target, &link).unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["link".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(results.len(), 1);
        assert!(!results[0].symlink_target.is_empty());
        assert!(results[0].symlink_target.contains("target.txt"));
    }

    #[test]
    fn test_no_filesystem_access_during_query() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("phantom.txt"), "ghost").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap().to_string();
        test_crawl(&conn, &root_str).unwrap();

        drop(tree);

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["phantom".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(results.len(), 1);
        assert_eq!(results[0].name, "phantom.txt");
    }

    #[test]
    fn test_multi_token_and_query() {
        let tree = tempdir().unwrap();
        fs::create_dir_all(tree.path().join("project/src")).unwrap();
        fs::write(tree.path().join("project/src/main.rs"), "fn main(){}").unwrap();
        fs::write(tree.path().join("project/readme.md"), "readme").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["src".to_string(), "main".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(results.len(), 1);
        assert!(results[0].full_path.contains("main.rs"));
    }

    #[test]
    fn test_concurrent_read_during_write() {
        let dir = tempdir().unwrap();
        let db_path = dir.path().join("concurrent.db");
        let conn_write = open_db(&db_path).unwrap();

        let tree = tempdir().unwrap();
        fs::write(tree.path().join("test.txt"), "data").unwrap();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn_write, root_str).unwrap();

        let conn_read = open_db_readonly(&db_path).unwrap();
        let results = query_hdd_index(
            &conn_read,
            &HddQuery {
                tokens: vec!["test".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(results.len(), 1);
    }

    #[test]
    fn test_exclusion_during_crawl() {
        let tree = tempdir().unwrap();
        fs::create_dir_all(tree.path().join(".cache")).unwrap();
        fs::write(tree.path().join(".cache/junk.txt"), "junk").unwrap();
        fs::write(tree.path().join("good.txt"), "good").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        crawl_root_with_excludes(&conn, root_str, &[".cache".to_string()], &[]).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(!results.iter().any(|r| r.full_path.contains(".cache")));
        assert!(results.iter().any(|r| r.name == "good.txt"));
    }

    #[test]
    fn wine_temp_glob_excludes_subtree_during_crawl() {
        let tree = tempdir().unwrap();
        let local = tree
            .path()
            .join("prefix/drive_c/users/player/AppData/Local");
        fs::create_dir_all(local.join("Temp/cache")).unwrap();
        fs::write(local.join("Temp/cache/setup.tmp"), "temporary").unwrap();
        fs::write(local.join("settings.dat"), "keep").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        crawl_root_with_excludes(
            &conn,
            root_str,
            &["**/drive_c/users/*/AppData/Local/Temp".to_string()],
            &[],
        )
        .unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(!results.iter().any(|result| result.name == "setup.tmp"));
        assert!(results.iter().any(|result| result.name == "settings.dat"));
    }

    #[test]
    fn test_modified_file_metadata_detected_on_recrawl() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("data.txt"), "short").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let before = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["data.txt".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 10,
            },
        );
        assert_eq!(before.len(), 1);
        let old_size = before[0].size;

        std::thread::sleep(std::time::Duration::from_millis(10));
        fs::write(tree.path().join("data.txt"), "much longer content here").unwrap();
        test_crawl(&conn, root_str).unwrap();

        let after = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["data.txt".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 10,
            },
        );
        assert_eq!(after.len(), 1);
        assert_ne!(
            after[0].size, old_size,
            "File size must be updated after content modification"
        );
        assert!(
            after[0].size > old_size,
            "New content is larger: {} > {}",
            after[0].size,
            old_size
        );
    }

    #[test]
    fn test_modified_file_mtime_detected_on_recrawl() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("ts.txt"), "v1").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let before = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["ts.txt".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 10,
            },
        );
        assert_eq!(before.len(), 1);
        let old_mtime = before[0].mtime;

        let future = filetime::FileTime::from_unix_time(old_mtime + 86400, 0);
        filetime::set_file_mtime(tree.path().join("ts.txt"), future).unwrap();
        test_crawl(&conn, root_str).unwrap();

        let after = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["ts.txt".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 10,
            },
        );
        assert_eq!(after.len(), 1);
        assert_eq!(
            after[0].mtime,
            old_mtime + 86400,
            "File mtime must be updated after modification"
        );
    }

    #[test]
    fn test_recrawl_detects_new_file() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("original.txt"), "data").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        fs::write(tree.path().join("newfile.txt"), "new").unwrap();
        test_crawl(&conn, root_str).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["newfile".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(results.len(), 1);
    }

    #[test]
    fn test_hdd_indexing_glob_exclude_incremental() {
        let tree = tempdir().unwrap();
        let keep_file = tree.path().join("keep.txt");
        let ignore_file = tree.path().join("ignore.log");
        fs::write(&keep_file, "keep").unwrap();
        fs::write(&ignore_file, "ignore").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();

        crawl_root_with_excludes(&conn, root_str, &[], &[]).unwrap();

        let results_all = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(results_all.iter().any(|r| r.name == "keep.txt"));
        assert!(results_all.iter().any(|r| r.name == "ignore.log"));

        std::thread::sleep(std::time::Duration::from_millis(5));
        crawl_root_with_excludes(&conn, root_str, &["*.log".to_string()], &[]).unwrap();

        let results_after = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(results_after.iter().any(|r| r.name == "keep.txt"));
        assert!(
            !results_after.iter().any(|r| r.name == "ignore.log"),
            "ignore.log should have been removed from the HDD index because of glob exclusion"
        );
    }

    #[test]
    fn test_query_returns_correct_results() {
        let tree = tempdir().unwrap();
        fs::create_dir_all(tree.path().join("alpha/beta")).unwrap();
        fs::write(tree.path().join("alpha/beta/uniquetoken.txt"), "data").unwrap();
        fs::write(tree.path().join("alpha/other.txt"), "other").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["uniquetoken".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(
            results.len(),
            1,
            "FTS rowid join must return exactly one match"
        );
        assert!(
            results[0].full_path.contains("uniquetoken.txt"),
            "Matched path must contain the searched token"
        );
    }

    #[test]
    fn test_multi_token_and_semantics() {
        let tree = tempdir().unwrap();
        fs::create_dir_all(tree.path().join("proj/src")).unwrap();
        fs::write(tree.path().join("proj/src/widget.rs"), "src").unwrap();
        fs::write(tree.path().join("proj/README.md"), "docs").unwrap();
        fs::write(tree.path().join("widget_only.txt"), "only widget").unwrap();

        let (_db_dir, conn) = setup_test_db();
        test_crawl(&conn, tree.path().to_str().unwrap()).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["widget".to_string(), "src".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(results.len(), 1);
        assert!(results[0].full_path.contains("widget.rs"));
    }

    #[test]
    fn test_deleted_files_are_not_returned() {
        let tree = tempdir().unwrap();
        fs::write(tree.path().join("permanent.txt"), "stays").unwrap();
        fs::write(tree.path().join("ephemeral.txt"), "goes").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root_str = tree.path().to_str().unwrap();
        test_crawl(&conn, root_str).unwrap();

        fs::remove_file(tree.path().join("ephemeral.txt")).unwrap();
        std::thread::sleep(std::time::Duration::from_millis(2));
        test_crawl(&conn, root_str).unwrap();

        let results = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["ephemeral".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert!(
            results.is_empty(),
            "FTS rebuild must not contain deleted file paths"
        );

        let remaining = query_hdd_index(
            &conn,
            &HddQuery {
                tokens: vec!["permanent".to_string()],
                type_filter: HddTypeFilter::All,
                limit: 100,
            },
        );
        assert_eq!(remaining.len(), 1);
    }

    #[test]
    fn test_filter_hdd_results_excludes_unmounted_prefix() {
        let orig_config = get_config();
        let mut test_config = orig_config.clone();
        test_config.hdd_roots = vec!["/mnt/nonexistent_drive_9999".to_string()];
        crate::search::update_config(test_config);

        let row = HddFileRow {
            dir: "/mnt/nonexistent_drive_9999/folder".to_string(),
            name: "file.txt".to_string(),
            full_path: "/mnt/nonexistent_drive_9999/folder/file.txt".to_string(),
            size: 100,
            mtime: 1000,
            sorttime: 1000,
            kind: FileKind::File,
            symlink_target: String::new(),
            dev: Some(1),
            ino: Some(1),
        };

        let filtered = filter_hdd_results(vec![row]);
        crate::search::update_config(orig_config);

        assert!(
            filtered.is_empty(),
            "Rows whose prefix/mount does not exist must be excluded from results"
        );
    }

    #[test]
    fn test_filter_hdd_results_keeps_mounted_prefix() {
        use std::os::unix::fs::MetadataExt;

        let tree = tempdir().unwrap();
        let file_path = tree.path().join("real_file.txt");
        fs::write(&file_path, "data").unwrap();
        let root_dev = fs::metadata(tree.path()).unwrap().dev();

        let orig_config = get_config();
        let mut test_config = orig_config.clone();
        test_config.hdd_roots = vec![tree.path().to_string_lossy().to_string()];
        crate::search::update_config(test_config);

        let row = HddFileRow {
            dir: tree.path().to_string_lossy().to_string(),
            name: "real_file.txt".to_string(),
            full_path: file_path.to_string_lossy().to_string(),
            size: 4,
            mtime: 1000,
            sorttime: 1000,
            kind: FileKind::File,
            symlink_target: String::new(),
            dev: Some(root_dev),
            ino: Some(1),
        };

        let filtered = filter_hdd_results(vec![row]);
        crate::search::update_config(orig_config);

        assert_eq!(
            filtered.len(),
            1,
            "Rows whose prefix/mount exists must be kept in results"
        );
        assert_eq!(
            filtered[0].full_path,
            file_path.to_string_lossy().to_string()
        );
    }

    #[test]
    fn test_filter_hdd_results_rejects_replacement_device() {
        use std::os::unix::fs::MetadataExt;

        let tree = tempdir().unwrap();
        let file_path = tree.path().join("old-drive-file.txt");
        let current_dev = fs::metadata(tree.path()).unwrap().dev();

        let orig_config = get_config();
        let mut test_config = orig_config.clone();
        test_config.hdd_roots = vec![tree.path().to_string_lossy().to_string()];
        crate::search::update_config(test_config);

        let row = HddFileRow {
            dir: tree.path().to_string_lossy().to_string(),
            name: "old-drive-file.txt".to_string(),
            full_path: file_path.to_string_lossy().to_string(),
            size: 4,
            mtime: 1000,
            sorttime: 1000,
            kind: FileKind::File,
            symlink_target: String::new(),
            dev: Some(current_dev.wrapping_add(1)),
            ino: Some(1),
        };

        let filtered = filter_hdd_results(vec![row]);
        crate::search::update_config(orig_config);

        assert!(filtered.is_empty());
    }

    #[test]
    fn test_filter_hdd_results_configured_hdd_roots_unmounted() {
        let orig_config = get_config();
        let mut test_config = orig_config.clone();
        test_config.hdd_roots = vec!["/mnt/unmounted_test_root_123".to_string()];
        crate::search::update_config(test_config);

        let row = HddFileRow {
            dir: "/mnt/unmounted_test_root_123/sub".to_string(),
            name: "data.bin".to_string(),
            full_path: "/mnt/unmounted_test_root_123/sub/data.bin".to_string(),
            size: 50,
            mtime: 1000,
            sorttime: 1000,
            kind: FileKind::File,
            symlink_target: String::new(),
            dev: Some(1),
            ino: Some(1),
        };

        let filtered = filter_hdd_results(vec![row]);
        crate::search::update_config(orig_config);

        assert!(
            filtered.is_empty(),
            "Rows matching an unmounted configured hdd_root must be excluded"
        );
    }

    /// The warm index covers the home tree too, so a row from it must survive
    /// filtering even when no HDD root is configured.
    #[test]
    fn test_filter_hdd_results_keeps_warm_home_root() {
        use std::os::unix::fs::MetadataExt;

        let Some(home) = dirs::home_dir() else {
            return;
        };
        let home = normalize_path(&home.to_string_lossy());
        let root_dev = fs::metadata(&home).unwrap().dev();

        let orig_config = get_config();
        let mut test_config = orig_config.clone();
        test_config.hdd_roots = vec![];
        test_config.exclude_path_prefixes = vec![];
        crate::search::update_config(test_config);

        let full_path = format!("{home}/warm-index-row.txt");
        let row = HddFileRow {
            dir: home,
            name: "warm-index-row.txt".to_string(),
            full_path,
            size: 4,
            mtime: 1000,
            sorttime: 1000,
            kind: FileKind::File,
            symlink_target: String::new(),
            dev: Some(root_dev),
            ino: Some(1),
        };

        let filtered = filter_hdd_results(vec![row]);
        crate::search::update_config(orig_config);

        assert_eq!(filtered.len(), 1, "home rows belong to the warm index");
    }

    #[test]
    fn test_warm_index_roots_folds_nested_roots() {
        let tree = tempdir().unwrap();
        let outer = tree.path().join("outer");
        let inner = outer.join("inner");
        fs::create_dir_all(&inner).unwrap();

        let orig_config = get_config();
        let mut test_config = orig_config.clone();
        test_config.exclude_path_prefixes = vec![];
        test_config.hdd_roots = vec![inner.to_string_lossy().to_string()];
        test_config.extra_roots = vec![outer.to_string_lossy().to_string()];
        test_config.follow_symlinks_roots = vec![];
        crate::search::update_config(test_config);

        let roots = warm_index_roots();
        crate::search::update_config(orig_config);

        let outer = normalize_path(&outer.to_string_lossy());
        assert!(
            roots.contains(&outer),
            "outer root must be indexed: {roots:?}"
        );
        assert!(
            !roots
                .iter()
                .any(|root| root == &normalize_path(&inner.to_string_lossy())),
            "a root nested in another crawled root must be folded: {roots:?}"
        );
    }

    #[test]
    fn explicit_follow_roots_keep_lexical_aliases_and_refresh_after_retarget() {
        use std::os::unix::fs::symlink;

        let tree = tempdir().unwrap();
        let outer = tree.path().join("outer");
        let target_one = tree.path().join("target-one");
        let target_two = tree.path().join("target-two");
        fs::create_dir_all(target_one.join("old/sub")).unwrap();
        fs::create_dir_all(target_two.join("new/sub")).unwrap();
        fs::write(target_one.join("old/sub/old.png"), b"old").unwrap();
        fs::write(target_two.join("new/sub/new.txt"), b"new").unwrap();
        symlink(&target_one, target_one.join("cycle")).unwrap();
        fs::create_dir_all(&outer).unwrap();
        let first_alias = outer.join("first");
        let second_alias = outer.join("second");
        symlink(&target_one, &first_alias).unwrap();
        symlink(&target_one, &second_alias).unwrap();
        let same_time = filetime::FileTime::from_unix_time(1_600_000_000, 900);
        filetime::set_file_mtime(&target_one, same_time).unwrap();
        filetime::set_file_mtime(&target_two, same_time).unwrap();

        let original = get_config();
        let mut config = original.clone();
        config.extra_roots = vec![outer.to_string_lossy().into_owned()];
        config.follow_symlinks_roots = vec![
            first_alias.to_string_lossy().into_owned(),
            second_alias.to_string_lossy().into_owned(),
        ];
        config.hdd_roots.clear();
        config.exclude_patterns.clear();
        config.exclude_path_prefixes.clear();
        crate::search::update_config(config);

        let roots = warm_index_roots();
        assert!(roots.contains(&normalize_path(&first_alias.to_string_lossy())));
        assert!(roots.contains(&normalize_path(&second_alias.to_string_lossy())));

        let (_db_dir, conn) = setup_test_db();
        let alias_a = normalize_path(&first_alias.to_string_lossy());
        let alias_b = normalize_path(&second_alias.to_string_lossy());
        test_crawl(&conn, &alias_a).unwrap();
        test_crawl(&conn, &alias_b).unwrap();
        assert!(row_exists(
            &conn,
            &first_alias.join("old/sub/old.png").to_string_lossy()
        ));
        assert!(row_exists(
            &conn,
            &second_alias.join("old/sub/old.png").to_string_lossy()
        ));

        fs::remove_file(&first_alias).unwrap();
        symlink(&target_two, &first_alias).unwrap();
        refresh_changed_directories(&conn).unwrap();

        assert!(!row_exists(
            &conn,
            &first_alias.join("old/sub/old.png").to_string_lossy()
        ));
        assert!(row_exists(
            &conn,
            &first_alias.join("new/sub/new.txt").to_string_lossy()
        ));
        assert!(row_exists(
            &conn,
            &second_alias.join("old/sub/old.png").to_string_lossy()
        ));

        crate::search::update_config(original);
    }

    /// A root the user configured explicitly wins over a matching exclude
    /// prefix: `/run/media/...` must stay indexed although `/run` is excluded.
    #[test]
    fn test_warm_index_roots_keeps_explicit_root_under_excluded_prefix() {
        let tree = tempdir().unwrap();
        let root = tree.path().join("explicit");
        fs::create_dir_all(&root).unwrap();
        let root = normalize_path(&root.to_string_lossy());

        let orig_config = get_config();
        let mut test_config = orig_config.clone();
        test_config.extra_roots = vec![root.clone()];
        test_config.follow_symlinks_roots = vec![];
        test_config.hdd_roots = vec![];
        test_config.exclude_path_prefixes = vec![root.clone()];
        crate::search::update_config(test_config);

        let roots = warm_index_roots();
        crate::search::update_config(orig_config);

        assert!(
            roots.contains(&root),
            "an explicit root is protected from the prefix exclusion: {roots:?}"
        );
    }

    #[test]
    fn test_incremental_refresh_indexes_new_files_and_directories() {
        let tree = tempdir().unwrap();
        let screens = tree.path().join("screens");
        fs::create_dir(&screens).unwrap();
        fs::write(screens.join("old.png"), b"x").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();

        // A new subdirectory with files: only `screens` changes its mtime, so
        // the refresh has to walk the new subtree to see `new.png`.
        fs::create_dir_all(screens.join("2026-11")).unwrap();
        fs::write(screens.join("2026-11/new.png"), b"x").unwrap();
        fs::write(screens.join("direct.txt"), b"x").unwrap();

        let report = refresh_changed_directories(&conn).unwrap();
        assert!(
            report
                .added
                .iter()
                .any(|path| path.ends_with("/2026-11/new.png")),
            "nested new file missing from {:?}",
            report.added
        );
        assert!(
            report
                .added
                .iter()
                .any(|path| path.ends_with("/direct.txt")),
            "new sibling file missing from {:?}",
            report.added
        );

        let stored: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM hdd_files WHERE name = 'new.png' AND deleted = 0",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(stored, 1, "the refresh must also write the row");

        // The refreshed folders are stamped with their new mtime, so an
        // immediate re-run finds nothing left to do.
        let again = refresh_changed_directories(&conn).unwrap();
        assert!(again.added.is_empty(), "{:?}", again.added);
    }

    #[test]
    fn test_incremental_refresh_detects_changes_in_the_root_itself() {
        let tree = tempdir().unwrap();
        // The root needs indexed content of its own, otherwise it is not a root
        // this database covers (a crawl would have to add it).
        fs::write(tree.path().join("seed.txt"), b"x").unwrap();
        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();

        // The crawled root has no row of its own; its mtime is still the
        // signal that something was created directly inside it.
        fs::write(tree.path().join("home-level.txt"), b"x").unwrap();

        let report = refresh_changed_directories(&conn).unwrap();

        assert!(
            report
                .added
                .iter()
                .any(|path| path.ends_with("home-level.txt")),
            "root-level file missing from {:?}",
            report.added
        );
    }

    /// The rebuild decision is what keeps a quiet session from re-reading (and
    /// transiently doubling) a multi-million-entry arena every five minutes:
    /// another connection's commit or a batch of sweep changes rebuilds it,
    /// nothing else does.
    #[test]
    fn arena_reload_follows_commits_and_sweep_backlog() {
        // A quiet session with a known version keeps its arena.
        assert!(!arena_needs_reload(Some(7), Some(7), 0));
        assert!(!arena_needs_reload(
            Some(7),
            Some(7),
            SWEEP_CHANGES_BEFORE_ARENA_RELOAD - 1
        ));

        // Another connection committed: those rows are only in SQLite.
        assert!(arena_needs_reload(Some(7), Some(8), 0));

        // The sweep's own commits are invisible to `data_version`, so the
        // backlog has to trigger the rebuild before the overlay evicts.
        assert!(arena_needs_reload(
            Some(7),
            Some(7),
            SWEEP_CHANGES_BEFORE_ARENA_RELOAD
        ));

        // No previous version (first check after a connect) and an unreadable
        // pragma both rebuild rather than risk a stale arena.
        assert!(arena_needs_reload(None, Some(7), 0));
        assert!(arena_needs_reload(Some(7), None, 0));
    }

    /// Re-reading a directory that did not change must not report its entries
    /// as new: reporting them floods the live overlay (a busy `/tmp` churns
    /// thousands of them per tick) and pushes real new files out of it before
    /// any query can see them.
    #[test]
    fn test_incremental_refresh_reports_only_new_paths() {
        let tree = tempdir().unwrap();
        let watched = tree.path().join("watched");
        fs::create_dir(&watched).unwrap();
        for i in 0..50 {
            fs::write(watched.join(format!("old-{i}.txt")), b"x").unwrap();
        }

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();

        // Rewriting an indexed file updates the directory mtime, so the folder
        // is re-read without anything having been created.
        fs::write(watched.join("old-0.txt"), b"changed").unwrap();
        let report = refresh_changed_directories(&conn).unwrap();
        let reported: Vec<&String> = report
            .added
            .iter()
            .filter(|path| path.starts_with(&root))
            .collect();
        assert!(
            reported.is_empty(),
            "unchanged entries reported as new: {:?}",
            reported
        );

        // The rewritten file itself is still refreshed in the index.
        let mtime: i64 = conn
            .query_row(
                "SELECT mtime FROM hdd_files WHERE name = 'old-0.txt' AND deleted = 0",
                [],
                |row| row.get(0),
            )
            .unwrap();
        let on_disk = fs::metadata(watched.join("old-0.txt"))
            .unwrap()
            .modified()
            .unwrap()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_secs() as i64;
        assert_eq!(mtime, on_disk);
    }

    /// Replacing a file with equal-length content while preserving its mtime
    /// must still refresh metadata used by recent-file ordering. Comparing
    /// only mtime/size/kind at second precision left the old sort key in place
    /// and could keep stale OCR text attached to the replaced image.
    #[test]
    fn crawl_detects_same_size_rewrite_with_preserved_mtime() {
        let tree = tempdir().unwrap();
        let path = tree.path().join("same-size.png");
        fs::write(&path, b"old").unwrap();
        let original_mtime = fs::metadata(&path).unwrap().modified().unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
        let old_ctime_ns: i64 = conn
            .query_row(
                "SELECT ctime_ns FROM hdd_files WHERE name = 'same-size.png' AND deleted = 0",
                [],
                |row| row.get(0),
            )
            .unwrap();
        let dir_id: i64 = conn
            .query_row(
                "SELECT dir_id FROM hdd_files WHERE name = 'same-size.png' AND deleted = 0",
                [],
                |row| row.get(0),
            )
            .unwrap();
        conn.execute(
            "INSERT INTO hdd_images (dir_id, name, mtime, text) VALUES (?1, 'same-size.png', ?2, 'old OCR')",
            params![dir_id, original_mtime
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_secs() as i64],
        )
        .unwrap();

        fs::write(&path, b"new").unwrap();
        filetime::set_file_mtime(&path, filetime::FileTime::from_system_time(original_mtime))
            .unwrap();
        let disk = fs::metadata(&path).unwrap();
        let expected_ctime_ns = {
            use std::os::unix::fs::MetadataExt;
            disk.ctime() * 1_000_000_000 + disk.ctime_nsec()
        };
        assert_ne!(old_ctime_ns, expected_ctime_ns);

        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
        let indexed_ctime_ns: i64 = conn
            .query_row(
                "SELECT ctime_ns FROM hdd_files WHERE name = 'same-size.png' AND deleted = 0",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(indexed_ctime_ns, expected_ctime_ns);
        let stale_ocr_rows: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM hdd_images WHERE dir_id = ?1 AND name = 'same-size.png'",
                params![dir_id],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(stale_ocr_rows, 0, "changed image OCR must be discarded");
    }

    #[test]
    fn incremental_refresh_updates_same_size_rewrite_when_directory_changes() {
        let tree = tempdir().unwrap();
        let watched = tree.path().join("watched");
        fs::create_dir(&watched).unwrap();
        let rewritten = watched.join("same-size.txt");
        fs::write(&rewritten, b"old").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
        let old_ctime_ns: i64 = conn
            .query_row(
                "SELECT ctime_ns FROM hdd_files WHERE name = 'same-size.txt' AND deleted = 0",
                [],
                |row| row.get(0),
            )
            .unwrap();

        fs::write(&rewritten, b"new").unwrap();
        let expected_ctime_ns = {
            use std::os::unix::fs::MetadataExt;
            let metadata = fs::metadata(&rewritten).unwrap();
            metadata.ctime() * 1_000_000_000 + metadata.ctime_nsec()
        };
        // The refresh uses directory mtimes to find folders to revisit.
        fs::write(watched.join("directory-changed.txt"), b"x").unwrap();
        let report = refresh_changed_directories(&conn).unwrap();
        assert!(report
            .added
            .iter()
            .any(|path| path.ends_with("directory-changed.txt")));
        assert!(!report
            .added
            .iter()
            .any(|path| path.ends_with("same-size.txt")));
        assert_ne!(old_ctime_ns, expected_ctime_ns);

        let indexed_ctime_ns: i64 = conn
            .query_row(
                "SELECT ctime_ns FROM hdd_files WHERE name = 'same-size.txt' AND deleted = 0",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(indexed_ctime_ns, expected_ctime_ns);
    }

    /// A path deleted between crawls must stop being offered by the arena.
    #[test]
    fn test_incremental_refresh_reports_removed_entries() {
        let tree = tempdir().unwrap();
        let watched = tree.path().join("watched");
        fs::create_dir(&watched).unwrap();
        fs::write(watched.join("keep.txt"), b"x").unwrap();
        fs::write(watched.join("gone.txt"), b"x").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();

        fs::remove_file(watched.join("gone.txt")).unwrap();
        let report = refresh_changed_directories(&conn).unwrap();

        let reported: Vec<&String> = report
            .added
            .iter()
            .filter(|path| path.starts_with(&root))
            .collect();
        assert!(reported.is_empty(), "nothing was created: {:?}", reported);
        assert!(
            report.removed.iter().any(|path| path.ends_with("gone.txt")),
            "deleted file missing from {:?}",
            report.removed
        );
        let live: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM hdd_files WHERE name IN ('keep.txt', 'gone.txt') AND deleted = 0",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(live, 1, "only the remaining file should stay indexed");
        let tombstones: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM hdd_files WHERE deleted = 1",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(
            tombstones, 0,
            "deletions must not leave tombstone rows behind"
        );
    }

    /// Deleting a folder must not leave its children behind in `hdd_files` or
    /// `hdd_dirs`; the arena would reload them as ghost results.
    #[test]
    fn test_incremental_refresh_removes_children_of_deleted_directory() {
        let tree = tempdir().unwrap();
        let watched = tree.path().join("watched");
        let doomed = watched.join("doomed");
        fs::create_dir_all(doomed.join("nested")).unwrap();
        fs::write(doomed.join("child.txt"), b"x").unwrap();
        fs::write(doomed.join("nested/deep.txt"), b"x").unwrap();
        fs::write(watched.join("kept.txt"), b"x").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
        assert!(row_exists(
            &conn,
            &doomed.join("nested/deep.txt").to_string_lossy()
        ));

        fs::remove_dir_all(&doomed).unwrap();
        let report = refresh_changed_directories(&conn).unwrap();

        assert!(
            report.removed.iter().any(|path| path.ends_with("/doomed")),
            "deleted directory missing from {:?}",
            report.removed
        );
        assert!(!row_exists(
            &conn,
            &doomed.join("child.txt").to_string_lossy()
        ));
        assert!(!row_exists(
            &conn,
            &doomed.join("nested/deep.txt").to_string_lossy()
        ));
        let orphan_dirs: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM hdd_dirs WHERE path LIKE ?1",
                params![format!("{}/%", doomed.to_string_lossy())],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(orphan_dirs, 0, "descendant dir rows must be deleted");
        assert!(row_exists(
            &conn,
            &watched.join("kept.txt").to_string_lossy()
        ));
    }

    #[test]
    fn incremental_delete_uses_literal_case_sensitive_path_boundaries() {
        let tree = tempdir().unwrap();
        let pairs = [
            ("a_b", "axb"),
            ("a%", "axxb"),
            ("Foo", "foo"),
            ("pre", "prefix"),
        ];
        for (removed, survivor) in pairs {
            fs::create_dir_all(tree.path().join(removed).join("sub")).unwrap();
            fs::write(tree.path().join(removed).join("sub/gone.txt"), b"gone").unwrap();
            fs::create_dir_all(tree.path().join(survivor).join("sub")).unwrap();
            fs::write(tree.path().join(survivor).join("sub/keep.png"), b"keep").unwrap();
        }

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        test_crawl(&conn, &root).unwrap();

        for (_, survivor) in pairs {
            let (dir_id, name, mtime): (i64, String, i64) = conn
                .query_row(
                    "SELECT f.dir_id, f.name, f.mtime FROM hdd_files f
                     JOIN hdd_dirs d ON d.id = f.dir_id
                     WHERE d.path = ?1 AND f.name = 'keep.png'",
                    [tree
                        .path()
                        .join(survivor)
                        .join("sub")
                        .to_string_lossy()
                        .as_ref()],
                    |row| Ok((row.get(0)?, row.get(1)?, row.get(2)?)),
                )
                .unwrap();
            conn.execute(
                "INSERT INTO hdd_images (dir_id, name, mtime, text)
                 VALUES (?1, ?2, ?3, 'survivor OCR')",
                params![dir_id, name, mtime],
            )
            .unwrap();
        }

        for (removed, _) in pairs {
            fs::remove_dir_all(tree.path().join(removed)).unwrap();
        }
        refresh_changed_directories(&conn).unwrap();

        for (_, survivor) in pairs {
            let keep_path = tree.path().join(survivor).join("sub/keep.png");
            assert!(row_exists(&conn, &keep_path.to_string_lossy()));
            let text: String = conn
                .query_row(
                    "SELECT i.text FROM hdd_images i JOIN hdd_dirs d ON d.id = i.dir_id
                     WHERE d.path = ?1 AND i.name = 'keep.png'",
                    [tree
                        .path()
                        .join(survivor)
                        .join("sub")
                        .to_string_lossy()
                        .as_ref()],
                    |row| row.get(0),
                )
                .unwrap();
            assert_eq!(text, "survivor OCR");

            let next = tree.path().join(survivor).join("sub/after_tick.txt");
            fs::write(&next, b"new").unwrap();
        }
        let next_report = refresh_changed_directories(&conn).unwrap();
        for (_, survivor) in pairs {
            let expected = tree
                .path()
                .join(survivor)
                .join("sub/after_tick.txt")
                .to_string_lossy()
                .to_string();
            assert!(next_report.added.contains(&expected), "{expected}");
        }

        let arena = InMemIndex::load_from_db(&conn).unwrap();
        let paths: Vec<String> = arena
            .query_index(
                &["keep".to_string()],
                &[],
                &[],
                HddTypeFilter::File,
                false,
                false,
                100,
                None,
            )
            .into_iter()
            .map(|row| row.full_path)
            .collect();
        for (_, survivor) in pairs {
            assert!(paths.iter().any(|path| {
                path == &tree
                    .path()
                    .join(survivor)
                    .join("sub/keep.png")
                    .to_string_lossy()
            }));
        }
    }

    #[test]
    fn partial_directory_reads_preserve_unresolved_rows_and_recover() {
        let tree = tempdir().unwrap();
        let locked = tree.path().join("locked");
        fs::create_dir_all(locked.join("sub")).unwrap();
        fs::write(locked.join("plainlocked"), b"one").unwrap();
        fs::write(locked.join("sub/lockedchild"), b"two").unwrap();
        fs::create_dir(tree.path().join("other")).unwrap();
        fs::write(tree.path().join("other/stale"), b"stale").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        test_crawl(&conn, &root).unwrap();
        fs::remove_file(tree.path().join("other/stale")).unwrap();
        fs::set_permissions(&locked, fs::Permissions::from_mode(0o444)).unwrap();

        // A mode-bit failure should exercise the stat-failed entry path even
        // when the test runner has elevated privileges.
        if fs::symlink_metadata(locked.join("plainlocked")).is_ok() {
            fs::set_permissions(&locked, fs::Permissions::from_mode(0o755)).unwrap();
            return;
        }

        let report = refresh_changed_directories(&conn).unwrap();
        assert!(report.removed.iter().any(|path| path.ends_with("stale")));
        assert!(row_exists(
            &conn,
            &locked.join("plainlocked").to_string_lossy()
        ));
        assert!(row_exists(
            &conn,
            &locked.join("sub/lockedchild").to_string_lossy()
        ));

        let stats = test_crawl(&conn, &root).unwrap();
        assert!(stats.errors > 0, "the incomplete walk must be reported");
        assert!(row_exists(
            &conn,
            &locked.join("plainlocked").to_string_lossy()
        ));
        assert!(row_exists(
            &conn,
            &locked.join("sub/lockedchild").to_string_lossy()
        ));
        assert!(!row_exists(
            &conn,
            &tree.path().join("other/stale").to_string_lossy()
        ));

        fs::set_permissions(&locked, fs::Permissions::from_mode(0o755)).unwrap();
        test_crawl(&conn, &root).unwrap();
        assert!(row_exists(
            &conn,
            &locked.join("plainlocked").to_string_lossy()
        ));
        assert!(row_exists(
            &conn,
            &locked.join("sub/lockedchild").to_string_lossy()
        ));
    }

    #[test]
    fn sweep_drops_ocr_text_for_deleted_images() {
        let tree = tempdir().unwrap();
        let image = tree.path().join("receipt.png");
        fs::write(&image, b"x").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);
        test_crawl(&conn, &root).unwrap();

        let (dir_id, name, mtime): (i64, String, i64) = conn
            .query_row(
                "SELECT dir_id, name, mtime FROM hdd_files WHERE name = 'receipt.png'",
                [],
                |row| Ok((row.get(0)?, row.get(1)?, row.get(2)?)),
            )
            .unwrap();
        conn.execute(
            "INSERT INTO hdd_images (dir_id, name, mtime, text) VALUES (?1, ?2, ?3, ?4)",
            params![dir_id, name, mtime, "invoice acme"],
        )
        .unwrap();

        fs::remove_file(&image).unwrap();
        std::thread::sleep(std::time::Duration::from_millis(2));
        test_crawl(&conn, &root).unwrap();

        let images: i64 = conn
            .query_row("SELECT COUNT(*) FROM hdd_images", [], |row| row.get(0))
            .unwrap();
        assert_eq!(images, 0, "OCR text outlived its deleted image row");
    }

    /// More directories can change in one second than a tick may process. The
    /// scan has to continue past the first batch instead of selecting it again
    /// on every tick, which would leave the rest of the tree stale forever.
    #[test]
    fn test_incremental_refresh_sweeps_every_directory_across_ticks() {
        let tree = tempdir().unwrap();
        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let _config = IsolatedConfig::for_root(&root);

        let dirs = 40;
        for i in 0..dirs {
            let dir = tree.path().join(format!("d{i:04}"));
            fs::create_dir(&dir).unwrap();
            fs::write(dir.join("before.txt"), b"x").unwrap();
        }
        crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();

        for i in 0..dirs {
            fs::write(tree.path().join(format!("d{i:04}")).join("after.txt"), b"x").unwrap();
        }

        // The sweep only looks at a slice of the directories per tick; it has to
        // continue from where it stopped instead of re-checking the same slice.
        // 41 directory rows (the root is one too) at 8 per tick need 6 ticks.
        let mut added: Vec<String> = Vec::new();
        for _ in 0..8 {
            let report = refresh_changed_directories_with_batch(&conn, 8).unwrap();
            added.extend(report.added);
            if added.iter().filter(|p| p.ends_with("after.txt")).count() == dirs {
                break;
            }
        }

        let found = added
            .iter()
            .filter(|path| path.ends_with("after.txt"))
            .count();
        assert_eq!(found, dirs, "only {found} of {dirs} new files were reached");
    }

    #[test]
    fn test_incremental_refresh_respects_excludes() {
        let tree = tempdir().unwrap();
        let watched = tree.path().join("project");
        fs::create_dir(&watched).unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        let exclude_patterns = vec!["node_modules".to_string()];
        let _config = IsolatedConfig::for_root_with_excludes(&root, &exclude_patterns);
        crawl_root_with_excludes(&conn, &root, &exclude_patterns, &[]).unwrap();

        // `project` is a crawled directory, so its mtime is a refresh signal.
        // A new excluded folder below it must be skipped while its sibling is
        // indexed.
        fs::create_dir(watched.join("node_modules")).unwrap();
        fs::write(watched.join("node_modules/new.js"), b"x").unwrap();
        fs::write(watched.join("kept.txt"), b"x").unwrap();

        let report = refresh_changed_directories(&conn).unwrap();
        assert!(
            report.added.iter().any(|path| path.ends_with("kept.txt")),
            "{:?}",
            report.added
        );
        assert!(
            !report
                .added
                .iter()
                .any(|path| path.contains("node_modules")),
            "excluded folder leaked into {:?}",
            report.added
        );
    }

    /// Image text is read from the home tree only: the other roots are churn
    /// (`/tmp`, `/dev/shm`) or media mounts, not something worth OCR'ing.
    #[test]
    fn test_ocr_roots_cover_home_only() {
        let roots = ocr_roots();
        let Some(home) = dirs::home_dir() else {
            assert!(roots.is_empty());
            return;
        };
        assert_eq!(roots, vec![normalize_path(&home.to_string_lossy())]);
    }

    /// The pass only reports images whose `root` column matches one of the
    /// roots it was given, which is what keeps `ocr_roots()` authoritative.
    #[test]
    fn test_image_pass_ignores_roots_it_was_not_given() {
        let tree = tempdir().unwrap();
        let image = tree.path().join("shot.png");
        fs::write(&image, b"not-a-real-png").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();

        let indexed = index_image_text_with(
            &conn,
            &["/home/nobody".to_string()],
            100,
            Path::new("true"),
            "eng",
        )
        .unwrap();
        assert_eq!(indexed, 0, "only the requested roots may be read");
    }

    /// The crawl and the running app must not run the same OCR pass at once.
    #[test]
    fn test_index_lock_is_exclusive_and_released_on_drop() {
        let db_dir = tempdir().unwrap();
        let db_path = db_dir.path().join("hdd_index.db");

        let first = try_lock_index(&db_path);
        assert!(first.is_some(), "the first job gets the lock");
        assert!(
            try_lock_index(&db_path).is_none(),
            "a second job must not get it while the first holds it"
        );

        drop(first);
        assert!(
            try_lock_index(&db_path).is_some(),
            "dropping the lock frees it"
        );
    }

    /// Directories live in their own table now; a crawl has to create one row
    /// per folder and point every entry at it.
    #[test]
    fn crawl_stores_one_dir_row_per_directory() {
        let tree = tempdir().unwrap();
        fs::create_dir_all(tree.path().join("alpha/beta")).unwrap();
        fs::write(tree.path().join("alpha/beta/deep.txt"), "x").unwrap();
        fs::write(tree.path().join("alpha/top.txt"), "x").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_str().unwrap();
        test_crawl(&conn, root).unwrap();

        let dirs: i64 = conn
            .query_row("SELECT COUNT(*) FROM hdd_dirs", [], |row| row.get(0))
            .unwrap();
        assert_eq!(dirs, 3, "the root itself, alpha and beta");

        // Every file row resolves to its own directory through dir_id.
        let deep_dir: String = conn
            .query_row(
                "SELECT d.path FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
                  WHERE f.name = 'deep.txt'",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert!(deep_dir.ends_with("/alpha/beta"), "{deep_dir}");

        // No row duplicates the parent path as text.
        let wide_rows: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM hdd_files WHERE name LIKE '%/%'",
                [],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(wide_rows, 0, "names must not carry their directory");
    }

    #[test]
    fn test_image_ocr_text_is_stored_and_skipped_when_unchanged() {
        use std::io::Write;
        use std::os::unix::fs::PermissionsExt;

        let tree = tempdir().unwrap();
        let image = tree.path().join("receipt.png");
        // Above the icon size floor, so the pass picks it up.
        fs::write(&image, vec![b'x'; 4096]).unwrap();
        fs::write(tree.path().join("notes.txt"), b"plain text").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();

        // Stand-in for tesseract: OCR output is not something a unit test can
        // depend on, but the extraction contract is.
        let fake = tree.path().join("fake-tesseract");
        let mut script = fs::File::create(&fake).unwrap();
        script
            .write_all(b"#!/bin/sh\nprintf 'Invoice ACME 42\\n'\n")
            .unwrap();
        drop(script);
        fs::set_permissions(&fake, fs::Permissions::from_mode(0o755)).unwrap();

        let indexed =
            index_image_text_with(&conn, std::slice::from_ref(&root), 100, &fake, "eng").unwrap();
        assert_eq!(indexed, 1, "only the image file is OCR'd");

        let text = image_text_for(&conn, &image.to_string_lossy()).expect("indexed OCR text");
        assert_eq!(text, "Invoice ACME 42");

        let second =
            index_image_text_with(&conn, std::slice::from_ref(&root), 100, &fake, "eng").unwrap();
        assert_eq!(second, 0, "unchanged images must not be OCR'd twice");
    }

    #[test]
    fn failed_ocr_is_retryable_without_touching_the_image_and_preserves_unicode_case() {
        use std::io::Write;
        use std::os::unix::fs::PermissionsExt;

        let tree = tempdir().unwrap();
        let image = tree.path().join("retry.png");
        fs::write(&image, vec![b'x'; 4096]).unwrap();
        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();

        let fake = tree.path().join("fake-tesseract");
        let mut script = fs::File::create(&fake).unwrap();
        script.write_all(b"#!/bin/sh\nexit 7\n").unwrap();
        drop(script);
        fs::set_permissions(&fake, fs::Permissions::from_mode(0o755)).unwrap();

        assert_eq!(
            index_image_text_with(&conn, std::slice::from_ref(&root), 100, &fake, "eng").unwrap(),
            0
        );
        assert!(image_text_for(&conn, &image.to_string_lossy()).is_none());
        let failures: i64 = conn
            .query_row("SELECT COUNT(*) FROM hdd_image_failures", [], |row| {
                row.get(0)
            })
            .unwrap();
        assert_eq!(failures, 1, "failed OCR must remain retryable");

        fs::write(&fake, "#!/bin/sh\nprintf 'ÉCOLE newword\\n'\n").unwrap();
        fs::set_permissions(&fake, fs::Permissions::from_mode(0o755)).unwrap();
        conn.execute("UPDATE hdd_image_failures SET last_attempt_at = 0", [])
            .unwrap();

        assert_eq!(
            index_image_text_with(&conn, std::slice::from_ref(&root), 100, &fake, "eng").unwrap(),
            1
        );
        assert_eq!(
            image_text_for(&conn, &image.to_string_lossy()).as_deref(),
            Some("ÉCOLE newword")
        );
        let failures: i64 = conn
            .query_row("SELECT COUNT(*) FROM hdd_image_failures", [], |row| {
                row.get(0)
            })
            .unwrap();
        assert_eq!(failures, 0, "successful retry clears its failure record");
    }

    #[test]
    fn successful_blank_ocr_is_cached_as_a_success() {
        use std::io::Write;
        use std::os::unix::fs::PermissionsExt;

        let tree = tempdir().unwrap();
        let image = tree.path().join("blank.png");
        fs::write(&image, vec![b'x'; 4096]).unwrap();
        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();

        let fake = tree.path().join("fake-tesseract");
        let mut script = fs::File::create(&fake).unwrap();
        script.write_all(b"#!/bin/sh\nexit 0\n").unwrap();
        drop(script);
        fs::set_permissions(&fake, fs::Permissions::from_mode(0o755)).unwrap();

        assert_eq!(
            index_image_text_with(&conn, std::slice::from_ref(&root), 100, &fake, "eng").unwrap(),
            1
        );
        assert_eq!(
            image_text_for(&conn, &image.to_string_lossy()).as_deref(),
            Some("")
        );
        assert_eq!(
            index_image_text_with(&conn, std::slice::from_ref(&root), 100, &fake, "eng").unwrap(),
            0,
            "a successful blank extraction is not retried"
        );
    }

    /// Icons and sprites are skipped: they OCR to nothing and would fill the
    /// per-run cap ahead of real screenshots.
    #[test]
    fn test_image_pass_skips_icon_sized_images() {
        let tree = tempdir().unwrap();
        let icon = tree.path().join("icon.png");
        fs::write(&icon, vec![b'x'; (MIN_OCR_IMAGE_BYTES - 1) as usize]).unwrap();
        let shot = tree.path().join("shot.png");
        fs::write(&shot, vec![b'x'; 4096]).unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();

        let indexed = index_image_text_with(&conn, &[root], 100, Path::new("true"), "eng").unwrap();
        assert_eq!(indexed, 1, "only the screenshot-sized image is read");
        assert!(image_text_for(&conn, &icon.to_string_lossy()).is_none());
    }

    /// Stand-in for `pdftotext`: extraction is the contract under test, and a
    /// real PDF's text layer is not something a unit test needs.
    fn fake_pdftotext(dir: &Path, body: &str) -> PathBuf {
        use std::io::Write;

        let program = dir.join("fake-pdftotext");
        let mut script = fs::File::create(&program).unwrap();
        script
            .write_all(format!("#!/bin/sh\n{body}\n").as_bytes())
            .unwrap();
        drop(script);
        fs::set_permissions(&program, fs::Permissions::from_mode(0o755)).unwrap();
        program
    }

    /// Only the configured directories are read: a PDF elsewhere in the tree
    /// is never handed to the extractor.
    #[test]
    fn pdf_text_is_read_only_under_selected_roots() {
        let tree = tempdir().unwrap();
        let books = tree.path().join("books");
        let other = tree.path().join("other");
        fs::create_dir_all(&books).unwrap();
        fs::create_dir_all(&other).unwrap();
        let book = books.join("manual.pdf");
        let outside = other.join("outside.pdf");
        fs::write(&book, b"%PDF-1.4 manual").unwrap();
        fs::write(&outside, b"%PDF-1.4 outside").unwrap();
        fs::write(books.join("notes.txt"), b"not a pdf").unwrap();

        let (_db_dir, conn) = setup_test_db();
        test_crawl(&conn, tree.path().to_string_lossy().as_ref()).unwrap();
        let program = fake_pdftotext(tree.path(), "printf 'Bicycle\\nmaintenance guide'");

        let selected = normalize_path(&crate::path_identity::encode_os_path(&books));
        let read =
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&selected), 100, &program)
                .unwrap();

        assert_eq!(read, 1, "only the PDF under the selected root is read");
        assert_eq!(
            image_text_for(&conn, &book.to_string_lossy()).as_deref(),
            Some("Bicycle maintenance guide")
        );
        assert!(image_text_for(&conn, &outside.to_string_lossy()).is_none());
    }

    /// A scan that was never OCR'd has no text layer: it is cached as empty
    /// and skipped instead of being retried on every pass.
    #[test]
    fn pdfs_without_a_text_layer_are_skipped_and_not_reread() {
        let tree = tempdir().unwrap();
        let scan = tree.path().join("scan.pdf");
        fs::write(&scan, b"%PDF-1.4 scan").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();
        let program = fake_pdftotext(tree.path(), "exit 0");

        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&root), 100, &program)
                .unwrap(),
            1,
            "the PDF is read, it just has nothing to match"
        );
        assert_eq!(
            image_text_for(&conn, &scan.to_string_lossy()).as_deref(),
            Some("")
        );
        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&root), 100, &program)
                .unwrap(),
            0,
            "a PDF without a text layer must not be read again"
        );

        let index = InMemIndex::load_from_db(&conn).unwrap();
        let hits = index.query_index(
            &[],
            &[],
            &[],
            HddTypeFilter::All,
            false,
            false,
            10,
            Some("scan"),
        );
        assert!(
            hits.is_empty(),
            "a PDF with no text layer must not match a content query"
        );
    }

    /// Text follows the selection: switching roots or clearing the list drops
    /// the text of the PDFs that are no longer selected.
    #[test]
    fn pdf_text_follows_the_selected_roots() {
        let tree = tempdir().unwrap();
        let books = tree.path().join("books");
        let papers = tree.path().join("papers");
        fs::create_dir_all(&books).unwrap();
        fs::create_dir_all(&papers).unwrap();
        let book = books.join("manual.pdf");
        let paper = papers.join("paper.pdf");
        fs::write(&book, b"%PDF-1.4 manual").unwrap();
        fs::write(&paper, b"%PDF-1.4 paper").unwrap();

        let (_db_dir, conn) = setup_test_db();
        test_crawl(&conn, tree.path().to_string_lossy().as_ref()).unwrap();
        let program = fake_pdftotext(tree.path(), "printf 'engine text'");
        let books_root = normalize_path(&crate::path_identity::encode_os_path(&books));
        let papers_root = normalize_path(&crate::path_identity::encode_os_path(&papers));

        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&books_root), 100, &program)
                .unwrap(),
            1
        );
        assert_eq!(
            image_text_for(&conn, &book.to_string_lossy()).as_deref(),
            Some("engine text")
        );

        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&papers_root), 100, &program)
                .unwrap(),
            1
        );
        assert!(
            image_text_for(&conn, &book.to_string_lossy()).is_none(),
            "deselecting a directory must drop its text"
        );
        assert_eq!(
            image_text_for(&conn, &paper.to_string_lossy()).as_deref(),
            Some("engine text")
        );

        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, &[], 100, &program).unwrap(),
            0
        );
        assert!(
            image_text_for(&conn, &paper.to_string_lossy()).is_none(),
            "clearing the list turns the feature off"
        );
    }

    /// A rewritten PDF is read again: stored text is only trusted while the
    /// file mtime matches the one it was read from.
    #[test]
    fn rewritten_pdfs_are_read_again() {
        let tree = tempdir().unwrap();
        let book = tree.path().join("manual.pdf");
        fs::write(&book, b"%PDF-1.4 manual").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();
        let first = fake_pdftotext(tree.path(), "printf 'first edition'");
        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&root), 100, &first).unwrap(),
            1
        );

        fs::write(&book, b"%PDF-1.4 manual, second edition, longer").unwrap();
        let older = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_secs() as i64
            - 60;
        filetime::set_file_mtime(&book, filetime::FileTime::from_unix_time(older, 0)).unwrap();
        test_crawl(&conn, &root).unwrap();

        let second = fake_pdftotext(tree.path(), "printf 'second edition'");
        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&root), 100, &second)
                .unwrap(),
            1,
            "a changed PDF is read again"
        );
        assert_eq!(
            image_text_for(&conn, &book.to_string_lossy()).as_deref(),
            Some("second edition")
        );
    }

    /// A read that failed (unreadable helper, timeout) stays retryable, unlike
    /// the cached "no text layer" answer.
    #[test]
    fn failed_pdf_reads_are_retried() {
        let tree = tempdir().unwrap();
        let book = tree.path().join("manual.pdf");
        fs::write(&book, b"%PDF-1.4 manual").unwrap();

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();

        let missing = tree.path().join("missing-pdftotext");
        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&root), 100, &missing)
                .unwrap(),
            0
        );
        assert!(image_text_for(&conn, &book.to_string_lossy()).is_none());
        let failures: i64 = conn
            .query_row("SELECT COUNT(*) FROM hdd_image_failures", [], |row| {
                row.get(0)
            })
            .unwrap();
        assert_eq!(failures, 1, "a failed read must stay retryable");

        let working = fake_pdftotext(tree.path(), "printf 'recovered'");
        conn.execute("UPDATE hdd_image_failures SET last_attempt_at = 0", [])
            .unwrap();
        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, std::slice::from_ref(&root), 100, &working)
                .unwrap(),
            1
        );
        assert_eq!(
            image_text_for(&conn, &book.to_string_lossy()).as_deref(),
            Some("recovered")
        );
        let failures: i64 = conn
            .query_row("SELECT COUNT(*) FROM hdd_image_failures", [], |row| {
                row.get(0)
            })
            .unwrap();
        assert_eq!(failures, 0, "a successful retry clears its failure record");
    }

    #[test]
    fn oversized_pdfs_are_not_read() {
        let tree = tempdir().unwrap();
        let huge = tree.path().join("huge.pdf");
        let file = fs::File::create(&huge).unwrap();
        file.set_len(pdf_text::MAX_PDF_BYTES + 1).unwrap();
        drop(file);

        let (_db_dir, conn) = setup_test_db();
        let root = tree.path().to_string_lossy().to_string();
        test_crawl(&conn, &root).unwrap();

        assert_eq!(
            pdf_text::index_pdf_text_with(&conn, &[root], 100, Path::new("true")).unwrap(),
            0
        );
        assert!(image_text_for(&conn, &huge.to_string_lossy()).is_none());
    }

    /// The configured list is the whole selection: trailing slashes normalize
    /// and paths that do not exist are dropped instead of being read.
    #[test]
    fn pdf_text_roots_come_from_the_config_and_must_exist() {
        let tree = tempdir().unwrap();
        let books = tree.path().join("books");
        fs::create_dir_all(&books).unwrap();

        let _guard = TEST_CONFIG_LOCK
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        let original = get_config();
        let mut config = original.clone();
        config.pdf_text_roots = vec![
            format!("{}/", books.to_string_lossy()),
            tree.path().join("missing").to_string_lossy().to_string(),
        ];
        crate::search::update_config(config);

        let expected = normalize_path(&crate::path_identity::encode_os_path(&books));
        assert_eq!(pdf_text::pdf_text_roots(), vec![expected]);

        crate::search::update_config(original);
    }
}
