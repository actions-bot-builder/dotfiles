use crate::matching::{self, TypeFilter};
use ahash::AHashSet;
use once_cell::sync::Lazy;
use serde::{Deserialize, Serialize};
use smallvec::SmallVec;
use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, RwLock};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};
use tokio::io::{AsyncBufReadExt, BufReader};
use tokio::process::Command;
use tracing::{debug, warn};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Backend {
    /// Answer from the warm in-RAM index when it is loaded; otherwise fall
    /// back to a normal live `fd` scan (honouring the configured exclusions).
    Indexed,
    /// Deliberately bypass every index and exclusion rule and scan the whole
    /// filesystem with `fd`. Slow and used only to find something the index
    /// cannot know about.
    LiveAll,
}

fn default_exclude_path_prefixes() -> Vec<String> {
    [
        "/proc",
        "/sys",
        "/dev",
        "/run",
        "/tmp",
        "/var/tmp",
        "/var/cache",
        "/var/log",
    ]
    .iter()
    .map(|s| s.to_string())
    .collect()
}

fn default_excluded_editor_extensions() -> Vec<String> {
    vec!["pdf".to_string()]
}

fn default_deprioritized_folder_names() -> Vec<String> {
    [
        ".git",
        ".hg",
        ".svn",
        ".venv",
        "venv",
        "env",
        "node_modules",
        "__pycache__",
        ".mypy_cache",
        ".pytest_cache",
        ".ruff_cache",
        ".tox",
        ".nox",
        "target",
        "build",
        "dist",
        ".next",
        ".nuxt",
        ".turbo",
    ]
    .iter()
    .map(|name| name.to_string())
    .collect()
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Config {
    pub extra_roots: Vec<String>,
    pub exclude_patterns: Vec<String>,
    #[serde(
        default = "default_excluded_editor_extensions",
        alias = "editor_extensions"
    )]
    pub excluded_editor_extensions: Vec<String>,
    #[serde(default = "default_exclude_path_prefixes")]
    pub exclude_path_prefixes: Vec<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub fd_changed_within: Option<String>,
    #[serde(default)]
    pub hdd_roots: Vec<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub hdd_index_path: Option<String>,
    #[serde(default)]
    pub follow_symlinks_roots: Vec<String>,
    #[serde(default)]
    pub query_history: Vec<String>,
    #[serde(default = "default_deprioritized_folder_names")]
    pub deprioritized_folder_names: Vec<String>,
    /// Directories whose PDFs have their text layer indexed. Empty disables
    /// PDF text indexing; nothing outside these roots is ever read.
    #[serde(default)]
    pub pdf_text_roots: Vec<String>,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            // leave extra roots empty and add HDD manually on mount points so they are indexed properly
            extra_roots: vec![],
            exclude_patterns: vec![
                ".cache".to_string(),
                "Cache".to_string(),
                "build".to_string(),
                "target".to_string(),
                "**/drive_c/windows".to_string(),
                "**/dosdevices".to_string(),
            ],
            excluded_editor_extensions: default_excluded_editor_extensions(),
            exclude_path_prefixes: default_exclude_path_prefixes(),
            fd_changed_within: None,
            hdd_roots: Vec::new(),
            hdd_index_path: None,
            follow_symlinks_roots: Vec::new(),
            query_history: Vec::new(),
            deprioritized_folder_names: default_deprioritized_folder_names(),
            pdf_text_roots: Vec::new(),
        }
    }
}

pub fn load_config_from_str(json: &str) -> Result<Config, serde_json::Error> {
    let mut config: Config = serde_json::from_str(json)?;
    normalize_query_history(&mut config.query_history);
    Ok(config)
}

pub fn config_dir() -> PathBuf {
    dirs::config_dir()
        .unwrap_or_else(|| PathBuf::from(std::env::var("HOME").unwrap_or_default()).join(".config"))
        .join("everything-search")
}

pub fn config_file_path() -> PathBuf {
    config_dir().join("config.json")
}

/// Query history is scratch data, not configuration: it stays out of the synced
/// config and is rewritten on every settled search, which is what a cache is
/// for.
pub fn query_history_path() -> PathBuf {
    dirs::cache_dir()
        .unwrap_or_else(|| PathBuf::from(std::env::var("HOME").unwrap_or_default()).join(".cache"))
        .join("everything-search")
        .join("query_history.json")
}

/// Hostname sanitized for use in file names, matching the Qt JsonStore rules.
pub fn host_name() -> String {
    let raw = std::fs::read_to_string("/proc/sys/kernel/hostname")
        .or_else(|_| std::fs::read_to_string("/etc/hostname"))
        .or_else(|_| std::env::var("HOSTNAME"))
        .unwrap_or_default();
    let raw = raw.trim();
    if raw.is_empty() {
        return "unknown-host".to_string();
    }
    raw.chars()
        .map(|character| {
            if character.is_ascii_alphanumeric() || matches!(character, '-' | '_' | '.') {
                character
            } else {
                '_'
            }
        })
        .collect()
}

/// Per-machine overrides kept out of the shared config so a synced dotfiles
/// repository never applies another host's drives.
pub fn host_config_file_path() -> PathBuf {
    config_dir().join(format!("{}_config.json", host_name()))
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct HostConfig {
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub hdd_roots: Option<Vec<String>>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub hdd_index_path: Option<String>,
    /// Read from older files only: the history lives in the cache now, and this
    /// copy is moved there on the next start.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub query_history: Option<Vec<String>>,
    /// Directories on this machine's disks, like the HDD roots.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub pdf_text_roots: Option<Vec<String>>,
}

impl HostConfig {
    fn from_config(config: &Config) -> Self {
        Self {
            hdd_roots: Some(config.hdd_roots.clone()),
            hdd_index_path: config.hdd_index_path.clone(),
            query_history: None,
            pdf_text_roots: Some(config.pdf_text_roots.clone()),
        }
    }

    fn apply_to(self, config: &mut Config) {
        if let Some(hdd_roots) = self.hdd_roots {
            config.hdd_roots = hdd_roots;
        }
        if let Some(pdf_text_roots) = self.pdf_text_roots {
            config.pdf_text_roots = pdf_text_roots;
        }
        // The host file is authoritative: an absent path means "use the
        // default location", even if the shared legacy config still has one.
        config.hdd_index_path = self.hdd_index_path;
        if let Some(query_history) = self.query_history {
            config.query_history = query_history;
        }
        normalize_query_history(&mut config.query_history);
    }
}

fn migrate_legacy_exclude_patterns(patterns: &mut Vec<String>) -> bool {
    const REPLACEMENTS: [(&str, &str); 4] = [
        ("*cache*", ".cache"),
        ("*Cache*", "Cache"),
        ("*build*", "build"),
        ("*target*", "target"),
    ];

    let mut migrated = Vec::with_capacity(patterns.len());
    let mut changed = false;
    for pattern in patterns.iter() {
        if let Some((_, exact)) = REPLACEMENTS.iter().find(|(legacy, _)| pattern == legacy) {
            changed = true;
            let already_present =
                patterns.iter().any(|p| p == exact) || migrated.iter().any(|p| p == exact);
            if !already_present {
                migrated.push((*exact).to_string());
            }
        } else {
            migrated.push(pattern.clone());
        }
    }
    if changed {
        *patterns = migrated;
    }
    changed
}

fn read_shared_config_str(content: &str) -> Result<(Config, bool), serde_json::Error> {
    let mut config = load_config_from_str(content)?;
    let mut migrated = false;
    if let Ok(value) = serde_json::from_str::<serde_json::Value>(content) {
        if shared_data_revision(&value) < SHARED_DATA_REVISION {
            migrated = migrate_legacy_exclude_patterns(&mut config.exclude_patterns);
        }
    }
    Ok((config, migrated))
}

fn read_config_file(path: &Path) -> Option<(Config, bool)> {
    let content = std::fs::read_to_string(path).ok()?;
    match read_shared_config_str(&content) {
        Ok(parsed) => Some(parsed),
        Err(error) => {
            warn!("Failed to parse config at {}: {}", path.display(), error);
            None
        }
    }
}

/// Reads the history file, or moves the copy older builds kept in the config
/// files into it. `path` is explicit so tests can use a temporary directory.
fn query_history_from_file(path: &Path, legacy: Vec<String>) -> Vec<String> {
    if let Ok(content) = std::fs::read_to_string(path) {
        match serde_json::from_str::<Vec<String>>(&content) {
            Ok(mut history) => {
                normalize_query_history(&mut history);
                return history;
            }
            Err(error) => warn!("Failed to parse {}: {}", path.display(), error),
        }
    }

    let mut history = legacy;
    normalize_query_history(&mut history);
    if !history.is_empty() {
        if let Err(error) = write_query_history_file(path, &history) {
            warn!("Failed to write {}: {}", path.display(), error);
        }
    }
    history
}

static TEMP_FILE_COUNTER: AtomicU64 = AtomicU64::new(0);

struct ConfigWriteLock {
    _file: std::fs::File,
}

fn write_text_atomic(path: &Path, contents: &str) -> Result<(), String> {
    let parent = path
        .parent()
        .ok_or_else(|| format!("{} has no parent directory", path.display()))?;
    let file_name = path
        .file_name()
        .ok_or_else(|| format!("{} has no file name", path.display()))?;
    std::fs::create_dir_all(parent).map_err(|error| error.to_string())?;
    let temp_path = parent.join(format!(
        ".{}.tmp.{}.{}",
        file_name.to_string_lossy(),
        std::process::id(),
        TEMP_FILE_COUNTER.fetch_add(1, Ordering::Relaxed)
    ));
    let result = (|| -> std::io::Result<()> {
        use std::io::Write;
        let mut file = std::fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temp_path)?;
        file.write_all(contents.as_bytes())?;
        file.sync_all()?;
        drop(file);
        std::fs::rename(&temp_path, path)?;
        if let Ok(directory) = std::fs::File::open(parent) {
            let _ = directory.sync_all();
        }
        Ok(())
    })();
    if result.is_err() {
        let _ = std::fs::remove_file(&temp_path);
    }
    result.map_err(|error| error.to_string())
}

fn lock_config_write(path: &Path) -> Result<ConfigWriteLock, String> {
    use std::hash::{Hash, Hasher};
    let mut hasher = std::collections::hash_map::DefaultHasher::new();
    path.hash(&mut hasher);
    let base = dirs::cache_dir()
        .unwrap_or_else(std::env::temp_dir)
        .join("everything-search");
    std::fs::create_dir_all(&base).map_err(|error| error.to_string())?;
    let lock_path = base.join(format!("config-write-{:016x}.lock", hasher.finish()));
    let file = std::fs::OpenOptions::new()
        .create(true)
        .read(true)
        .write(true)
        .truncate(false)
        .open(&lock_path)
        .map_err(|error| error.to_string())?;
    rustix::fs::flock(&file, rustix::fs::FlockOperation::LockExclusive)
        .map_err(|error| error.to_string())?;
    Ok(ConfigWriteLock { _file: file })
}

fn write_query_history_file(path: &Path, history: &[String]) -> Result<(), String> {
    let json = serde_json::to_string_pretty(history).map_err(|error| error.to_string())?;
    write_text_atomic(path, &json)
}

fn load_initial_config() -> Config {
    let path = config_file_path();
    let (mut config, migrated_excludes) = read_config_file(&path).unwrap_or_default();
    if migrated_excludes {
        EXCLUDE_PATTERNS_CONFIG_CLEANUP.store(true, Ordering::Relaxed);
    }

    let host_path = host_config_file_path();
    if host_path.exists() {
        match std::fs::read_to_string(&host_path)
            .map_err(|error| error.to_string())
            .and_then(|content| {
                serde_json::from_str::<HostConfig>(&content).map_err(|error| error.to_string())
            }) {
            Ok(host_config) => host_config.apply_to(&mut config),
            Err(error) => {
                warn!(
                    "Failed to parse host config at {}: {}",
                    host_path.display(),
                    error
                );
            }
        }
    }

    // Whatever the config files still carry is the pre-cache copy: it is moved
    // into the cache, and dropped from the config on the next remembered query
    // rather than rewriting a synced file on every start.
    let legacy_history = std::mem::take(&mut config.query_history);
    if !legacy_history.is_empty() {
        QUERY_HISTORY_CONFIG_CLEANUP.store(true, Ordering::Relaxed);
    }
    config.query_history = query_history_from_file(&query_history_path(), legacy_history);

    config
}

pub fn get_config() -> Config {
    CONFIG.read().unwrap_or_else(|p| p.into_inner()).clone()
}

pub fn update_config(new_config: Config) {
    if let Ok(mut guard) = CONFIG.write() {
        *guard = new_config;
    }
    invalidate_caches();
    crate::hdd_index::invalidate_filter_roots();
}

/// Keys the shared config never carries: the host-specific ones, which belong
/// only in the host-scoped file (synced they would point another machine at
/// this one's disks), and the query history, which lives in the cache.
const SHARED_CONFIG_EXCLUDED_KEYS: [&str; 4] = [
    "hdd_roots",
    "hdd_index_path",
    "query_history",
    "pdf_text_roots",
];

fn without_shared_config_excluded_keys(mut value: serde_json::Value) -> serde_json::Value {
    if let Some(object) = value.as_object_mut() {
        for key in SHARED_CONFIG_EXCLUDED_KEYS {
            object.remove(key);
        }
    }
    value
}

fn shared_config_json(config: &Config) -> Result<String, String> {
    let value = serde_json::to_value(config).map_err(|e| e.to_string())?;
    serde_json::to_string_pretty(&without_shared_config_excluded_keys(value))
        .map_err(|e| e.to_string())
}

/// Bump when the stored keys change: older builds then leave config.json alone.
const SHARED_DATA_REVISION: u64 = 2;

/// Absent means a file predating the marker. A value this build cannot read has
/// to look newer than everything, never older than what it writes.
fn shared_data_revision(value: &serde_json::Value) -> u64 {
    match value.get("data_revision") {
        None => 0,
        Some(serde_json::Value::Number(number)) => number.as_u64().unwrap_or(u64::MAX),
        Some(_) => u64::MAX,
    }
}

/// Overlays the keys this build knows onto the file that is already there: the
/// config is synced, so an older build must not drop keys it does not know.
fn merge_shared_config(existing: Option<&str>, mapped: serde_json::Value) -> serde_json::Value {
    let mut object = match mapped {
        serde_json::Value::Object(object) => object,
        other => return other,
    };
    let previous = existing
        .and_then(|text| serde_json::from_str::<serde_json::Value>(text).ok())
        .and_then(|value| match value {
            serde_json::Value::Object(object) => Some(object),
            _ => None,
        });
    if let Some(previous) = previous {
        for (key, value) in previous {
            object.entry(key).or_insert(value);
        }
    }
    serde_json::Value::Object(object)
}

/// Merges `mapped` into `existing`, or returns None when `existing` was written
/// by a newer build.
fn merged_shared_config(
    existing: Option<&str>,
    mapped: serde_json::Value,
) -> Option<serde_json::Value> {
    let stored = match existing {
        None => None,
        Some(text) => match serde_json::from_str::<serde_json::Value>(text) {
            Ok(value) => Some(value),
            // Never overwrite malformed JSON; preserve it for repair instead.
            Err(_) => return None,
        },
    };
    if stored
        .as_ref()
        .is_some_and(|value| shared_data_revision(value) > SHARED_DATA_REVISION)
    {
        return None;
    }

    // The merge restores every unknown key, which would otherwise bring the host
    // keys back from a file written before they moved to the host config, and
    // the history from before it moved to the cache.
    let mut merged = without_shared_config_excluded_keys(merge_shared_config(existing, mapped));
    if let Some(object) = merged.as_object_mut() {
        object.insert(
            "data_revision".to_string(),
            serde_json::Value::from(SHARED_DATA_REVISION),
        );
    }
    Some(merged)
}

pub fn save_config(config: &Config) -> Result<(), String> {
    let dir = config_dir();
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let shared_path = config_file_path();
    let _lock = lock_config_write(&shared_path)?;

    // The host file goes first: it is the only copy of the keys dropped below.
    // The query history is in neither file; remember_query() owns its cache.
    let host_path = host_config_file_path();
    let host_json = serde_json::to_string_pretty(&HostConfig::from_config(config))
        .map_err(|e| e.to_string())?;
    write_text_atomic(&host_path, &host_json)?;

    let mapped: serde_json::Value =
        serde_json::from_str(&shared_config_json(config)?).map_err(|e| e.to_string())?;
    let existing = match std::fs::read_to_string(&shared_path) {
        Ok(text) => Some(text),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => None,
        Err(error) => {
            return Err(format!("read {}: {error}", shared_path.display()));
        }
    };
    let Some(shared) = merged_shared_config(existing.as_deref(), mapped) else {
        warn!(
            "Not rewriting {}: a newer build owns it or its contents are invalid",
            shared_path.display()
        );
        return Ok(());
    };
    let json = serde_json::to_string_pretty(&shared).map_err(|e| e.to_string())?;
    write_text_atomic(&shared_path, &json)?;
    Ok(())
}

fn push_query_history(history: &mut Vec<String>, query: &str) {
    const QUERY_HISTORY_LIMIT: usize = 20;

    let query = query.trim();
    if query.is_empty() {
        return;
    }
    history.retain(|saved| saved != query);
    history.insert(0, query.to_string());
    history.truncate(QUERY_HISTORY_LIMIT);
}

fn normalize_query_history(history: &mut Vec<String>) {
    let existing = std::mem::take(history);
    for query in existing.into_iter().rev() {
        push_query_history(history, &query);
    }
}

pub fn remember_query(query: &str) -> Result<(), String> {
    let mut config = get_config();
    let query = query.trim();
    if query.is_empty()
        || config
            .query_history
            .first()
            .is_some_and(|saved| saved == query)
    {
        return Ok(());
    }
    push_query_history(&mut config.query_history, query);
    // Only the history file is rewritten: a search must not touch the config.
    write_query_history_file(&query_history_path(), &config.query_history)?;
    if QUERY_HISTORY_CONFIG_CLEANUP.swap(false, Ordering::Relaxed) {
        // The one start after the move out of the config files: save them so a
        // synced config stops carrying query history.
        if let Err(error) = save_config(&config) {
            warn!("Failed to drop the query history from the config: {error}");
            QUERY_HISTORY_CONFIG_CLEANUP.store(true, Ordering::Relaxed);
        }
    }
    *CONFIG
        .write()
        .unwrap_or_else(|poisoned| poisoned.into_inner()) = config;
    Ok(())
}

pub fn invalidate_caches() {
    if let Ok(mut g) = SEARCH_ROOTS_CACHE.lock() {
        *g = None;
    }
    if let Ok(mut g) = CHANGED_WITHIN_CACHE.lock() {
        *g = None;
    }
    if let Ok(mut g) = EXCLUDE_PATTERNS_CACHE.write() {
        *g = None;
    }
    if let Ok(mut g) = EXCLUDE_PREFIXES_CACHE.write() {
        *g = None;
    }
}

pub fn normalize_path(p: &str) -> String {
    let mut s = p.to_string();
    while s.ends_with('/') && s.len() > 1 {
        s.pop();
    }
    s
}

pub fn expand_roots(roots: &[String]) -> Vec<String> {
    let mut expanded = Vec::new();
    for root in roots {
        let start_len = expanded.len();
        if root.contains("**") {
            expand_recursive_root(root, &mut expanded);
        } else if root.contains('*') || root.contains('?') || root.contains('[') {
            match glob::glob(root) {
                Ok(paths) => expanded.extend(
                    paths
                        .filter_map(Result::ok)
                        .filter(|path| path.is_dir())
                        .map(|path| crate::path_identity::encode_os_path(&path)),
                ),
                Err(error) => warn!("Invalid search root glob '{}': {}", root, error),
            }
        } else {
            expanded.push(crate::path_identity::encode_text(root));
        }
        if start_len == expanded.len()
            && (root.contains('*') || root.contains('?') || root.contains('['))
        {
            warn!("Search root glob matched no directories: {}", root);
        }
    }
    expanded
}

fn expand_recursive_root(pattern: &str, expanded: &mut Vec<String>) {
    let Ok(glob_pattern) = glob::Pattern::new(pattern) else {
        warn!("Invalid recursive search root glob: {}", pattern);
        return;
    };
    let wildcard_index = pattern.find(['*', '?', '[']).unwrap_or(pattern.len());
    let prefix = &pattern[..wildcard_index];
    let walk_root = prefix
        .rfind('/')
        .map(|index| &prefix[..index.max(1)])
        .filter(|root| !root.is_empty())
        .unwrap_or(".");

    for entry in walkdir::WalkDir::new(walk_root)
        .follow_links(true)
        .into_iter()
        .filter_map(Result::ok)
    {
        if entry.file_type().is_dir() && glob_pattern.matches_path(entry.path()) {
            expanded.push(crate::path_identity::encode_os_path(entry.path()));
        }
    }
}

pub fn is_rotational_path(path_str: &str) -> bool {
    let path = crate::path_identity::decode_path(path_str);
    if !path.exists() {
        return false;
    }
    #[cfg(target_os = "linux")]
    {
        use std::os::unix::fs::MetadataExt;
        if let Ok(meta) = std::fs::metadata(&path) {
            let dev = meta.dev();
            let major = rustix::fs::major(dev);
            let minor = rustix::fs::minor(dev);
            let sys_path = PathBuf::from(format!("/sys/dev/block/{}:{}", major, minor));
            if let Ok(real_sys_path) = std::fs::canonicalize(&sys_path) {
                let mut current = real_sys_path.as_path();
                loop {
                    let rot_file = current.join("queue/rotational");
                    if rot_file.exists() {
                        if let Ok(content) = std::fs::read_to_string(&rot_file) {
                            return content.trim() == "1";
                        }
                    }
                    if let Some(parent) = current.parent() {
                        current = parent;
                    } else {
                        break;
                    }
                }
            }
        }
    }
    false
}

static CONFIG: Lazy<RwLock<Config>> = Lazy::new(|| RwLock::new(load_initial_config()));

/// A pre-cache query history was found in the config files and has to be
/// dropped from them.
static QUERY_HISTORY_CONFIG_CLEANUP: AtomicBool = AtomicBool::new(false);
/// Legacy overly-broad exclude wildcards (`*build*`, `*target*`, `*cache*`,
/// `*Cache*`) were migrated in memory and should be persisted once.
static EXCLUDE_PATTERNS_CONFIG_CLEANUP: AtomicBool = AtomicBool::new(false);

pub fn persist_migrated_config_if_needed() {
    if EXCLUDE_PATTERNS_CONFIG_CLEANUP.swap(false, Ordering::Relaxed) {
        let config = get_config();
        if let Err(error) = save_config(&config) {
            warn!("Failed to persist migrated exclude_patterns in config: {error}");
            EXCLUDE_PATTERNS_CONFIG_CLEANUP.store(true, Ordering::Relaxed);
        }
    }
}

static LIVE_OVERLAY: once_cell::sync::OnceCell<crate::live_watch::LiveOverlay> =
    once_cell::sync::OnceCell::new();

/// Starts the fanotify-based live overlay for `roots`. Call once at startup; a no-op if
/// already initialized. Safe to call even where fanotify isn't available (see `live_watch`).
pub fn init_live_overlay(roots: Vec<String>) {
    let _ = LIVE_OVERLAY.set(crate::live_watch::spawn(&roots));
}

/// Paths the warm-index refresh has added or removed since the app started.
///
/// The arena is immutable between crawls, so runtime changes are published
/// here instead: additions are merged into every result set, removals suppress
/// arena rows that no longer exist.
static WARM_CHANGES: Lazy<crate::live_watch::LiveOverlay> = Lazy::new(Default::default);

pub fn record_live_changes(added: &[String], removed: &[String]) {
    for path in added {
        WARM_CHANGES.record(path.clone());
    }
    for path in removed {
        WARM_CHANGES.record_removed(path.clone());
    }
}

/// Suppresses arena rows for paths the caller already knows are gone.
///
/// The refresh only marks a file deleted once its sweep cursor reaches the
/// containing directory, which on an idle loop is one pass over every indexed
/// directory (measured at ~2 min on a 76k-directory home tree). A client that
/// just deleted a path itself cannot wait that long: without this, its own
/// deletion would still be offered back by the next search. The background
/// refresh keeps its authority: re-reading the directory reports the path as
/// present again if it was restored in the meantime.
pub fn record_paths_removed(paths: &[String]) {
    for path in paths {
        WARM_CHANGES.record_removed(path.clone());
    }
}

pub fn live_removed_paths() -> Vec<String> {
    WARM_CHANGES.removed_paths()
}

pub fn live_changes_snapshot_sequence() -> u64 {
    WARM_CHANGES.snapshot_sequence()
}

pub fn reconcile_live_changes_after_snapshot(sequence: u64) {
    WARM_CHANGES.reconcile_existing_paths(sequence);
}

/// True when `path` itself, or any ancestor directory, was removed. A deleted
/// directory removes its whole subtree from the live overlay, so matching only
/// the exact path would let the warm arena's stale children back in.
pub fn path_is_removed(path: &str, removed_paths: &AHashSet<String>) -> bool {
    if removed_paths.is_empty() {
        return false;
    }
    if removed_paths.contains(path) {
        return true;
    }

    let mut current = path;
    while let Some(index) = current.rfind('/') {
        current = if index == 0 { "/" } else { &current[..index] };
        if removed_paths.contains(current) {
            return true;
        }
        if current == "/" {
            break;
        }
    }
    false
}

/// Paths created/moved-in since the live overlay started, regardless of whether the
/// index or fd have caught up to them yet. Empty if `init_live_overlay` was never called or fanotify
/// is unavailable.
pub fn live_overlay_paths() -> Vec<String> {
    let mut paths = LIVE_OVERLAY
        .get()
        .map(|overlay| overlay.recent_paths())
        .unwrap_or_default();
    paths.extend(WARM_CHANGES.recent_paths());
    paths.sort_unstable();
    paths.dedup();
    paths
}

static FD_BINARY: Lazy<&'static str> = Lazy::new(|| {
    if which_exists("fd") {
        "fd"
    } else if which_exists("fdfind") {
        "fdfind"
    } else {
        warn!("Neither 'fd' nor 'fdfind' found in $PATH; fd-based searches will fail");
        "fd"
    }
});

static FIND_BINARY: Lazy<&'static str> =
    Lazy::new(|| if which_exists("bfs") { "bfs" } else { "find" });

fn which_exists(name: &str) -> bool {
    std::process::Command::new("which")
        .arg(name)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map(|s| s.success())
        .unwrap_or(false)
}

pub fn check_dependencies() -> Vec<String> {
    let mut missing = Vec::new();
    if !which_exists("fd") && !which_exists("fdfind") {
        missing.push("fd (or fdfind)".to_string());
    }
    if !which_exists("bfs") && !which_exists("find") {
        missing.push("bfs or find (bfs preferred for performance)".to_string());
    }
    if !which_exists("rga") {
        missing.push("rga (ripgrep-all, optional for content search)".to_string());
    }
    missing
}

type TimedStringList = Option<(Instant, Vec<String>)>;
type TimedString = Option<(Instant, String)>;

static SEARCH_ROOTS_CACHE: Lazy<Mutex<TimedStringList>> = Lazy::new(|| Mutex::new(None));
static CHANGED_WITHIN_CACHE: Lazy<Mutex<TimedString>> = Lazy::new(|| Mutex::new(None));

pub async fn get_search_roots_cached() -> Vec<String> {
    if let Ok(g) = SEARCH_ROOTS_CACHE.lock() {
        if let Some((ts, roots)) = &*g {
            if ts.elapsed() < Duration::from_secs(5) {
                return roots.clone();
            }
        }
    }
    let roots = get_search_roots().await;
    if let Ok(mut g) = SEARCH_ROOTS_CACHE.lock() {
        *g = Some((Instant::now(), roots.clone()));
    }
    roots
}

pub async fn get_changed_within_cached() -> String {
    if let Ok(g) = CHANGED_WITHIN_CACHE.lock() {
        if let Some((ts, val)) = &*g {
            if ts.elapsed() < Duration::from_secs(5) {
                return val.clone();
            }
        }
    }
    let val = compute_newest_changed_within().await;
    if let Ok(mut g) = CHANGED_WITHIN_CACHE.lock() {
        *g = Some((Instant::now(), val.clone()));
    }
    val
}

pub fn get_exclude_patterns() -> Vec<String> {
    get_config().exclude_patterns
}

pub fn get_exclude_path_prefixes() -> Vec<String> {
    get_config().exclude_path_prefixes
}

pub fn changed_within_to_minutes(s: &str) -> Option<u64> {
    let s = s.trim();
    if let Some(n) = s.strip_suffix("months").and_then(|n| n.parse::<u64>().ok()) {
        Some(n * 30 * 24 * 60)
    } else if let Some(n) = s.strip_suffix("month").and_then(|n| n.parse::<u64>().ok()) {
        Some(n * 30 * 24 * 60)
    } else if let Some(n) = s.strip_suffix('w').and_then(|n| n.parse::<u64>().ok()) {
        Some(n * 7 * 24 * 60)
    } else if let Some(n) = s.strip_suffix('d').and_then(|n| n.parse::<u64>().ok()) {
        Some(n * 24 * 60)
    } else if let Some(n) = s.strip_suffix('h').and_then(|n| n.parse::<u64>().ok()) {
        Some(n * 60)
    } else {
        s.strip_suffix('m').and_then(|n| n.parse::<u64>().ok())
    }
}

struct ExcludePatterns {
    _patterns: Vec<String>,
    compiled_patterns: Vec<(Vec<String>, bool)>,
}

struct ExcludePrefixes {
    prefixes: Vec<String>,
    slash_prefixes: Vec<String>,
    explicit_roots: Vec<String>,
    explicit_slash_roots: Vec<String>,
}

static EXCLUDE_PATTERNS_CACHE: Lazy<RwLock<Option<Arc<ExcludePatterns>>>> =
    Lazy::new(|| RwLock::new(None));
static EXCLUDE_PREFIXES_CACHE: Lazy<RwLock<Option<Arc<ExcludePrefixes>>>> =
    Lazy::new(|| RwLock::new(None));

fn compile_patterns(raw: &[String]) -> Vec<(Vec<String>, bool)> {
    raw.iter()
        .map(|pattern| {
            let escaped = crate::path_identity::escape_legacy_markers(pattern);
            let mut pat = escaped.as_str();
            if pat.ends_with('/') && pat.len() > 1 {
                pat = &pat[..pat.len() - 1];
            }
            let anchored = pat.starts_with('/');
            if anchored {
                pat = &pat[1..];
            }
            let has_double_star_prefix = pat.starts_with("**/");
            if has_double_star_prefix {
                pat = &pat[3..];
            }
            let comps: Vec<String> = pat.split('/').map(|s| s.to_string()).collect();
            (comps, anchored && !has_double_star_prefix)
        })
        .collect()
}

fn collect_explicit_roots(config: &Config) -> (Vec<String>, Vec<String>) {
    let mut explicit_roots = Vec::new();
    let extra = expand_roots(&config.extra_roots);
    let symlink = expand_roots(&config.follow_symlinks_roots);

    for root in config
        .hdd_roots
        .iter()
        .map(|root| crate::path_identity::encode_text(root))
        .chain(
            extra
                .iter()
                .chain(symlink.iter())
                .map(|root| normalize_path(root)),
        )
    {
        let norm = normalize_path(&root);
        if norm != "/" && !norm.is_empty() && !explicit_roots.contains(&norm) {
            explicit_roots.push(norm);
        }
    }
    if let Some(home) = dirs::home_dir() {
        let norm = crate::path_identity::encode_os_path(&home);
        if norm != "/" && !norm.is_empty() && !explicit_roots.contains(&norm) {
            explicit_roots.push(norm);
        }
    }
    let explicit_slash_roots = explicit_roots.iter().map(|r| format!("{}/", r)).collect();
    (explicit_roots, explicit_slash_roots)
}

fn get_exclude_patterns_compiled() -> Arc<ExcludePatterns> {
    if let Some(cached) = EXCLUDE_PATTERNS_CACHE
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .as_ref()
    {
        return Arc::clone(cached);
    }
    let config = get_config();
    let compiled_patterns = compile_patterns(&config.exclude_patterns);
    let compiled = Arc::new(ExcludePatterns {
        _patterns: config.exclude_patterns.clone(),
        compiled_patterns,
    });
    *EXCLUDE_PATTERNS_CACHE
        .write()
        .unwrap_or_else(|poisoned| poisoned.into_inner()) = Some(Arc::clone(&compiled));
    compiled
}

fn get_exclude_prefixes_compiled() -> Arc<ExcludePrefixes> {
    if let Some(cached) = EXCLUDE_PREFIXES_CACHE
        .read()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .as_ref()
    {
        return Arc::clone(cached);
    }
    let config = get_config();

    let mut all_prefixes: Vec<String> = config
        .exclude_path_prefixes
        .iter()
        .map(|prefix| crate::path_identity::encode_text(prefix))
        .collect();
    for hdd in &config.hdd_roots {
        let normalized = crate::path_identity::encode_text(hdd);
        if !all_prefixes.contains(&normalized) {
            all_prefixes.push(normalized);
        }
    }

    let slash_prefixes = all_prefixes.iter().map(|p| format!("{}/", p)).collect();
    let (explicit_roots, explicit_slash_roots) = collect_explicit_roots(&config);

    let compiled = Arc::new(ExcludePrefixes {
        prefixes: all_prefixes,
        slash_prefixes,
        explicit_roots,
        explicit_slash_roots,
    });
    *EXCLUDE_PREFIXES_CACHE
        .write()
        .unwrap_or_else(|poisoned| poisoned.into_inner()) = Some(Arc::clone(&compiled));
    compiled
}

pub struct CompiledExcludeHandle {
    patterns: Arc<ExcludePatterns>,
    prefixes: Arc<ExcludePrefixes>,
}

enum ProtectionKind<'a> {
    AncestorOrExact,
    InsideExplicitRoot(&'a str),
}

fn check_protection<'a>(
    path_str: &str,
    compiled: &'a ExcludePrefixes,
) -> Option<ProtectionKind<'a>> {
    let mut deepest_root = None;
    for (j, eroot) in compiled.explicit_roots.iter().enumerate() {
        let is_ancestor = path_str == eroot
            || (eroot.starts_with(path_str) && eroot.as_bytes().get(path_str.len()) == Some(&b'/'));
        if is_ancestor {
            return Some(ProtectionKind::AncestorOrExact);
        }
        if path_str.starts_with(&compiled.explicit_slash_roots[j])
            && deepest_root.is_none_or(|root: &str| eroot.len() > root.len())
        {
            deepest_root = Some(eroot.as_str());
        }
    }
    deepest_root.map(ProtectionKind::InsideExplicitRoot)
}

impl CompiledExcludeHandle {
    pub fn from_config_cache() -> Self {
        Self {
            patterns: get_exclude_patterns_compiled(),
            prefixes: get_exclude_prefixes_compiled(),
        }
    }

    pub fn from_patterns(patterns: &[String], prefixes: &[String]) -> Self {
        let compiled_patterns = compile_patterns(patterns);
        let ep = Arc::new(ExcludePatterns {
            _patterns: patterns.to_vec(),
            compiled_patterns,
        });
        let config = get_config();
        let (explicit_roots, explicit_slash_roots) = collect_explicit_roots(&config);
        let encoded_prefixes: Vec<String> = prefixes
            .iter()
            .map(|prefix| crate::path_identity::encode_text(prefix))
            .collect();
        let slash_prefixes = encoded_prefixes.iter().map(|p| format!("{}/", p)).collect();
        let epr = Arc::new(ExcludePrefixes {
            prefixes: encoded_prefixes,
            slash_prefixes,
            explicit_roots,
            explicit_slash_roots,
        });
        Self {
            patterns: ep,
            prefixes: epr,
        }
    }

    #[inline]
    pub fn is_excluded(&self, path: &str) -> bool {
        let mut path_str = path;
        if path_str.ends_with('/') && path_str.len() > 1 {
            path_str = &path_str[..path_str.len() - 1];
        }

        match check_protection(path_str, &self.prefixes) {
            Some(ProtectionKind::AncestorOrExact) => false,
            Some(ProtectionKind::InsideExplicitRoot(eroot)) => {
                let rel_path = &path_str[eroot.len()..];
                // A configured root keeps its contents reachable when some
                // *ancestor* is a prefix exclusion (`/sys` must not hide the
                // `/sys/bus/pci` root), but a prefix *below* the root is more
                // specific and has to win: excluding `~/go/pkg/mod` while home
                // stays indexed is the whole point of that setting.
                path_matches_excludes_fast(rel_path, &self.patterns)
                    || path_is_prefix_excluded_fast(path_str, &self.prefixes)
            }
            None => {
                path_matches_excludes_fast(path_str, &self.patterns)
                    || path_is_prefix_excluded_fast(path_str, &self.prefixes)
            }
        }
    }
}

struct DirGuard(*mut libc::DIR);

impl Drop for DirGuard {
    fn drop(&mut self) {
        if !self.0.is_null() {
            // SAFETY: `self.0` was returned by `libc::opendir` and is closed once on drop.
            unsafe {
                libc::closedir(self.0);
            }
        }
    }
}

/// Collects entries whose inode-change time (and optionally modification time)
/// is newer than `threshold`.
///
/// Uses one `opendir`/`readdir` + `statx(dir_fd, d_name)` per directory so
/// empty-query recent scans avoid duplicate `open`s and per-entry `DirEntry`
/// heap allocations.
fn walk_dir_ctime(
    dir: &Path,
    threshold: i64,
    patterns: &ExcludePatterns,
    prefixes: &ExcludePrefixes,
    type_filter: &TypeFilter,
    include_mtime: bool,
) -> Vec<String> {
    use rayon::prelude::*;
    use std::ffi::{CStr, CString, OsStr};
    use std::os::fd::BorrowedFd;
    use std::os::unix::ffi::OsStrExt;

    let want_dirs = *type_filter != TypeFilter::File;
    let want_non_dirs = *type_filter != TypeFilter::Dir;

    let dir_encoded = crate::path_identity::encode_os_path(dir);
    let dir_trimmed = if dir_encoded.len() > 1 {
        dir_encoded.trim_end_matches('/')
    } else {
        dir_encoded.as_str()
    };
    let dir_slash = if dir_trimmed == "/" {
        "/".to_string()
    } else {
        format!("{dir_trimmed}/")
    };
    let check_child_prefixes = !prefixes.prefixes.is_empty()
        && (dir_trimmed == "/"
            || prefixes.prefixes.iter().enumerate().any(|(i, prefix)| {
                dir_trimmed == prefix
                    || dir_trimmed.starts_with(&prefixes.slash_prefixes[i])
                    || prefix.starts_with(&dir_slash)
            }));
    let has_patterns = !patterns.compiled_patterns.is_empty();
    let protection = check_protection(dir_trimmed, prefixes);
    let pattern_base = match protection {
        Some(ProtectionKind::InsideExplicitRoot(eroot)) => &dir_trimmed[eroot.len()..],
        Some(ProtectionKind::AncestorOrExact)
            if prefixes
                .explicit_roots
                .iter()
                .any(|eroot| eroot == dir_trimmed) =>
        {
            ""
        }
        _ => dir_trimmed,
    };
    let mut dir_comps: SmallVec<[&str; 24]> = SmallVec::new();
    if has_patterns && !pattern_base.is_empty() && pattern_base != "/" {
        let stripped = pattern_base.strip_prefix('/').unwrap_or(pattern_base);
        dir_comps.extend(stripped.split('/'));
    }

    let mut local: Vec<String> = Vec::new();
    let mut subdirs: Vec<PathBuf> = Vec::new();

    {
        let Ok(c_dir) = CString::new(dir.as_os_str().as_bytes()) else {
            return vec![];
        };
        // SAFETY: `c_dir` is NUL-terminated.
        let dir_ptr = unsafe { libc::opendir(c_dir.as_ptr()) };
        if dir_ptr.is_null() {
            return vec![];
        }
        let _dir_guard = DirGuard(dir_ptr);
        // SAFETY: `dir_ptr` is non-null and stays open for the lifetime of `_dir_guard`.
        let raw_fd = unsafe { libc::dirfd(dir_ptr) };
        if raw_fd < 0 {
            return vec![];
        }
        // SAFETY: `raw_fd` belongs to `_dir_guard` for this block.
        let dir_fd = unsafe { BorrowedFd::borrow_raw(raw_fd) };

        loop {
            // SAFETY: `dir_ptr` is exclusively owned by this function.
            let entry = unsafe { libc::readdir(dir_ptr) };
            if entry.is_null() {
                break;
            }
            // SAFETY: `entry` is valid until the next `readdir`/`closedir` call.
            let (d_type, name_cstr) =
                unsafe { ((*entry).d_type, CStr::from_ptr((*entry).d_name.as_ptr())) };
            let name_bytes = name_cstr.to_bytes();
            if name_bytes == b"." || name_bytes == b".." {
                continue;
            }

            let is_dir = d_type == libc::DT_DIR;
            let is_unknown = d_type == libc::DT_UNKNOWN;
            let may_be_symlink = d_type == libc::DT_LNK;
            if !is_dir && !is_unknown && !may_be_symlink && !want_non_dirs {
                continue;
            }

            let encoded_name_owned: String;
            let name_str = match std::str::from_utf8(name_bytes) {
                Ok(s) if !s.contains('~') => s,
                _ => {
                    encoded_name_owned = crate::path_identity::encode_bytes(name_bytes);
                    encoded_name_owned.as_str()
                }
            };

            let mut child_path_owned: Option<String> = None;
            if check_child_prefixes {
                let path_str = format!("{dir_slash}{name_str}");
                if path_is_prefix_excluded_fast(&path_str, prefixes) {
                    continue;
                }
                child_path_owned = Some(path_str);
            }

            if has_patterns {
                let mut comps: SmallVec<[&str; 24]> = SmallVec::with_capacity(dir_comps.len() + 1);
                comps.extend(dir_comps.iter().copied());
                comps.push(name_str);
                if path_comps_match_excludes(&comps, patterns) {
                    let protected = matches!(protection, Some(ProtectionKind::AncestorOrExact))
                        && {
                            let path_str = child_path_owned
                                .get_or_insert_with(|| format!("{dir_slash}{name_str}"));
                            check_protection(path_str, prefixes).is_some()
                        };
                    if !protected {
                        continue;
                    }
                }
            }

            let is_recent = |ctime: i64, mtime: i64| -> bool {
                ctime >= threshold || (include_mtime && mtime >= threshold)
            };

            if is_unknown {
                let Some((stat_is_dir, ctime, mtime)) =
                    entry_statx_times(dir_fd, name_cstr, true, include_mtime)
                else {
                    continue;
                };
                if stat_is_dir {
                    if want_dirs && is_recent(ctime, mtime) {
                        local.push(
                            child_path_owned.unwrap_or_else(|| format!("{dir_slash}{name_str}")),
                        );
                    }
                    subdirs.push(dir.join(OsStr::from_bytes(name_bytes)));
                } else if want_non_dirs && is_recent(ctime, mtime) {
                    local
                        .push(child_path_owned.unwrap_or_else(|| format!("{dir_slash}{name_str}")));
                }
            } else if is_dir {
                if want_dirs
                    && entry_statx_times(dir_fd, name_cstr, false, include_mtime)
                        .is_some_and(|(_, ctime, mtime)| is_recent(ctime, mtime))
                {
                    local
                        .push(child_path_owned.unwrap_or_else(|| format!("{dir_slash}{name_str}")));
                }
                subdirs.push(dir.join(OsStr::from_bytes(name_bytes)));
            } else if entry_statx_times(dir_fd, name_cstr, false, include_mtime)
                .is_some_and(|(_, ctime, mtime)| is_recent(ctime, mtime))
            {
                // Symlinks and special files are collected too; the pipeline's
                // stat pass decides what kind they are.
                local.push(child_path_owned.unwrap_or_else(|| format!("{dir_slash}{name_str}")));
            }
        }
    }

    if subdirs.len() == 1 {
        let only = subdirs.pop().unwrap();
        local.extend(walk_dir_ctime(
            &only,
            threshold,
            patterns,
            prefixes,
            type_filter,
            include_mtime,
        ));
    } else if !subdirs.is_empty() {
        let sub: Vec<Vec<String>> = subdirs
            .into_par_iter()
            .map(|d| {
                walk_dir_ctime(
                    &d,
                    threshold,
                    patterns,
                    prefixes,
                    type_filter,
                    include_mtime,
                )
            })
            .collect();
        for s in sub {
            local.extend(s);
        }
    }
    local
}

/// Reads inode-change (and optionally modification) timestamps of one entry,
/// or `None` when it cannot be stat'ed.
#[inline]
fn entry_statx_times(
    dir_fd: std::os::fd::BorrowedFd<'_>,
    name: &std::ffi::CStr,
    with_type: bool,
    with_mtime: bool,
) -> Option<(bool, i64, i64)> {
    use rustix::fs::{AtFlags, StatxFlags};
    let mut flags = StatxFlags::CTIME;
    if with_mtime {
        flags |= StatxFlags::MTIME;
    }
    if with_type {
        flags |= StatxFlags::TYPE;
    }
    rustix::fs::statx(
        dir_fd,
        name,
        AtFlags::SYMLINK_NOFOLLOW | AtFlags::STATX_DONT_SYNC,
        flags,
    )
    .ok()
    .map(|sx| {
        let is_dir = (sx.stx_mode & 0o170000) == 0o040000;
        (is_dir, sx.stx_ctime.tv_sec, sx.stx_mtime.tv_sec)
    })
}

pub async fn search_newest_by_ctime(threshold_unix_secs: i64, roots: Vec<String>) -> Vec<String> {
    search_recent_by_ctime(threshold_unix_secs, roots, TypeFilter::File).await
}

/// Like [`search_newest_by_ctime`], but returns the kinds `type_filter`
/// selects. The empty-query view uses it so a directory created or moved in
/// since the last index refresh is shown alongside the files.
pub async fn search_recent_by_ctime(
    threshold_unix_secs: i64,
    roots: Vec<String>,
    type_filter: TypeFilter,
) -> Vec<String> {
    search_recent_by_timestamps(threshold_unix_secs, roots, type_filter, false).await
}

async fn search_recent_by_timestamps(
    threshold_unix_secs: i64,
    roots: Vec<String>,
    type_filter: TypeFilter,
    include_mtime: bool,
) -> Vec<String> {
    let patterns = get_exclude_patterns_compiled();
    let prefixes = get_exclude_prefixes_compiled();
    tokio::task::spawn_blocking(move || {
        use rayon::prelude::*;
        roots
            .par_iter()
            .flat_map(|root| {
                let native = crate::path_identity::decode_path(root);
                walk_dir_ctime(
                    &native,
                    threshold_unix_secs,
                    &patterns,
                    &prefixes,
                    &type_filter,
                    include_mtime,
                )
            })
            .collect::<Vec<_>>()
    })
    .await
    .unwrap_or_default()
}

pub fn build_find_ctime_cmd(minutes: u64, roots: &[String]) -> Command {
    let excluded_prefixes = get_exclude_path_prefixes();
    let mut cmd = Command::new(*FIND_BINARY);
    cmd.args(["-O3", "-ignore_readdir_race"]);
    cmd.args(roots);
    if !excluded_prefixes.is_empty() {
        cmd.arg("(");
        let mut first = true;
        for prefix in &excluded_prefixes {
            if !first {
                cmd.arg("-o");
            }
            cmd.args(["-path", prefix]);
            first = false;
        }
        cmd.arg(")");
        cmd.arg("-prune");
        cmd.arg("-o");
    }
    cmd.args(["-type", "f", "-cmin", &format!("-{}", minutes), "-print"]);
    cmd
}

fn wildcard_match_ascii(pattern: &str, text: &str, allow_slash: bool) -> bool {
    let p_bytes = pattern.as_bytes();
    let t_bytes = text.as_bytes();
    let mut p_idx = 0;
    let mut t_idx = 0;
    let mut p_star = None;
    let mut t_star = None;

    while t_idx < t_bytes.len() {
        if p_idx < p_bytes.len() && (p_bytes[p_idx] == b'?' || p_bytes[p_idx] == t_bytes[t_idx]) {
            if p_bytes[p_idx] == b'?' && !allow_slash && t_bytes[t_idx] == b'/' {
                if let Some(star) = p_star {
                    p_idx = star + 1;
                    t_star = Some(t_star.unwrap() + 1);
                    t_idx = t_star.unwrap();
                } else {
                    return false;
                }
            } else {
                p_idx += 1;
                t_idx += 1;
            }
        } else if p_idx < p_bytes.len() && p_bytes[p_idx] == b'*' {
            p_star = Some(p_idx);
            t_star = Some(t_idx);
            p_idx += 1;
        } else if let Some(star_idx) = p_star {
            p_idx = star_idx + 1;
            let next_t = t_star.unwrap() + 1;
            t_star = Some(next_t);
            t_idx = next_t;
            if !allow_slash && t_bytes[t_idx - 1] == b'/' {
                return false;
            }
        } else {
            return false;
        }
    }

    while p_idx < p_bytes.len() && p_bytes[p_idx] == b'*' {
        p_idx += 1;
    }

    p_idx == p_bytes.len()
}

fn wildcard_match_unicode(pattern: &str, text: &str, allow_slash: bool) -> bool {
    let pattern: Vec<char> = pattern.chars().collect();
    let text: Vec<char> = text.chars().collect();
    let mut pattern_index = 0;
    let mut text_index = 0;
    let mut pattern_star = None;
    let mut text_star = None;

    while text_index < text.len() {
        if pattern_index < pattern.len()
            && (pattern[pattern_index] == '?' || pattern[pattern_index] == text[text_index])
        {
            if pattern[pattern_index] == '?' && !allow_slash && text[text_index] == '/' {
                if let Some(star) = pattern_star {
                    pattern_index = star + 1;
                    text_star = Some(text_star.unwrap() + 1);
                    text_index = text_star.unwrap();
                } else {
                    return false;
                }
            } else {
                pattern_index += 1;
                text_index += 1;
            }
        } else if pattern_index < pattern.len() && pattern[pattern_index] == '*' {
            pattern_star = Some(pattern_index);
            text_star = Some(text_index);
            pattern_index += 1;
        } else if let Some(star_index) = pattern_star {
            pattern_index = star_index + 1;
            let next_text = text_star.unwrap() + 1;
            text_star = Some(next_text);
            text_index = next_text;
            if !allow_slash && text[text_index - 1] == '/' {
                return false;
            }
        } else {
            return false;
        }
    }

    while pattern_index < pattern.len() && pattern[pattern_index] == '*' {
        pattern_index += 1;
    }

    pattern_index == pattern.len()
}

pub fn wildcard_match(pattern: &str, text: &str, allow_slash: bool) -> bool {
    if pattern.is_ascii() && text.is_ascii() {
        wildcard_match_ascii(pattern, text, allow_slash)
    } else {
        wildcard_match_unicode(pattern, text, allow_slash)
    }
}

fn match_sequence<S: AsRef<str>>(pattern_comps: &[S], path_comps: &[&str]) -> bool {
    let mut p_idx = 0;
    let mut t_idx = 0;
    let mut p_star: Option<usize> = None;
    let mut t_star: Option<usize> = None;

    while t_idx < path_comps.len() {
        if p_idx == pattern_comps.len() {
            return true;
        }
        let pat = pattern_comps[p_idx].as_ref();
        if pat == "**" {
            p_star = Some(p_idx);
            t_star = Some(t_idx);
            p_idx += 1;
        } else if wildcard_match(pat, path_comps[t_idx], false) {
            p_idx += 1;
            t_idx += 1;
        } else if let Some(star_idx) = p_star {
            p_idx = star_idx + 1;
            let next_t = t_star.unwrap() + 1;
            t_star = Some(next_t);
            t_idx = next_t;
        } else {
            return false;
        }
    }

    while p_idx < pattern_comps.len() && pattern_comps[p_idx].as_ref() == "**" {
        p_idx += 1;
    }

    p_idx == pattern_comps.len()
}

fn components_match<S: AsRef<str>>(
    pattern_comps: &[S],
    path_comps: &[&str],
    anchored: bool,
) -> bool {
    if anchored {
        match_sequence(pattern_comps, path_comps)
    } else {
        (0..=path_comps.len())
            .any(|start_idx| match_sequence(pattern_comps, &path_comps[start_idx..]))
    }
}

pub fn path_matches_excludes(path: &str, patterns: &[String]) -> bool {
    if patterns.is_empty() {
        return false;
    }
    let mut path_str = path;
    if path_str.ends_with('/') && path_str.len() > 1 {
        path_str = &path_str[..path_str.len() - 1];
    }
    let path_comps: SmallVec<[&str; 24]> = if let Some(stripped) = path_str.strip_prefix('/') {
        stripped.split('/').collect()
    } else {
        path_str.split('/').collect()
    };

    patterns.iter().any(|pattern| {
        let mut pat = pattern.as_str();
        if pat.is_empty() {
            return false;
        }
        if pat.ends_with('/') && pat.len() > 1 {
            pat = &pat[..pat.len() - 1];
        }

        let anchored = pat.starts_with('/');
        if anchored {
            pat = &pat[1..];
        }

        let has_double_star_prefix = pat.starts_with("**/");
        if has_double_star_prefix {
            pat = &pat[3..];
        }

        let pattern_comps: SmallVec<[&str; 8]> = pat.split('/').collect();

        components_match(
            &pattern_comps,
            &path_comps,
            anchored && !has_double_star_prefix,
        )
    })
}

#[inline]
fn path_comps_match_excludes(path_comps: &[&str], compiled: &ExcludePatterns) -> bool {
    compiled
        .compiled_patterns
        .iter()
        .any(|(pattern_comps, anchored)| components_match(pattern_comps, path_comps, *anchored))
}

#[inline]
fn path_matches_excludes_fast(path: &str, compiled: &ExcludePatterns) -> bool {
    if compiled.compiled_patterns.is_empty() {
        return false;
    }
    let mut path_str = path;
    if path_str.ends_with('/') && path_str.len() > 1 {
        path_str = &path_str[..path_str.len() - 1];
    }
    let path_comps: SmallVec<[&str; 24]> = if let Some(stripped) = path_str.strip_prefix('/') {
        stripped.split('/').collect()
    } else {
        path_str.split('/').collect()
    };

    path_comps_match_excludes(&path_comps, compiled)
}

pub fn path_is_prefix_excluded(path: &str, _prefixes: &[String]) -> bool {
    let handle = CompiledExcludeHandle::from_config_cache();
    handle.is_excluded(path)
}

#[inline]
fn path_is_prefix_excluded_fast(path: &str, compiled: &ExcludePrefixes) -> bool {
    let mut path_str = path;
    if path_str.ends_with('/') && path_str.len() > 1 {
        path_str = &path_str[..path_str.len() - 1];
    }

    for (i, prefix) in compiled.prefixes.iter().enumerate() {
        let is_prefix_match =
            path_str == prefix || path_str.starts_with(&compiled.slash_prefixes[i]);
        if is_prefix_match {
            // Only a prefix that is the root itself or an ancestor of it yields
            // to the root. A prefix deeper than a root excludes its subtree.
            let is_protected = compiled
                .explicit_roots
                .iter()
                .enumerate()
                .any(|(j, eroot)| {
                    path_str == eroot
                        || path_str.starts_with(&compiled.explicit_slash_roots[j])
                            && (eroot == prefix || eroot.starts_with(&compiled.slash_prefixes[i]))
                        || (eroot.starts_with(path_str)
                            && eroot.as_bytes().get(path_str.len()) == Some(&b'/'))
                });

            if !is_protected {
                return true;
            }
        }
    }
    false
}

pub fn fd_exclude_args_for_prefixes(prefixes: &[String], roots: &[String]) -> Vec<String> {
    let mut args: Vec<String> = Vec::new();
    let handle = CompiledExcludeHandle::from_config_cache();
    for prefix in prefixes {
        for root in roots {
            let rel: Option<&str> = if root == "/" && prefix.starts_with('/') {
                Some(&prefix[1..])
            } else {
                let root_slash = format!("{}/", root);
                if prefix.starts_with(&root_slash) {
                    Some(&prefix[root.len() + 1..])
                } else {
                    None
                }
            };
            if let Some(r) = rel {
                let full_prefix_path = format!("{}/{}", normalize_path(root), r);
                if !handle.is_excluded(&full_prefix_path) {
                    continue;
                }
                if !r.is_empty() && !args.iter().any(|a| a == r) {
                    args.push(r.to_string());
                }
            }
        }
    }
    args
}

pub fn deduplicate_roots(roots: Vec<String>) -> Vec<String> {
    let normalized: Vec<String> = roots.iter().map(|root| normalize_path(root)).collect();

    let mut result: Vec<String> = Vec::with_capacity(roots.len());
    let mut normalized_added: Vec<&str> = Vec::with_capacity(roots.len());

    'outer: for (i, root) in roots.iter().enumerate() {
        let normalized_root = normalized[i].as_str();

        if normalized_added.contains(&normalized_root) {
            continue;
        }

        for (j, other_root) in normalized.iter().enumerate() {
            if i == j {
                continue;
            }
            if other_root == normalized_root {
                continue;
            }
            let is_child = if other_root == "/" {
                normalized_root.starts_with('/')
            } else {
                normalized_root.starts_with(&format!("{}/", other_root))
            };
            if is_child {
                continue 'outer;
            }
        }

        normalized_added.push(normalized_root);
        result.push(root.clone());
    }
    result
}

/// The `fd` prefilter for literal query terms. `fd` interprets its pattern as
/// regex, so escape it before passing it through. Accent widening is generated
/// only from literal alphanumeric terms and remains a safe regex.
fn fd_search_pattern(query: &[String], ignore_case: bool) -> String {
    let widened = |token: &str| -> Option<String> {
        if !ignore_case {
            return None;
        }
        matching::accent_insensitive_regex(token)
    };
    let literal_prefilter = |token: &str| {
        if ignore_case
            && (matching::has_diacritics(token) || token.chars().any(matching::is_combining_mark))
        {
            // The final matcher folds accents, while arbitrary punctuation
            // prevents safe regex widening. An empty regex lets fd enumerate
            // a superset instead of silently dropping valid candidates.
            String::new()
        } else {
            regex::escape(token)
        }
    };
    match query {
        [] => String::new(),
        [token] => widened(token).unwrap_or_else(|| literal_prefilter(token)),
        tokens => {
            let longest = tokens.iter().max_by_key(|token| token.len()).unwrap();
            widened(longest).unwrap_or_else(|| literal_prefilter(longest))
        }
    }
}

/// Builds the "live, all files" scanner: the whole filesystem, hidden and
/// ignored entries included, and **no** configured exclude patterns or path
/// prefixes. This is intentionally the escape hatch for files outside the
/// warm index; the matcher still applies the user's query.
pub fn build_fd_all_cmd(query: &[String], ignore_case: bool, type_filter: &TypeFilter) -> Command {
    build_fd_all_cmd_impl(query, ignore_case, type_filter, "/", false)
}

/// Builds a live-all scanner rooted at one filesystem. Limiting traversal to
/// that filesystem lets the caller scan mounted disks concurrently without a
/// parent scan walking into and duplicating each child mount.
pub fn build_fd_all_cmd_for_root(
    query: &[String],
    ignore_case: bool,
    type_filter: &TypeFilter,
    root: &str,
) -> Command {
    build_fd_all_cmd_impl(query, ignore_case, type_filter, root, true)
}

fn build_fd_all_cmd_impl(
    query: &[String],
    ignore_case: bool,
    type_filter: &TypeFilter,
    root: &str,
    one_file_system: bool,
) -> Command {
    let mut cmd = Command::new(*FD_BINARY);
    if ignore_case {
        cmd.arg("-i");
    }
    cmd.args(["-H", "--no-ignore", "--full-path", "--print0"]);
    if one_file_system {
        cmd.arg("--one-file-system");
    }
    match type_filter {
        TypeFilter::File => {
            cmd.args(["--type", "f", "--type", "l"]);
        }
        TypeFilter::Dir => {
            cmd.args(["--type", "d", "--type", "l"]);
        }
        TypeFilter::All => {}
    }
    cmd.arg("--");
    cmd.arg(fd_search_pattern(query, ignore_case));
    cmd.arg(root);
    cmd
}

pub fn filter_excluded(paths: Vec<String>) -> Vec<String> {
    let handle = CompiledExcludeHandle::from_config_cache();
    paths
        .into_iter()
        .filter(|p| !handle.is_excluded(p))
        .collect()
}

pub fn filter_excluded_chunk(chunk: Vec<String>) -> Vec<String> {
    let handle = CompiledExcludeHandle::from_config_cache();
    chunk
        .into_iter()
        .filter(|p| !handle.is_excluded(p))
        .collect()
}

pub fn is_excluded_compiled(path: &str) -> bool {
    CompiledExcludeHandle::from_config_cache().is_excluded(path)
}

async fn setup_command(mut cmd: Command) -> Command {
    cmd.stdout(Stdio::piped())
        .stderr(Stdio::null())
        .kill_on_drop(true);
    cmd
}

fn command_status_failed(_program: &std::ffi::OsStr, status: std::process::ExitStatus) -> bool {
    !status.success()
}

#[derive(Debug, Default)]
pub struct CaptureOutput {
    pub lines: Vec<String>,
    pub incomplete: bool,
}

fn command_record_separator(cmd: &Command) -> u8 {
    if cmd
        .as_std()
        .get_args()
        .any(|arg| arg == std::ffi::OsStr::new("--print0"))
    {
        0
    } else {
        b'\n'
    }
}

fn decode_command_record(record: &[u8], nul_delimited: bool) -> String {
    if nul_delimited {
        crate::path_identity::encode_bytes(record)
    } else {
        String::from_utf8_lossy(record).into_owned()
    }
}

pub async fn run_capture_lines_with_status(cmd: Command, timeout_secs: u64) -> CaptureOutput {
    let program = cmd.as_std().get_program().to_owned();
    let separator = command_record_separator(&cmd);
    let nul_delimited = separator == 0;
    let mut child = match setup_command(cmd).await.spawn() {
        Ok(c) => c,
        Err(e) => {
            debug!("Failed to spawn command: {}", e);
            return CaptureOutput {
                lines: vec![],
                incomplete: true,
            };
        }
    };

    let stdout = child.stdout.take().unwrap();
    let mut reader = BufReader::new(stdout);
    let mut line = Vec::new();
    let mut lines = Vec::new();
    let mut read_failed = false;

    let stream_future = async {
        loop {
            line.clear();
            match reader.read_until(separator, &mut line).await {
                Ok(0) => break,
                Ok(_) => {
                    if line.last() == Some(&separator) {
                        line.pop();
                    }
                    if !nul_delimited && line.last() == Some(&b'\r') {
                        line.pop();
                    }
                    if !line.is_empty() {
                        lines.push(decode_command_record(&line, nul_delimited));
                    }
                }
                Err(error) => {
                    warn!("Failed reading command output: {}", error);
                    read_failed = true;
                    break;
                }
            }
        }
    };

    let incomplete =
        match tokio::time::timeout(Duration::from_secs(timeout_secs), stream_future).await {
            Ok(_) => {
                child
                    .wait()
                    .await
                    .map_or(true, |status| command_status_failed(&program, status))
                    || read_failed
            }
            Err(_) => {
                warn!("Command timed out after {}s, killing", timeout_secs);
                let _ = child.kill().await;
                true
            }
        };
    CaptureOutput { lines, incomplete }
}

pub async fn run_capture_lines(cmd: Command, timeout_secs: u64) -> Vec<String> {
    run_capture_lines_with_status(cmd, timeout_secs).await.lines
}

pub async fn stream_capture_lines_with_status(
    cmd: Command,
    timeout_secs: u64,
    chunk_size: usize,
    tx: tokio::sync::mpsc::Sender<Vec<String>>,
) -> bool {
    stream_capture_lines_impl(cmd, timeout_secs, chunk_size, tx, true).await
}

/// Like [`stream_capture_lines_with_status`], but deliberately sends every path
/// the command prints. The live-all backend uses this so configured exclusions
/// cannot hide the file the user is looking for.
pub async fn stream_capture_lines_unfiltered(
    cmd: Command,
    timeout_secs: u64,
    chunk_size: usize,
    tx: tokio::sync::mpsc::Sender<Vec<String>>,
) -> bool {
    stream_capture_lines_impl(cmd, timeout_secs, chunk_size, tx, false).await
}

async fn stream_capture_lines_impl(
    cmd: Command,
    timeout_secs: u64,
    chunk_size: usize,
    tx: tokio::sync::mpsc::Sender<Vec<String>>,
    apply_exclusions: bool,
) -> bool {
    let program = cmd.as_std().get_program().to_owned();
    let separator = command_record_separator(&cmd);
    let nul_delimited = separator == 0;
    let mut child = match setup_command(cmd).await.spawn() {
        Ok(c) => c,
        Err(e) => {
            debug!("Failed to spawn command: {}", e);
            return true;
        }
    };
    let stdout = child.stdout.take().unwrap();
    let mut reader = BufReader::new(stdout);
    let mut line = Vec::new();
    let mut buf: Vec<String> = Vec::with_capacity(chunk_size);
    let mut read_failed = false;
    let stream_future = async {
        loop {
            line.clear();
            match reader.read_until(separator, &mut line).await {
                Ok(0) => break,
                Ok(_) => {
                    if line.last() == Some(&separator) {
                        line.pop();
                    }
                    if !nul_delimited && line.last() == Some(&b'\r') {
                        line.pop();
                    }
                    if !line.is_empty() {
                        buf.push(decode_command_record(&line, nul_delimited));
                        if buf.len() >= chunk_size {
                            let raw = std::mem::replace(&mut buf, Vec::with_capacity(chunk_size));
                            let chunk = if apply_exclusions {
                                filter_excluded_chunk(raw)
                            } else {
                                raw
                            };
                            if tx.send(chunk).await.is_err() {
                                return;
                            }
                        }
                    }
                }
                Err(error) => {
                    warn!("Failed reading command output: {}", error);
                    read_failed = true;
                    break;
                }
            }
        }
        if !buf.is_empty() {
            let raw = std::mem::take(&mut buf);
            let chunk = if apply_exclusions {
                filter_excluded_chunk(raw)
            } else {
                raw
            };
            let _ = tx.send(chunk).await;
        }
    };
    match tokio::time::timeout(Duration::from_secs(timeout_secs), stream_future).await {
        Ok(_) => {
            child
                .wait()
                .await
                .map_or(true, |status| command_status_failed(&program, status))
                || read_failed
        }
        Err(_) => {
            warn!("Command timed out after {}s, killing", timeout_secs);
            let _ = child.kill().await;
            true
        }
    }
}

pub async fn stream_capture_lines(
    cmd: Command,
    timeout_secs: u64,
    chunk_size: usize,
    tx: tokio::sync::mpsc::Sender<Vec<String>>,
) {
    stream_capture_lines_with_status(cmd, timeout_secs, chunk_size, tx).await;
}

const LOCAL_SEARCH_FILESYSTEMS: &str =
    "ext2,ext3,ext4,btrfs,xfs,f2fs,vfat,exfat,ntfs,ntfs3,fuseblk,zfs,bcachefs";

fn build_findmnt_cmd() -> Command {
    let mut cmd = Command::new("findmnt");
    cmd.args(["-rn", "-t", LOCAL_SEARCH_FILESYSTEMS, "-o", "TARGET"]);
    cmd
}

/// Returns one scan root for each searchable local filesystem, retaining
/// nested mount points so every disk can be scanned independently.
pub async fn live_fd_roots() -> Vec<String> {
    let (mounts, encrypted_mounts) = tokio::join!(
        run_capture_lines(build_findmnt_cmd(), 5),
        run_capture_lines(build_gocryptfs_findmnt_cmd(), 5),
    );
    live_fd_roots_from_mounts(mounts.into_iter().chain(encrypted_mounts).collect())
}

fn live_fd_roots_from_mounts(mounts: Vec<String>) -> Vec<String> {
    let mut roots = vec!["/".to_string()];
    for mount in mounts {
        let mount = crate::path_identity::encode_text(&mount);
        if mount.is_empty() {
            continue;
        }
        let normalized = normalize_path(&mount);
        if !roots
            .iter()
            .any(|existing| normalize_path(existing) == normalized)
        {
            roots.push(mount);
        }
    }
    roots
}

fn build_gocryptfs_findmnt_cmd() -> Command {
    let mut cmd = Command::new("findmnt");
    cmd.args(["-rn", "-t", "fuse.gocryptfs", "-o", "TARGET"]);
    cmd
}

pub async fn get_search_roots() -> Vec<String> {
    let config = get_config();
    let excluded_prefixes = &config.exclude_path_prefixes;
    let mut roots = vec![crate::path_identity::encode_os_path(
        &dirs::home_dir().unwrap(),
    )];

    let extra = expand_roots(&config.extra_roots);
    let symlink = expand_roots(&config.follow_symlinks_roots);

    roots.extend(
        extra
            .into_iter()
            .chain(symlink)
            .filter(|r| crate::path_identity::decode_path(r).is_dir())
            .filter(|r| !path_is_prefix_excluded(r, excluded_prefixes)),
    );

    let mounts = run_capture_lines(build_findmnt_cmd(), 5).await;

    let child_mounts: Vec<String> = mounts
        .into_iter()
        .map(|mp| crate::path_identity::encode_text(&mp))
        .filter(|mp| !mp.is_empty() && !path_is_prefix_excluded(mp, excluded_prefixes))
        .filter(|mp| {
            roots
                .iter()
                .any(|root| mp != root && mp.starts_with(&(root.to_owned() + "/")))
        })
        .collect();

    roots.extend(child_mounts);
    deduplicate_roots(roots)
}

pub async fn auto_discover_hdd_roots() {
    let config = get_config();
    let roots = get_search_roots_cached().await;
    let detected_hdd_roots: Vec<String> = roots
        .iter()
        .filter(|r| is_rotational_path(r))
        .map(|r| crate::path_identity::display_path(r))
        .collect();

    let config_hdd_normalized: Vec<String> =
        config.hdd_roots.iter().map(|r| normalize_path(r)).collect();

    if detected_hdd_roots != config_hdd_normalized {
        let mut new_config = config.clone();
        new_config.hdd_roots = detected_hdd_roots;
        update_config(new_config.clone());
        if let Err(e) = save_config(&new_config) {
            warn!("Failed to save config with discovered HDD roots: {}", e);
        }
    }
}

async fn get_second_to_last_boot_time() -> Option<f64> {
    let mut cmd = Command::new("journalctl");
    cmd.args(["--list-boots", "-o", "json"]);
    let lines = run_capture_lines(cmd, 5).await;

    if lines.len() < 2 {
        return None;
    }

    let target_line = &lines[lines.len() - 2];
    if let Ok(entry) = serde_json::from_str::<serde_json::Value>(target_line) {
        if let Some(ts) = entry.get("__REALTIME_TIMESTAMP").and_then(|v| v.as_str()) {
            if let Ok(ts_val) = ts.parse::<f64>() {
                return Some(ts_val / 1_000_000.0);
            }
        }
    }
    None
}

pub async fn compute_newest_changed_within() -> String {
    if let Some(ref override_val) = get_config().fd_changed_within {
        let v = override_val.trim();
        if !v.is_empty() {
            return v.to_string();
        }
    }

    match get_second_to_last_boot_time().await {
        Some(ts) => {
            let now = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_secs_f64();
            format!("{}d", ((now - ts) / 86400.0 + 2.0).max(1.0) as i64)
        }
        None => "7d".to_string(),
    }
}

pub async fn search_newest_files_with_status() -> (Vec<String>, usize, bool) {
    search_recent_entries_with_status(TypeFilter::All).await
}

/// The empty-query candidate stream: entries changed since the freshness
/// window, newest first, restricted to what `type_filter` asks for.
///
/// Two passes catch both halves: `fd --changed-within` uses modification times,
/// the ctime walker finds entries whose inode changed while their timestamps
/// were preserved. Directories are included so a folder created, copied or
/// moved in since the last crawl is part of the recent view.
pub async fn search_recent_entries_with_status(
    type_filter: TypeFilter,
) -> (Vec<String>, usize, bool) {
    let changed_within = get_changed_within_cached().await;
    let roots = get_search_roots_cached().await;

    let config = get_config();
    let hdd_roots_normalized: Vec<String> = config
        .hdd_roots
        .iter()
        .map(|root| crate::path_identity::encode_text(&normalize_path(root)))
        .collect();

    let ssd_roots: Vec<String> = roots
        .into_iter()
        .filter(|r| {
            let normalized = normalize_path(r);
            !hdd_roots_normalized.contains(&normalized)
        })
        .collect();

    let ctime_threshold: Option<i64> = changed_within_to_minutes(&changed_within).map(|m| {
        SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_secs() as i64
            - (m as i64 * 60)
    });

    let symlink_roots: Vec<String> = expand_roots(&config.follow_symlinks_roots)
        .into_iter()
        .map(|r| normalize_path(&r))
        .filter(|r| {
            crate::path_identity::decode_path(r).is_dir()
                && !path_is_prefix_excluded(r, &config.exclude_path_prefixes)
        })
        .collect();

    let cw_symlink = changed_within.clone();
    let symlink_filter = type_filter.clone();
    let symlink_future = async move {
        if symlink_roots.is_empty() {
            return CaptureOutput::default();
        }
        let mut s_cmd = Command::new(*FD_BINARY);
        s_cmd.args(["-H", "--no-ignore", "--print0", "-L"]);
        push_recent_fd_type_args(&mut s_cmd, &symlink_filter);
        s_cmd.args(["--changed-within", &cw_symlink]);
        for pat in get_exclude_patterns() {
            s_cmd.args(["--exclude", &pat]);
        }
        s_cmd.arg("");
        let native_roots: Vec<_> = symlink_roots
            .iter()
            .map(|root| crate::path_identity::decode_path(root))
            .collect();
        s_cmd.args(&native_roots);
        run_capture_lines_with_status(s_cmd, 30).await
    };

    // When the window is parseable, the native statx walker checks both ctime
    // and mtime in one pass, avoiding a duplicate fd traversal over ssd_roots.
    let fd_ssd_future = async {
        if ctime_threshold.is_some() || ssd_roots.is_empty() {
            return CaptureOutput::default();
        }
        let mut fd_cmd = Command::new(*FD_BINARY);
        fd_cmd.args(["-H", "--no-ignore", "--print0"]);
        push_recent_fd_type_args(&mut fd_cmd, &type_filter);
        fd_cmd.args(["--changed-within", &changed_within]);
        for pat in get_exclude_patterns() {
            fd_cmd.args(["--exclude", &pat]);
        }
        fd_cmd.arg("");
        let native_ssd_roots: Vec<_> = ssd_roots
            .iter()
            .map(|root| crate::path_identity::decode_path(root))
            .collect();
        fd_cmd.args(&native_ssd_roots);
        run_capture_lines_with_status(fd_cmd, 60).await
    };

    let ctime_roots = ssd_roots.clone();
    let ctime_filter = type_filter.clone();
    let ctime_future = async move {
        if let Some(threshold) = ctime_threshold {
            let mut r =
                search_recent_by_timestamps(threshold, ctime_roots, ctime_filter, true).await;
            r.sort_unstable();
            r.dedup();
            r
        } else {
            vec![]
        }
    };

    let (fd_output, symlink_output, ctime_results) =
        tokio::join!(fd_ssd_future, symlink_future, ctime_future);
    let incomplete = fd_output.incomplete || symlink_output.incomplete;
    let mut fd_results = fd_output.lines;
    let mut symlink_results = symlink_output.lines;

    fd_results.append(&mut symlink_results);
    fd_results.sort_unstable();
    fd_results.dedup();
    fd_results = filter_excluded(fd_results);
    fd_results.retain(|path| {
        !hdd_roots_normalized
            .iter()
            .any(|root| path == root || path.starts_with(&format!("{root}/")))
    });

    let mut results = Vec::with_capacity(fd_results.len() + ctime_results.len());
    let (mut fi, mut ci) = (
        fd_results.into_iter().peekable(),
        ctime_results.into_iter().peekable(),
    );
    loop {
        match (fi.peek(), ci.peek()) {
            (Some(f), Some(c)) => match f.cmp(c) {
                std::cmp::Ordering::Less => results.push(fi.next().unwrap()),
                std::cmp::Ordering::Greater => results.push(ci.next().unwrap()),
                std::cmp::Ordering::Equal => {
                    results.push(fi.next().unwrap());
                    ci.next();
                }
            },
            (Some(_), None) => results.push(fi.next().unwrap()),
            (None, Some(_)) => results.push(ci.next().unwrap()),
            (None, None) => break,
        }
    }

    let total = results.len();
    (results, total, incomplete)
}

pub async fn search_newest_files() -> (Vec<String>, usize) {
    let (results, total, _) = search_newest_files_with_status().await;
    (results, total)
}

/// `--type` arguments selecting the same kinds [`TypeFilter`] selects. `fd`
/// lists symlinks separately, and a symlink to a directory has to be offered
/// to both filters: only the stat pass knows what it points at.
fn push_recent_fd_type_args(cmd: &mut Command, type_filter: &TypeFilter) {
    match type_filter {
        TypeFilter::File => {
            cmd.args(["--type", "f", "--type", "l"]);
        }
        TypeFilter::Dir => {
            cmd.args(["--type", "d", "--type", "l"]);
        }
        TypeFilter::All => {
            cmd.args(["--type", "f", "--type", "d", "--type", "l"]);
        }
    }
}

pub async fn search_fd_with_status(
    query: &[String],
    limit: usize,
    ignore_case: bool,
    full_path: bool,
    type_filter: &TypeFilter,
    changed_within: Option<&str>,
) -> (Vec<String>, usize, bool) {
    let mut cmd = Command::new(*FD_BINARY);
    if ignore_case {
        cmd.arg("-i");
    }
    cmd.args(["-H", "--no-ignore", "--print0"]);
    if full_path {
        cmd.arg("--full-path");
    }

    match type_filter {
        TypeFilter::File => {
            cmd.args(["--type", "f", "--type", "l"]);
        }
        TypeFilter::Dir => {
            cmd.args(["--type", "d", "--type", "l"]);
        }
        TypeFilter::All => {}
    }

    if let Some(cw) = changed_within {
        cmd.args(["--changed-within", cw]);
    }
    for pat in get_exclude_patterns() {
        cmd.args(["--exclude", &pat]);
    }

    let roots = get_search_roots_cached().await;
    let config = get_config();
    let hdd_roots_normalized: Vec<String> = config
        .hdd_roots
        .iter()
        .map(|root| crate::path_identity::encode_text(&normalize_path(root)))
        .collect();

    let ssd_roots: Vec<String> = roots
        .into_iter()
        .filter(|r| {
            let normalized = normalize_path(r);
            !hdd_roots_normalized.contains(&normalized)
        })
        .collect();

    let search_arg = fd_search_pattern(query, ignore_case);

    cmd.arg("--");
    cmd.arg(&search_arg);
    let native_ssd_roots: Vec<_> = ssd_roots
        .iter()
        .map(|root| crate::path_identity::decode_path(root))
        .collect();
    cmd.args(&native_ssd_roots);

    let symlink_roots: Vec<String> = expand_roots(&config.follow_symlinks_roots)
        .into_iter()
        .map(|r| normalize_path(&r))
        .filter(|r| {
            crate::path_identity::decode_path(r).is_dir()
                && !path_is_prefix_excluded(r, &config.exclude_path_prefixes)
        })
        .collect();

    let cw_owned = changed_within.map(|s| s.to_string());
    let tf_clone = type_filter.clone();
    let search_arg_clone = search_arg.clone();

    let gocryptfs_future = async {
        if changed_within.is_some() && query.iter().any(|token| !token.is_empty()) {
            search_gocryptfs_mounts(
                &search_arg,
                ignore_case,
                full_path,
                type_filter,
                &hdd_roots_normalized,
            )
            .await
        } else {
            CaptureOutput::default()
        }
    };

    let symlink_future = async move {
        if symlink_roots.is_empty() {
            return CaptureOutput::default();
        }
        let mut s_cmd = Command::new(*FD_BINARY);
        if ignore_case {
            s_cmd.arg("-i");
        }
        s_cmd.args(["-H", "--no-ignore", "--print0", "-L"]);
        if full_path {
            s_cmd.arg("--full-path");
        }
        match tf_clone {
            TypeFilter::File => {
                s_cmd.args(["--type", "f", "--type", "l"]);
            }
            TypeFilter::Dir => {
                s_cmd.args(["--type", "d", "--type", "l"]);
            }
            TypeFilter::All => {}
        }
        if let Some(ref cw) = cw_owned {
            s_cmd.args(["--changed-within", cw.as_str()]);
        }
        for pat in get_exclude_patterns() {
            s_cmd.args(["--exclude", &pat]);
        }
        s_cmd.arg("--");
        s_cmd.arg(&search_arg_clone);
        let native_roots: Vec<_> = symlink_roots
            .iter()
            .map(|root| crate::path_identity::decode_path(root))
            .collect();
        s_cmd.args(&native_roots);
        run_capture_lines_with_status(s_cmd, 30).await
    };

    let (output, symlink_output, gocryptfs_output) = tokio::join!(
        run_capture_lines_with_status(cmd, 30),
        symlink_future,
        gocryptfs_future
    );
    let incomplete = output.incomplete || symlink_output.incomplete || gocryptfs_output.incomplete;
    let mut results = output.lines;
    results.extend(symlink_output.lines);
    results.extend(gocryptfs_output.lines);
    results.sort_unstable();
    results.dedup();
    results = filter_excluded(results);
    results.retain(|path| {
        !hdd_roots_normalized
            .iter()
            .any(|root| path == root || path.starts_with(&format!("{root}/")))
    });
    let total = results.len();
    let truncated = total > limit;
    results.truncate(limit);
    (results, total, incomplete || truncated)
}

async fn search_gocryptfs_mounts(
    search_arg: &str,
    ignore_case: bool,
    full_path: bool,
    type_filter: &TypeFilter,
    _hdd_roots: &[String],
) -> CaptureOutput {
    let roots: Vec<String> = run_capture_lines(build_gocryptfs_findmnt_cmd(), 5)
        .await
        .into_iter()
        .filter(|root| {
            Path::new(root).is_dir() && !path_is_prefix_excluded(root, &get_exclude_path_prefixes())
        })
        .collect();
    if roots.is_empty() {
        return CaptureOutput::default();
    }

    run_capture_lines_with_status(
        build_gocryptfs_fd_cmd(
            search_arg,
            ignore_case,
            full_path,
            type_filter,
            _hdd_roots,
            &roots,
        ),
        30,
    )
    .await
}

fn build_gocryptfs_fd_cmd(
    search_arg: &str,
    ignore_case: bool,
    full_path: bool,
    type_filter: &TypeFilter,
    _hdd_roots: &[String],
    roots: &[String],
) -> Command {
    let mut cmd = Command::new(*FD_BINARY);
    if ignore_case {
        cmd.arg("-i");
    }
    cmd.args(["-H", "--no-ignore", "--print0"]);
    if full_path {
        cmd.arg("--full-path");
    }
    match type_filter {
        TypeFilter::File => {
            cmd.args(["--type", "f", "--type", "l"]);
        }
        TypeFilter::Dir => {
            cmd.args(["--type", "d", "--type", "l"]);
        }
        TypeFilter::All => {}
    }
    for pattern in get_exclude_patterns() {
        cmd.args(["--exclude", &pattern]);
    }
    cmd.arg("--");
    cmd.arg(search_arg);
    cmd.args(roots);
    cmd
}

pub async fn search_fd(
    query: &[String],
    limit: usize,
    ignore_case: bool,
    full_path: bool,
    type_filter: &TypeFilter,
    changed_within: Option<&str>,
) -> (Vec<String>, usize) {
    let (results, total, _) = search_fd_with_status(
        query,
        limit,
        ignore_case,
        full_path,
        type_filter,
        changed_within,
    )
    .await;
    (results, total)
}

/// Number of CPU threads content search may use: three quarters of the machine's cores.
///
/// `rga` fans out across files (and spawns `rga-preproc` per document), so leaving it to
/// saturate every core starves the GUI and the rest of the desktop.
pub fn content_search_threads() -> usize {
    let cores = std::thread::available_parallelism()
        .map(|n| n.get())
        .unwrap_or(1);
    content_search_threads_for(cores)
}

pub fn content_search_threads_for(cores: usize) -> usize {
    ((cores * 3) / 4).max(1)
}

const CONTENT_SEARCH_CHUNK: usize = 500;

/// Builds one `rga` invocation for `paths`, capped to `threads` worker threads.
fn build_rga_content_cmd(
    pattern: &str,
    ignore_case: bool,
    threads: usize,
) -> std::process::Command {
    let mut cmd = std::process::Command::new("rga");
    cmd.args(["-l", "--null", "--no-messages", "-j"])
        .arg(threads.to_string());
    if ignore_case {
        cmd.arg("-i");
    }
    cmd.arg("--").arg(pattern);
    cmd
}

/// How often an in-flight `rga` is checked for cancellation.
const RGA_CANCEL_POLL: Duration = Duration::from_millis(40);

fn run_rga_chunk(
    pattern: &str,
    ignore_case: bool,
    threads: usize,
    chunk: &[&str],
    cancelled: &AtomicBool,
) -> (Vec<String>, Option<String>) {
    use std::io::Read;

    let mut cmd = build_rga_content_cmd(pattern, ignore_case, threads);
    let native_paths: Vec<_> = chunk
        .iter()
        .map(|path| crate::path_identity::decode_path(path))
        .collect();
    cmd.args(&native_paths)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());

    let Ok((mut child, pgid)) = crate::process::spawn_in_own_group(&mut cmd) else {
        return (
            Vec::new(),
            Some(
                "Content search helper rga could not be started; results may be incomplete."
                    .to_string(),
            ),
        );
    };

    // Drain stdout on a helper thread so the child cannot block on a full pipe while we
    // watch it for cancellation.
    let reader = child.stdout.take().map(|mut stdout| {
        std::thread::spawn(move || {
            let mut buffer = Vec::new();
            let _ = stdout.read_to_end(&mut buffer);
            buffer
        })
    });

    // Aborted searches must not keep `rga` (and its per-file `rga-preproc` adapters) alive,
    // otherwise rapid typing leaves a growing pile of helper processes burning CPU.
    let status = crate::process::wait_or_cancel(&mut child, pgid, cancelled, RGA_CANCEL_POLL);

    // rga leaves `rga-preproc` adapters behind when it is done or killed; clean the whole
    // group up so they never accumulate.
    crate::process::kill_process_group(pgid);
    let _ = child.wait();

    let stdout = reader
        .and_then(|handle| handle.join().ok())
        .unwrap_or_default();
    if cancelled.load(Ordering::Relaxed) {
        return (Vec::new(), None);
    }
    let matches = stdout
        .split(|byte| *byte == 0)
        .filter(|path| !path.is_empty())
        .map(crate::path_identity::encode_bytes)
        .collect();
    let warning = match status {
        Some(status) if status.success() || status.code() == Some(1) => None,
        Some(status) => Some(format!(
            "Content search helper rga exited with {}; results may be incomplete.",
            status
                .code()
                .map_or_else(|| "a signal".to_string(), |code| code.to_string())
        )),
        None => Some(
            "Content search helper rga could not be waited for; results may be incomplete."
                .to_string(),
        ),
    };
    (matches, warning)
}

pub struct ContentSearchResult {
    pub matches: Vec<String>,
    pub warning: Option<String>,
}

pub fn search_content(
    paths: Vec<&str>,
    pattern: &str,
    ignore_case: bool,
    cancelled: &AtomicBool,
) -> ContentSearchResult {
    if paths.is_empty() || pattern.is_empty() {
        return ContentSearchResult {
            matches: vec![],
            warning: None,
        };
    }

    use rayon::prelude::*;

    let threads = content_search_threads();
    let pool = rayon::ThreadPoolBuilder::new()
        .num_threads(threads)
        .thread_name(|i| format!("content-search-{i}"))
        .build();

    // Chunks run concurrently on the pool, so each `rga` gets only its share of the budget:
    // the product stays within `threads` and never saturates the machine.
    let chunks = paths.len().div_ceil(CONTENT_SEARCH_CHUNK);
    let threads_per_chunk = (threads / chunks.max(1)).max(1);

    let search = || {
        paths
            .par_chunks(CONTENT_SEARCH_CHUNK)
            .filter_map(|chunk| {
                if cancelled.load(Ordering::Relaxed) {
                    return None;
                }
                Some(run_rga_chunk(
                    pattern,
                    ignore_case,
                    threads_per_chunk,
                    chunk,
                    cancelled,
                ))
            })
            .collect::<Vec<_>>()
    };

    let chunks = match pool {
        Ok(pool) => pool.install(search),
        Err(error) => {
            warn!("Failed to build content-search thread pool: {}", error);
            search()
        }
    };
    let mut matching = HashSet::new();
    let mut warnings = Vec::new();
    for (paths, warning) in chunks {
        matching.extend(paths);
        if let Some(warning) = warning {
            warnings.push(warning);
        }
    }

    ContentSearchResult {
        matches: paths
            .into_iter()
            .filter(|p| matching.contains(*p))
            .map(|p| p.to_string())
            .collect(),
        warning: (!warnings.is_empty()).then(|| warnings.join(" ")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tempfile::tempdir;

    #[test]
    fn test_is_rotational_path_empty_nonexistent() {
        assert!(!is_rotational_path("/tmp/__this_is_not_existent__"));
    }

    #[test]
    fn normalize_path_preserves_whitespace_in_path_components() {
        assert_eq!(
            normalize_path("/tmp/root with space "),
            "/tmp/root with space "
        );
        assert_eq!(
            normalize_path("/tmp/root with space/"),
            "/tmp/root with space"
        );
    }

    #[cfg(unix)]
    #[test]
    fn expand_roots_follows_symlink_for_recursive_glob() {
        use std::os::unix::fs::symlink;

        let tree = tempdir().unwrap();
        let library = tree.path().join("library");
        let prefix = library.join("genre").join("game").join("pfx");
        std::fs::create_dir_all(&prefix).unwrap();
        let games_link = tree.path().join("Games");
        symlink(&library, &games_link).unwrap();

        let pattern = games_link.join("**/pfx").to_string_lossy().into_owned();
        assert_eq!(
            expand_roots(&[pattern]),
            vec![games_link.join("genre/game/pfx").to_string_lossy()]
        );
    }

    #[cfg(unix)]
    #[test]
    fn deduplicate_roots_preserves_distinct_symlink_alias() {
        use std::os::unix::fs::symlink;

        let tree = tempdir().unwrap();
        let real_root = tree.path().join("real");
        std::fs::create_dir(&real_root).unwrap();
        let alias_root = tree.path().join("alias");
        symlink(&real_root, &alias_root).unwrap();
        let roots = vec![
            real_root.to_string_lossy().into_owned(),
            alias_root.to_string_lossy().into_owned(),
        ];

        assert_eq!(deduplicate_roots(roots.clone()), roots);
    }

    #[test]
    fn check_protection_uses_deepest_explicit_root() {
        let compiled = ExcludePrefixes {
            prefixes: Vec::new(),
            slash_prefixes: Vec::new(),
            explicit_roots: vec!["/mnt/data".into(), "/mnt/data/games".into()],
            explicit_slash_roots: vec!["/mnt/data/".into(), "/mnt/data/games/".into()],
        };

        match check_protection("/mnt/data/games/title/file", &compiled) {
            Some(ProtectionKind::InsideExplicitRoot(root)) => {
                assert_eq!(root, "/mnt/data/games");
            }
            _ => panic!("path should be owned by the deepest explicit root"),
        }
    }

    /// The `fd` prefilter keeps tokens literal, widens them to their accented
    /// spellings only when the search ignores case, and uses the longest token
    /// of a multi-token query.
    #[test]
    fn fd_pattern_is_literal_and_folds_accents_when_case_insensitive() {
        let pattern = |tokens: &[&str], ignore_case| {
            let tokens: Vec<String> = tokens.iter().map(|token| token.to_string()).collect();
            fd_search_pattern(&tokens, ignore_case)
        };

        // Regex syntax from a user token is escaped before it reaches fd.
        for token in ["a.+b", "[xy"] {
            assert_eq!(pattern(&[token], true), regex::escape(token));
        }
        let tied = pattern(&["a+b", "[xy"], true);
        assert!(regex::Regex::new(&tied)
            .unwrap()
            .is_match("/tmp/a+b-and-[xy.txt"));

        let cases: &[(&str, &[&str], &[&str])] = &[
            (
                "nandu",
                &["Ñandú.txt", "nandu.txt", "NANDÚ.TXT"],
                &["nand.txt", "nando.txt"],
            ),
            ("cancion", &["Canción.mp3", "cancion.mp3"], &["cancel.mp3"]),
        ];
        for &(token, hits, misses) in cases {
            let regex = regex::RegexBuilder::new(&pattern(&[token], true))
                .case_insensitive(true)
                .build()
                .unwrap();
            for text in hits {
                assert!(regex.is_match(text), "{token:?} must prefilter {text:?}");
            }
            for text in misses {
                assert!(
                    !regex.is_match(text),
                    "{token:?} must not prefilter {text:?}"
                );
            }
            // A case-sensitive search stays literal: those very bytes were asked for.
            assert_eq!(pattern(&[token], false), regex::escape(token));
        }
        let literal = regex::Regex::new(&pattern(&["needle[abc]"], true)).unwrap();
        assert!(literal.is_match("/tmp/needle[abc].html"));
        assert!(!literal.is_match("/tmp/needlea.html"));
    }

    #[test]
    fn wildcard_question_mark_matches_one_unicode_character() {
        assert!(wildcard_match("?.txt", "ñ.txt", false));
        assert!(wildcard_match("文?.txt", "文件.txt", false));
        assert!(!wildcard_match("?.txt", "ab.txt", false));
        assert!(!wildcard_match("?", "/", false));
    }

    #[tokio::test]
    async fn capture_lines_continues_after_invalid_utf8_and_preserves_spaces() {
        let mut cmd = Command::new("printf");
        cmd.arg("\\377bad\\n  valid path  \\n");

        assert_eq!(
            run_capture_lines(cmd, 5).await,
            vec!["\u{fffd}bad".to_string(), "  valid path  ".to_string()]
        );
    }

    #[tokio::test]
    async fn nul_delimited_paths_preserve_newlines_carriage_returns_spaces_and_bytes() {
        let mut cmd = Command::new("sh");
        cmd.args([
            "-c",
            "printf '/tmp/line\\nbreak\\0/tmp/carriage\\r\\0/tmp/trailing \\0/tmp/same-\\377\\0/tmp/same-\\376\\0'",
            "--print0",
        ]);
        let result = run_capture_lines_with_status(cmd, 5).await;
        assert!(!result.incomplete);
        assert_eq!(
            result.lines,
            vec![
                "/tmp/line\nbreak".to_string(),
                "/tmp/carriage\r".to_string(),
                "/tmp/trailing ".to_string(),
                crate::path_identity::encode_bytes(b"/tmp/same-\xff"),
                crate::path_identity::encode_bytes(b"/tmp/same-\xfe"),
            ]
        );
        assert_ne!(result.lines[3], result.lines[4]);
        assert_eq!(
            crate::path_identity::display_path(&result.lines[3]),
            crate::path_identity::display_path(&result.lines[4])
        );
    }

    #[tokio::test]
    async fn capture_timeout_is_reported() {
        let mut cmd = Command::new("sh");
        cmd.args(["-c", "while :; do :; done"]);

        let output = run_capture_lines_with_status(cmd, 0).await;
        assert!(output.incomplete);
    }

    #[test]
    fn external_search_commands_terminate_options() {
        let findmnt = build_findmnt_cmd();
        let findmnt_args: Vec<_> = findmnt.as_std().get_args().collect();
        assert!(findmnt_args.iter().any(|arg| *arg == "-t"));
        assert!(findmnt_args
            .iter()
            .any(|arg| *arg == LOCAL_SEARCH_FILESYSTEMS));
    }

    #[test]
    fn live_all_fd_ignores_every_exclusion_and_scans_the_whole_filesystem() {
        let cmd = build_fd_all_cmd(&["strange".to_string()], false, &TypeFilter::File);
        let args: Vec<_> = cmd
            .as_std()
            .get_args()
            .map(|arg| arg.to_string_lossy().into_owned())
            .collect();

        assert!(args.iter().any(|arg| arg == "-H"));
        assert!(args.iter().any(|arg| arg == "--no-ignore"));
        assert!(args.iter().any(|arg| arg == "--full-path"));
        assert!(args.iter().any(|arg| arg == "--print0"));
        assert!(!args.iter().any(|arg| arg == "--one-file-system"));
        assert!(!args.iter().any(|arg| arg == "--max-results"));
        assert!(!args.iter().any(|arg| arg == "--exclude"));
        assert!(!args.iter().any(|arg| arg == "--changed-within"));
        assert_eq!(args.last().map(String::as_str), Some("/"));
    }

    #[test]
    fn live_fd_roots_keep_nested_mounts_and_deduplicate_slash_variants() {
        assert_eq!(
            live_fd_roots_from_mounts(vec![
                "/".to_string(),
                "/mnt/media".to_string(),
                "/mnt/media/".to_string(),
                "/mnt/media/archive".to_string(),
            ]),
            vec![
                "/".to_string(),
                "/mnt/media".to_string(),
                "/mnt/media/archive".to_string(),
            ]
        );
    }

    #[test]
    fn live_fd_command_uses_the_requested_mount_as_its_root() {
        let cmd = build_fd_all_cmd_for_root(
            &["needle".to_string()],
            true,
            &TypeFilter::All,
            "/run/media/user/slow disk",
        );
        let args: Vec<_> = cmd
            .as_std()
            .get_args()
            .map(|arg| arg.to_string_lossy().into_owned())
            .collect();

        assert!(args.iter().any(|arg| arg == "--one-file-system"));
        assert_eq!(
            args.last().map(String::as_str),
            Some("/run/media/user/slow disk")
        );
    }

    #[test]
    fn gocryptfs_fallback_search_is_not_limited_by_freshness() {
        let cmd = build_gocryptfs_fd_cmd(
            "example",
            false,
            true,
            &TypeFilter::File,
            &[],
            &["/home/user/Vaults/example".to_string()],
        );
        let args: Vec<_> = cmd.as_std().get_args().collect();

        assert!(args.iter().any(|arg| *arg == "--full-path"));
        assert!(args.iter().any(|arg| *arg == "--type"));
        assert!(!args.iter().any(|arg| *arg == "--changed-within"));
        assert!(args.iter().any(|arg| *arg == "/home/user/Vaults/example"));
    }

    #[test]
    fn query_history_is_newest_first_unique_and_bounded() {
        let mut history = Vec::new();
        for index in 0..25 {
            push_query_history(&mut history, &format!("query {index}"));
        }

        assert_eq!(history.len(), 20);
        assert_eq!(history.first().map(String::as_str), Some("query 24"));
        assert_eq!(history.last().map(String::as_str), Some("query 5"));

        push_query_history(&mut history, "  query 10  ");
        assert_eq!(history.len(), 20);
        assert_eq!(history.first().map(String::as_str), Some("query 10"));
        assert_eq!(
            history.iter().filter(|query| *query == "query 10").count(),
            1
        );

        push_query_history(&mut history, "   ");
        assert_eq!(history.len(), 20);
    }

    #[test]
    fn loaded_query_history_is_normalized() {
        let queries: Vec<String> = (0..25).map(|index| format!("query {index}")).collect();
        let json = serde_json::json!({
            "extra_roots": [],
            "exclude_patterns": [],
            "query_history": queries,
        })
        .to_string();

        let config = load_config_from_str(&json).unwrap();
        assert_eq!(config.query_history.len(), 20);
        assert_eq!(
            config.query_history.first().map(String::as_str),
            Some("query 0")
        );
        assert_eq!(
            config.query_history.last().map(String::as_str),
            Some("query 19")
        );
    }

    #[test]
    fn content_search_is_limited_to_three_quarters_of_the_cores() {
        assert_eq!(content_search_threads_for(16), 12);
        assert_eq!(content_search_threads_for(8), 6);
        assert_eq!(content_search_threads_for(4), 3);
        // Never zero, even on single-core machines.
        assert_eq!(content_search_threads_for(1), 1);
        assert_eq!(content_search_threads_for(0), 1);
    }

    #[test]
    fn content_search_command_caps_rga_threads() {
        let cmd = build_rga_content_cmd("TODO", true, 6);
        let args: Vec<String> = cmd
            .get_args()
            .map(|arg| arg.to_string_lossy().into_owned())
            .collect();

        let threads_index = args.iter().position(|arg| arg == "-j").unwrap();
        assert_eq!(args[threads_index + 1], "6");
        assert!(args.contains(&"-i".to_string()));
        assert!(args.contains(&"TODO".to_string()));
    }

    /// Files written before the move still carry the history; it is read once
    /// and then kept in the cache.
    #[test]
    fn host_config_overrides_only_machine_specific_fields() {
        let mut config = Config {
            extra_roots: vec!["/shared".to_string()],
            pdf_text_roots: vec!["/legacy/books".to_string()],
            hdd_roots: vec!["/legacy".to_string()],
            hdd_index_path: Some("/legacy/index".to_string()),
            query_history: vec!["legacy".to_string()],
            ..Config::default()
        };

        HostConfig {
            hdd_roots: Some(vec!["/mnt/disk".to_string()]),
            hdd_index_path: Some("/mnt/ssd/index".to_string()),
            query_history: Some(vec!["old".to_string(), "new".to_string()]),
            pdf_text_roots: Some(vec!["/mnt/disk/books".to_string()]),
        }
        .apply_to(&mut config);

        assert_eq!(config.extra_roots, vec!["/shared"]);
        assert_eq!(config.pdf_text_roots, vec!["/mnt/disk/books"]);
        assert_eq!(config.hdd_roots, vec!["/mnt/disk"]);
        assert_eq!(config.hdd_index_path.as_deref(), Some("/mnt/ssd/index"));
        assert_eq!(config.query_history, vec!["old", "new"]);
    }

    #[test]
    fn query_history_lives_in_the_cache_not_the_config() {
        let history = query_history_path();
        assert_eq!(
            history.file_name().and_then(|name| name.to_str()),
            Some("query_history.json")
        );
        assert_eq!(
            history.parent().and_then(|dir| dir.file_name()),
            Some(std::ffi::OsStr::new("everything-search"))
        );
        let cache_dir = dirs::cache_dir().unwrap();
        assert!(
            history.starts_with(&cache_dir),
            "{history:?} is not in {cache_dir:?}"
        );
        assert!(!history.starts_with(config_dir()));
    }

    #[test]
    fn query_history_file_is_read_and_normalized() {
        let tree = tempdir().unwrap();
        let path = tree
            .path()
            .join("everything-search")
            .join("query_history.json");
        let mut stored: Vec<String> = (0..25).map(|index| format!("query {index}")).collect();
        stored.insert(5, "query 1".to_string());
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        std::fs::write(&path, serde_json::to_string(&stored).unwrap()).unwrap();

        let history = query_history_from_file(&path, vec!["legacy".to_string()]);

        assert_eq!(history.len(), 20);
        assert_eq!(history.first().map(String::as_str), Some("query 0"));
        assert!(!history.iter().any(|query| query == "legacy"));
        assert_eq!(
            history
                .iter()
                .filter(|query| query.as_str() == "query 1")
                .count(),
            1
        );
    }

    #[test]
    fn legacy_query_history_moves_into_the_cache_once() {
        let tree = tempdir().unwrap();
        let path = tree
            .path()
            .join("everything-search")
            .join("query_history.json");
        assert!(!path.exists());

        // The config kept the list newest first; the move preserves that order.
        let history =
            query_history_from_file(&path, vec!["newer".to_string(), "older".to_string()]);

        assert_eq!(history, vec!["newer", "older"]);
        assert!(
            path.exists(),
            "the legacy history was not moved into the cache"
        );
        assert_eq!(
            query_history_from_file(&path, Vec::new()),
            vec!["newer", "older"]
        );

        // A second start keeps the cache copy, whatever a stale config says.
        assert_eq!(
            query_history_from_file(&path, vec!["stale".to_string()]),
            vec!["newer", "older"]
        );
    }

    #[test]
    fn shared_config_json_omits_host_specific_fields() {
        let config = Config {
            hdd_roots: vec!["/mnt/disk".to_string()],
            hdd_index_path: Some("/mnt/ssd/index".to_string()),
            pdf_text_roots: vec!["/mnt/disk/books".to_string()],
            query_history: vec!["query".to_string()],
            ..Config::default()
        };

        let shared: serde_json::Value =
            serde_json::from_str(&shared_config_json(&config).unwrap()).unwrap();
        assert!(shared.get("extra_roots").is_some());
        assert!(shared.get("hdd_roots").is_none());
        assert!(shared.get("hdd_index_path").is_none());
        assert!(shared.get("pdf_text_roots").is_none());
        assert!(shared.get("query_history").is_none());

        let host = serde_json::to_value(HostConfig::from_config(&config)).unwrap();
        assert_eq!(host["hdd_roots"], serde_json::json!(["/mnt/disk"]));
        assert_eq!(host["hdd_index_path"], serde_json::json!("/mnt/ssd/index"));
        assert_eq!(
            host["pdf_text_roots"],
            serde_json::json!(["/mnt/disk/books"])
        );
        // The history lives in the cache; only older host files still carry it.
        assert!(host.get("query_history").is_none());
    }

    #[test]
    fn shared_config_save_drops_host_specific_keys_of_older_builds() {
        let existing = r#"
        {
          "hdd_roots": ["/legacy/disk"],
          "hdd_index_path": "/legacy/index",
          "pdf_text_roots": ["/legacy/books"],
          "query_history": ["legacy"],
          "a_setting_from_a_newer_build": true
        }
        "#;
        let mapped = serde_json::json!({ "extra_roots": ["/current"] });

        let merged =
            without_shared_config_excluded_keys(merge_shared_config(Some(existing), mapped));

        assert!(merged.get("hdd_roots").is_none());
        assert!(merged.get("hdd_index_path").is_none());
        assert!(merged.get("pdf_text_roots").is_none());
        assert!(merged.get("query_history").is_none());
        assert_eq!(
            merged["a_setting_from_a_newer_build"],
            serde_json::json!(true)
        );
    }

    #[test]
    fn shared_config_save_keeps_keys_from_newer_builds() {
        let existing = r#"
        {
          "extra_roots": ["/stale"],
          "a_setting_from_a_newer_build": {"nested": true},
          "another_one": 7
        }
        "#;
        let mapped = serde_json::json!({ "extra_roots": ["/current"] });

        let merged = merge_shared_config(Some(existing), mapped);

        assert_eq!(merged["extra_roots"], serde_json::json!(["/current"]));
        assert_eq!(
            merged["a_setting_from_a_newer_build"],
            serde_json::json!({"nested": true})
        );
        assert_eq!(merged["another_one"], serde_json::json!(7));
    }

    #[test]
    fn shared_config_save_tolerates_a_missing_or_broken_file() {
        let mapped = serde_json::json!({ "extra_roots": ["/current"] });

        assert_eq!(
            merge_shared_config(None, mapped.clone()),
            serde_json::json!({ "extra_roots": ["/current"] })
        );
        assert_eq!(
            merge_shared_config(Some("not json"), mapped.clone()),
            serde_json::json!({ "extra_roots": ["/current"] })
        );
    }

    #[test]
    fn shared_config_revision_reads_a_number_and_treats_the_rest_as_newer() {
        assert_eq!(shared_data_revision(&serde_json::json!({})), 0);
        assert_eq!(
            shared_data_revision(&serde_json::json!({ "data_revision": 3 })),
            3
        );
        for broken in [
            serde_json::json!({ "data_revision": "one" }),
            serde_json::json!({ "data_revision": -1 }),
            serde_json::json!({ "data_revision": 1.5 }),
        ] {
            assert_eq!(shared_data_revision(&broken), u64::MAX);
        }
    }

    #[test]
    fn shared_config_save_stamps_the_revision_it_writes() {
        let existing = r#"{
          "extra_roots": ["/stale"],
          "a_setting_from_a_newer_build": 7
        }"#;

        let merged = merged_shared_config(
            Some(existing),
            serde_json::json!({ "extra_roots": ["/current"] }),
        )
        .expect("an older file is writable");

        assert_eq!(merged["extra_roots"], serde_json::json!(["/current"]));
        assert_eq!(merged["a_setting_from_a_newer_build"], serde_json::json!(7));
        assert_eq!(merged["data_revision"], serde_json::json!(2));
    }

    #[test]
    fn shared_config_save_preserves_malformed_json() {
        assert!(
            merged_shared_config(
                Some("{not valid json"),
                serde_json::json!({ "extra_roots": ["/current"] })
            )
            .is_none()
        );
    }

    #[test]
    fn shared_config_save_refuses_a_newer_revision() {
        for newer in [
            r#"{ "data_revision": 3 }"#,
            r#"{ "data_revision": "one" }"#,
            r#"{ "data_revision": null }"#,
        ] {
            assert!(
                merged_shared_config(
                    Some(newer),
                    serde_json::json!({ "extra_roots": ["/current"] })
                )
                .is_none(),
                "{newer} must not be rewritten"
            );
        }
    }

    #[test]
    fn test_config_serialization_roundtrip() {
        let cfg = Config {
            extra_roots: vec!["/mnt/data".to_string(), "/run/media".to_string()],
            exclude_patterns: vec!["*.tmp".to_string(), "**/node_modules".to_string()],
            hdd_roots: vec!["/mnt/media-drive".to_string()],
            follow_symlinks_roots: vec!["/home/testuser/Games".to_string()],
            pdf_text_roots: vec!["/mnt/media-drive/Books".to_string()],
            query_history: vec!["type:f report".to_string()],
            ..Config::default()
        };
        let json = serde_json::to_string(&cfg).unwrap();
        let loaded = load_config_from_str(&json).unwrap();
        assert_eq!(loaded.extra_roots, cfg.extra_roots);
        assert_eq!(loaded.exclude_patterns, cfg.exclude_patterns);
        assert_eq!(loaded.hdd_roots, cfg.hdd_roots);
        assert_eq!(loaded.follow_symlinks_roots, cfg.follow_symlinks_roots);
        assert_eq!(loaded.pdf_text_roots, cfg.pdf_text_roots);
        assert_eq!(loaded.query_history, cfg.query_history);
        assert_eq!(
            loaded.deprioritized_folder_names,
            cfg.deprioritized_folder_names
        );
        assert_eq!(
            loaded.excluded_editor_extensions,
            cfg.excluded_editor_extensions
        );
    }

    #[test]
    fn test_path_matches_excludes_glob_wildcard() {
        let patterns = vec!["*.log".to_string()];
        assert!(path_matches_excludes("/home/user/app.log", &patterns));
        assert!(!path_matches_excludes("/home/user/app.log.txt", &patterns));
    }

    #[test]
    fn default_exclusions_skip_cache_build_and_target_trees() {
        let patterns = Config::default().exclude_patterns;
        let handle = CompiledExcludeHandle::from_patterns(&patterns, &[]);
        let cases: &[(&str, bool, &str)] = &[
            (
                "/home/user/.cache/tool/index.db",
                true,
                "exact .cache dir is excluded",
            ),
            (
                "/home/user/Repos/project/Cache/tool/index.db",
                true,
                "exact Cache dir is excluded",
            ),
            (
                "/home/user/Repos/project/build/debug",
                true,
                "exact build dir is excluded",
            ),
            (
                "/home/user/Repos/project/target/debug",
                true,
                "exact target dir is excluded",
            ),
            (
                "/home/user/Games/pfx/drive_c/windows/system32/ntdll.dll",
                true,
                "Windows dir inside Wine prefix is excluded",
            ),
            (
                "/home/user/Games/pfx/dosdevices/c:",
                true,
                "Wine dosdevices dir is excluded",
            ),
            (
                "/home/user/Repos/github.com/actions-bot-builder/dotfiles/libs/design-tokens",
                false,
                "parent dir containing build as substring must not be excluded",
            ),
            (
                "/home/user/Repos/github.com/actions-bot-builder/dotfiles/libs/design-tokens/tokens.json",
                false,
                "file under actions-bot-builder must not be excluded",
            ),
            (
                "/home/user/Repos/project/scripts/app_build.py",
                false,
                "file with build substring must not be excluded",
            ),
            (
                "/home/user/Repos/project/builder/main.rs",
                false,
                "dir with build substring must not be excluded",
            ),
            (
                "/home/user/Repos/project/cmake-build-debug/CMakeCache.txt",
                false,
                "hyphenated build dir and Cache filename must not be excluded",
            ),
            (
                "/home/user/Repos/project/src/lru_cache.h",
                false,
                "file with cache substring must not be excluded",
            ),
            (
                "/home/user/Repos/project/src/CacheManager.cpp",
                false,
                "file with Cache substring must not be excluded",
            ),
            (
                "/home/user/Repos/project/src/symlink_target.rs",
                false,
                "file with target substring must not be excluded",
            ),
            (
                "/home/user/Repos/project/retarget/notes.md",
                false,
                "dir with target substring must not be excluded",
            ),
            (
                "/home/user/Repos/project/src/main.rs",
                false,
                "ordinary source file must not be excluded",
            ),
        ];

        for &(path, expected_excluded, reason) in cases {
            assert_eq!(
                path_matches_excludes(path, &patterns),
                expected_excluded,
                "{reason}: {path}"
            );
            assert_eq!(
                handle.is_excluded(path),
                expected_excluded,
                "CompiledExcludeHandle ({reason}): {path}"
            );
        }
    }

    #[test]
    fn legacy_shared_config_migration_table() {
        let cases: &[(&str, serde_json::Value, &[&str], bool, &[&str])] = &[
            (
                "revision 1 with both exact and legacy patterns deduplicates",
                serde_json::json!(1),
                &[
                    "**/proc/",
                    ".cache",
                    "build",
                    "*build*",
                    "target",
                    "*target*",
                    "*cache*",
                    "*Cache*",
                ],
                true,
                &["**/proc/", ".cache", "build", "target", "Cache"],
            ),
            (
                "missing revision upgrades standalone legacy wildcards in place",
                serde_json::Value::Null,
                &["*cache*", "*Cache*", "*build*", "*target*", "node_modules"],
                true,
                &[".cache", "Cache", "build", "target", "node_modules"],
            ),
            (
                "legacy wildcard before exact pattern avoids duplicate",
                serde_json::json!(1),
                &["*build*", "build", "*Cache*", "*Cache*"],
                true,
                &["build", "Cache"],
            ),
            (
                "current revision preserves explicit user wildcards",
                serde_json::json!(SHARED_DATA_REVISION),
                &["*build*", "*target*"],
                false,
                &["*build*", "*target*"],
            ),
            (
                "future revision preserves explicit user wildcards",
                serde_json::json!(SHARED_DATA_REVISION + 1),
                &["*build*", "*cache*"],
                false,
                &["*build*", "*cache*"],
            ),
            (
                "non-numeric revision is treated as newer and untouched",
                serde_json::json!("future"),
                &["*build*"],
                false,
                &["*build*"],
            ),
        ];

        for &(name, ref revision, input, expected_migrated, expected) in cases {
            let mut obj = serde_json::json!({
                "extra_roots": [],
                "exclude_patterns": input,
            });
            if !revision.is_null() {
                obj["data_revision"] = revision.clone();
            }
            let (config, migrated) = read_shared_config_str(&obj.to_string()).unwrap();
            assert_eq!(migrated, expected_migrated, "{name}");
            assert_eq!(config.exclude_patterns, expected, "{name}");
        }
    }

    #[test]
    fn wine_temp_glob_roundtrips_from_settings_and_excludes_descendants() {
        let pattern = "**/drive_c/users/*/AppData/Local/Temp";
        let json = format!(r#"{{"extra_roots":[],"exclude_patterns":["{pattern}"]}}"#);
        let config = load_config_from_str(&json).unwrap();
        assert_eq!(config.exclude_patterns, [pattern]);

        let temp_dir = "/home/user/Games/example/pfx/drive_c/users/player/AppData/Local/Temp";
        let temp_file = format!("{temp_dir}/cache/setup.tmp");
        let local_file =
            "/home/user/Games/example/pfx/drive_c/users/player/AppData/Local/settings.dat";
        let nested_user =
            "/home/user/Games/example/pfx/drive_c/users/domain/player/AppData/Local/Temp/file.tmp";

        assert!(path_matches_excludes(temp_dir, &config.exclude_patterns));
        assert!(path_matches_excludes(&temp_file, &config.exclude_patterns));
        assert!(!path_matches_excludes(local_file, &config.exclude_patterns));
        assert!(!path_matches_excludes(
            nested_user,
            &config.exclude_patterns
        ));

        let handle = CompiledExcludeHandle::from_patterns(&config.exclude_patterns, &[]);
        assert!(handle.is_excluded(temp_dir));
        assert!(handle.is_excluded(&temp_file));
        assert!(!handle.is_excluded(local_file));
        assert!(!handle.is_excluded(nested_user));
    }

    /// Built from this test's own config instead of the global cache: the
    /// process-wide config is replaced by other tests running in parallel.
    #[test]
    fn test_explicit_roots_override_prefix_excludes() {
        let config = Config {
            extra_roots: vec!["/run/media".to_string(), "/sys/bus/pci".to_string()],
            exclude_patterns: vec![],
            exclude_path_prefixes: vec![
                "/run".to_string(),
                "/sys".to_string(),
                "/proc".to_string(),
            ],
            excluded_editor_extensions: default_excluded_editor_extensions(),
            fd_changed_within: None,
            hdd_roots: vec!["/run/media/testuser/media-drive".to_string()],
            hdd_index_path: None,
            follow_symlinks_roots: vec!["/run/media/games".to_string()],
            query_history: vec![],
            deprioritized_folder_names: default_deprioritized_folder_names(),
            pdf_text_roots: vec![],
        };
        let prefixes = config.exclude_path_prefixes.clone();
        let (explicit_roots, explicit_slash_roots) = collect_explicit_roots(&config);
        let compiled = ExcludePrefixes {
            slash_prefixes: prefixes.iter().map(|prefix| format!("{prefix}/")).collect(),
            prefixes,
            explicit_roots,
            explicit_slash_roots,
        };
        let excluded = |path: &str| path_is_prefix_excluded_fast(path, &compiled);

        assert!(!excluded(
            "/run/media/testuser/media-drive/Example/Reference/file.pdf"
        ));
        assert!(!excluded("/run/media/testuser/media-drive"));
        assert!(!excluded("/sys/bus/pci/devices/0000:00:00.0/config"));
        assert!(!excluded("/run/media"));
        assert!(!excluded("/run/media/games/my_game"));

        assert!(excluded("/run/systemd/journal"));
        assert!(excluded("/sys/kernel/debug"));
        assert!(excluded("/proc/1/cmdline"));
    }

    #[test]
    fn proton_drive_c_and_chrome_cache_patterns_exclude_descendants() {
        let patterns = vec!["**/drive_c".to_string(), "chrome_cache".to_string()];

        assert!(path_matches_excludes(
            "/mnt/media-drive/SteamLibrary/steamapps/compatdata/108600/pfx/drive_c/users/steamuser/Zomboid/Saves/x",
            &patterns
        ));
        assert!(path_matches_excludes(
            "/dev/shm/chrome_cache/Default/Cache_Data/js/x",
            &patterns
        ));
        assert!(!path_matches_excludes(
            "/home/testuser/Repos/drive_c_notes.md",
            &patterns
        ));
        assert!(!path_matches_excludes(
            "/home/testuser/Repos/chrome_cache_notes.md",
            &patterns
        ));
    }

    #[test]
    fn test_prefix_below_an_explicit_root_excludes_its_subtree() {
        let orig = get_config();
        let mut config = orig.clone();
        config.extra_roots = vec!["/home/user".to_string()];
        config.hdd_roots = vec![];
        config.follow_symlinks_roots = vec![];
        config.exclude_patterns = vec![];
        config.exclude_path_prefixes =
            vec!["/home".to_string(), "/home/user/go/pkg/mod".to_string()];
        update_config(config);
        invalidate_caches();

        let handle = CompiledExcludeHandle::from_config_cache();

        // A root beats a prefix that contains it ...
        assert!(!handle.is_excluded("/home/user"));
        assert!(!handle.is_excluded("/home/user/Documents/a.txt"));
        // ... but a prefix inside the root is more specific than the root.
        assert!(handle.is_excluded("/home/user/go/pkg/mod/github.com/x/x.go"));
        assert!(path_is_prefix_excluded(
            "/home/user/go/pkg/mod/github.com/x/x.go",
            &[]
        ));

        update_config(orig);
        invalidate_caches();
    }

    #[tokio::test]
    async fn test_fd_search_matches_symlink_directories_and_files() {
        if !which_exists("fd") && !which_exists("fdfind") {
            eprintln!("skipping: neither fd nor fdfind is installed");
            return;
        }

        let tree = tempdir().unwrap();
        let real_dir = tree.path().join("real_dir");
        std::fs::create_dir_all(&real_dir).unwrap();
        let sym_dir = tree.path().join("sym_dir");
        std::os::unix::fs::symlink(&real_dir, &sym_dir).unwrap();

        let orig = get_config();
        let mut test_config = orig.clone();
        test_config.extra_roots = vec![tree.path().to_string_lossy().to_string()];
        test_config.hdd_roots = vec![];
        test_config.follow_symlinks_roots = vec![];
        // Tempdirs live under /tmp, which the default config excludes (and the
        // host's config may exclude other names): isolate the test from both.
        test_config.exclude_patterns = vec![];
        test_config.exclude_path_prefixes = vec![];
        update_config(test_config);
        invalidate_caches();

        let (results, _, _) = search_fd_with_status(
            &["sym_dir".to_string()],
            100,
            true,
            true,
            &TypeFilter::Dir,
            None,
        )
        .await;

        assert!(
            results.iter().any(|p| p.ends_with("sym_dir")),
            "search_fd_with_status with TypeFilter::Dir should match symlinks to directories"
        );

        update_config(orig);
        invalidate_caches();
    }

    #[tokio::test]
    async fn fd_result_cap_marks_the_candidate_stream_incomplete() {
        if !which_exists("fd") && !which_exists("fdfind") {
            eprintln!("skipping: neither fd nor fdfind is installed");
            return;
        }

        let tree = tempdir().unwrap();
        std::fs::write(tree.path().join("capneedle-one.txt"), b"one").unwrap();
        std::fs::write(tree.path().join("capneedle-two.txt"), b"two").unwrap();

        let original = get_config();
        let mut config = original.clone();
        config.extra_roots = vec![tree.path().to_string_lossy().into_owned()];
        config.hdd_roots.clear();
        config.follow_symlinks_roots.clear();
        config.exclude_patterns.clear();
        config.exclude_path_prefixes.clear();
        update_config(config);
        invalidate_caches();

        let (paths, total, incomplete) = search_fd_with_status(
            &["capneedle".into()],
            1,
            true,
            true,
            &TypeFilter::File,
            None,
        )
        .await;

        update_config(original);
        invalidate_caches();
        assert_eq!(total, 2);
        assert_eq!(paths.len(), 1);
        assert!(incomplete, "a truncated fd result set must be visible");
    }

    #[tokio::test]
    async fn absolute_exclusion_stays_scoped_to_its_root_in_fd_results() {
        if !which_exists("fd") && !which_exists("fdfind") {
            eprintln!("skipping: neither fd nor fdfind is installed");
            return;
        }

        let root_a = tempdir().unwrap();
        let root_b = tempdir().unwrap();
        let excluded = root_a.path().join("bin/crossrootneedle-excluded.txt");
        let kept = root_b.path().join("bin/crossrootneedle-kept.txt");
        std::fs::create_dir_all(excluded.parent().unwrap()).unwrap();
        std::fs::create_dir_all(kept.parent().unwrap()).unwrap();
        std::fs::write(&excluded, b"excluded").unwrap();
        std::fs::write(&kept, b"kept").unwrap();

        let original = get_config();
        let mut config = original.clone();
        config.extra_roots = vec![
            root_a.path().to_string_lossy().into_owned(),
            root_b.path().to_string_lossy().into_owned(),
        ];
        config.hdd_roots.clear();
        config.follow_symlinks_roots.clear();
        config.exclude_patterns.clear();
        config.exclude_path_prefixes =
            vec![excluded.parent().unwrap().to_string_lossy().into_owned()];
        update_config(config);
        invalidate_caches();

        let (paths, total, incomplete) = search_fd_with_status(
            &["crossrootneedle".into()],
            10,
            true,
            true,
            &TypeFilter::File,
            None,
        )
        .await;

        update_config(original);
        invalidate_caches();
        assert!(!incomplete);
        assert_eq!(total, 1);
        assert_eq!(paths, vec![kept.to_string_lossy().into_owned()]);
    }

    /// The GUI reports the whole trash selection in one call; every path in it
    /// has to stop being served, not just one of them.
    #[test]
    fn reported_removals_suppress_warm_rows() {
        record_paths_removed(&[
            "/tmp/es-removal-demo/one.txt".to_string(),
            "/tmp/es-removal-demo/dir".to_string(),
        ]);
        let removed: AHashSet<String> = live_removed_paths().into_iter().collect();

        assert!(path_is_removed("/tmp/es-removal-demo/one.txt", &removed));
        assert!(path_is_removed(
            "/tmp/es-removal-demo/dir/child.txt",
            &removed
        ));
        assert!(!path_is_removed("/tmp/es-removal-demo/two.txt", &removed));
    }
}
