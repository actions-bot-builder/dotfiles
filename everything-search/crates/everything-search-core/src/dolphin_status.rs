use base64::engine::general_purpose::STANDARD;
use base64::Engine;
use once_cell::sync::Lazy;
use rayon::prelude::*;
use serde::Deserialize;
use std::borrow::Cow;
use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant, SystemTime};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
#[repr(i32)]
pub enum DolphinStatus {
    #[default]
    Untracked = 0,
    Tracked = 1,
    Pending = 2,
    Conflict = 3,
    Excluded = 4,
}

#[derive(Default)]
struct StatusCache {
    checked_at: Option<Instant>,
    manifest_stamp: Option<SystemTime>,
    pending_stamp: Option<SystemTime>,
    pending_path: Option<PathBuf>,
    pending_by_root: HashMap<String, HashSet<String>>,
    roots: Arc<Vec<SyncRoot>>,
}

#[derive(Clone, Default)]
struct SyncRoot {
    path: String,
    excludes: Vec<ExcludePattern>,
    conflicts: HashSet<String>,
    manifest_pending: HashSet<String>,
    pending: HashSet<String>,
    snapshot_path: Option<PathBuf>,
    snapshot_stamp: Option<SystemTime>,
    snapshot_loaded: bool,
    snapshot: HashMap<String, SnapshotEntry>,
}

#[derive(Clone)]
struct ExcludePattern {
    source: String,
    regex: regex::Regex,
    match_path: bool,
}

#[derive(Clone, Copy)]
struct SnapshotEntry {
    kind: char,
    size: u64,
    mtime_ms: i64,
    ctime_ms: i64,
}

#[derive(Deserialize)]
struct DolphinManifest {
    #[serde(default)]
    pending_state_path: Option<PathBuf>,
    #[serde(default)]
    roots: Vec<ManifestRoot>,
}

#[derive(Deserialize)]
struct ManifestRoot {
    path: String,
    #[serde(default)]
    excludes: Vec<String>,
    #[serde(default)]
    conflicts: Vec<String>,
    #[serde(default)]
    pending: Vec<String>,
    #[serde(default)]
    snapshot_path: Option<PathBuf>,
}

#[derive(Deserialize)]
struct PendingState {
    #[serde(default)]
    roots: Vec<PendingRoot>,
}

#[derive(Deserialize)]
struct PendingRoot {
    path: String,
    #[serde(default)]
    pending: Vec<String>,
}

static CACHE: Lazy<Mutex<StatusCache>> = Lazy::new(|| Mutex::new(StatusCache::default()));

pub fn classify_paths(paths: &[String]) -> Vec<DolphinStatus> {
    if paths.is_empty() {
        return Vec::new();
    }
    let roots = {
        let mut cache = CACHE
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner());
        refresh_cache(&mut cache);
        Arc::clone(&cache.roots)
    };
    if roots.is_empty() {
        return vec![DolphinStatus::Untracked; paths.len()];
    }
    if paths.len() >= 32 {
        paths
            .par_iter()
            .map(|path| classify_path(path, &roots))
            .collect()
    } else {
        paths
            .iter()
            .map(|path| classify_path(path, &roots))
            .collect()
    }
}

pub(crate) fn encode_deprioritized_folder_names(folder_names: &[String]) -> Vec<String> {
    folder_names
        .iter()
        .map(|folder_name| crate::path_identity::encode_text(folder_name))
        .collect()
}

pub(crate) fn is_deprioritized_path_encoded(
    path: &str,
    encoded_folder_names: &[String],
) -> bool {
    if encoded_folder_names.is_empty() {
        return false;
    }
    path.split('/').any(|component| {
        !component.is_empty()
            && component != "."
            && component != ".."
            && encoded_folder_names
                .iter()
                .any(|folder_name| component == folder_name)
    })
}

pub fn is_deprioritized_path(path: &str, folder_names: &[String]) -> bool {
    if folder_names.is_empty() {
        return false;
    }
    if !folder_names.iter().any(|name| name.contains('~')) {
        return is_deprioritized_path_encoded(path, folder_names);
    }
    let encoded = encode_deprioritized_folder_names(folder_names);
    is_deprioritized_path_encoded(path, &encoded)
}

fn refresh_cache(cache: &mut StatusCache) {
    if cache
        .checked_at
        .is_some_and(|checked| checked.elapsed() < Duration::from_secs(1))
    {
        return;
    }
    cache.checked_at = Some(Instant::now());

    let Some(cache_dir) = dirs::cache_dir() else {
        if !cache.roots.is_empty() {
            cache.roots = Arc::new(Vec::new());
        }
        return;
    };
    let manifest_path = cache_dir
        .join("omnitray-rclone-plugin")
        .join("dolphin_roots.json");
    let manifest_stamp = file_stamp(&manifest_path);
    let mut manifest_changed = false;
    if manifest_stamp != cache.manifest_stamp {
        if let Some(stamp) = manifest_stamp {
            if let Ok(contents) = fs::read(&manifest_path) {
                if let Ok(manifest) = serde_json::from_slice::<DolphinManifest>(&contents) {
                    cache.pending_path = manifest.pending_state_path;
                    cache.roots = Arc::new(
                        manifest
                            .roots
                            .into_iter()
                            .map(|root| SyncRoot {
                                path: normalize_path(&crate::path_identity::encode_text(
                                    &root.path,
                                )),
                                excludes: root
                                    .excludes
                                    .into_iter()
                                    .filter_map(ExcludePattern::new)
                                    .collect(),
                                conflicts: normalize_relatives(root.conflicts),
                                manifest_pending: normalize_relatives(root.pending),
                                snapshot_path: root.snapshot_path,
                                ..SyncRoot::default()
                            })
                            .collect(),
                    );
                    cache.pending_stamp = None;
                    cache.pending_by_root.clear();
                    cache.manifest_stamp = Some(stamp);
                    manifest_changed = true;
                }
            }
        } else {
            if !cache.roots.is_empty() {
                cache.roots = Arc::new(Vec::new());
            }
            cache.pending_path = None;
            cache.pending_by_root.clear();
            cache.manifest_stamp = None;
            manifest_changed = true;
        }
    }

    let pending_stamp = cache.pending_path.as_deref().and_then(file_stamp);
    let mut pending_changed = false;
    if pending_stamp != cache.pending_stamp {
        cache.pending_by_root.clear();
        if let (Some(path), Some(_)) = (cache.pending_path.as_deref(), pending_stamp) {
            if let Ok(contents) = fs::read(path) {
                if let Ok(state) = serde_json::from_slice::<PendingState>(&contents) {
                    for root in state.roots {
                        cache.pending_by_root.insert(
                            normalize_path(&root.path),
                            normalize_relatives(root.pending),
                        );
                    }
                }
            }
        }
        cache.pending_stamp = pending_stamp;
        pending_changed = true;
    }

    let snapshot_stamps: Vec<Option<SystemTime>> = cache
        .roots
        .iter()
        .map(|root| root.snapshot_path.as_deref().and_then(file_stamp))
        .collect();
    let snapshots_changed = cache
        .roots
        .iter()
        .zip(&snapshot_stamps)
        .any(|(root, &stamp)| !root.snapshot_loaded || stamp != root.snapshot_stamp);
    if !manifest_changed && !pending_changed && !snapshots_changed {
        return;
    }

    let pending_by_root = &cache.pending_by_root;
    let roots = Arc::make_mut(&mut cache.roots);
    for (root, stamp) in roots.iter_mut().zip(snapshot_stamps) {
        if manifest_changed || pending_changed {
            root.pending = root.manifest_pending.clone();
            if let Some(extra) = pending_by_root.get(&root.path) {
                root.pending.extend(extra.iter().cloned());
            }
        }
        if !root.snapshot_loaded || stamp != root.snapshot_stamp {
            root.snapshot.clear();
            if let (Some(path), Some(_)) = (root.snapshot_path.as_deref(), stamp) {
                if let Ok(contents) = fs::read_to_string(path) {
                    root.snapshot = parse_snapshot(&contents);
                }
            }
            root.snapshot_stamp = stamp;
            root.snapshot_loaded = true;
        }
    }
}

fn file_stamp(path: &Path) -> Option<SystemTime> {
    fs::metadata(path).ok()?.modified().ok()
}

fn parse_snapshot(contents: &str) -> HashMap<String, SnapshotEntry> {
    let mut entries = HashMap::new();
    for line in contents.lines() {
        let mut fields = line.splitn(5, '\t');
        let (Some(kind), Some(size), Some(mtime), Some(ctime), Some(encoded_path)) = (
            fields.next(),
            fields.next(),
            fields.next(),
            fields.next(),
            fields.next(),
        ) else {
            continue;
        };
        let (Some(kind), Ok(size), Ok(mtime_ms), Ok(ctime_ms)) = (
            kind.chars().next(),
            size.parse::<u64>(),
            mtime.parse::<i64>(),
            ctime.parse::<i64>(),
        ) else {
            continue;
        };
        let Ok(decoded) = STANDARD.decode(encoded_path) else {
            continue;
        };
        let Ok(relative) = String::from_utf8(decoded) else {
            continue;
        };
        entries.insert(
            normalize_relative(&relative),
            SnapshotEntry {
                kind,
                size,
                mtime_ms,
                ctime_ms,
            },
        );
    }
    entries
}

fn normalize_path_cow(path: &str) -> Cow<'_, str> {
    let clean = path.starts_with('/')
        && !path.contains("//")
        && !path.contains("/./")
        && !path.contains("/../")
        && !path.ends_with("/.")
        && !path.ends_with("/..")
        && (path == "/" || !path.ends_with('/'));
    if clean {
        Cow::Borrowed(path)
    } else {
        Cow::Owned(normalize_path(path))
    }
}

fn classify_path(path: &str, roots: &[SyncRoot]) -> DolphinStatus {
    let path = normalize_path_cow(path);
    for root in roots {
        let Some(relative) = relative_to_root(path.as_ref(), &root.path) else {
            continue;
        };
        let name = Path::new(path.as_ref())
            .file_name()
            .and_then(|name| name.to_str())
            .unwrap_or_default();
        if root.conflicts.contains(&relative) {
            return DolphinStatus::Conflict;
        }
        if root
            .excludes
            .iter()
            .any(|pattern| pattern.matches(&relative, name))
        {
            return DolphinStatus::Excluded;
        }
        if root
            .pending
            .iter()
            .any(|pending| paths_overlap(&relative, pending))
        {
            return DolphinStatus::Pending;
        }
        if let Ok(metadata) = fs::symlink_metadata(crate::path_identity::decode_path(&path)) {
            if !snapshot_matches(&metadata, &relative, root) {
                return DolphinStatus::Pending;
            }
        }
        return DolphinStatus::Tracked;
    }
    DolphinStatus::Untracked
}

fn snapshot_matches(metadata: &fs::Metadata, relative: &str, root: &SyncRoot) -> bool {
    use std::os::unix::fs::MetadataExt;

    let key = if relative.is_empty() { "." } else { relative };
    let Some(entry) = root.snapshot.get(key) else {
        return false;
    };
    let kind = if metadata.file_type().is_symlink() {
        'l'
    } else if metadata.is_dir() {
        'd'
    } else {
        'f'
    };
    if kind != entry.kind {
        return false;
    }
    if kind != 'd' && metadata.len() != entry.size {
        return false;
    }
    let mtime_ms = metadata.mtime() * 1000 + metadata.mtime_nsec() / 1_000_000;
    let ctime_ms = metadata.ctime() * 1000 + metadata.ctime_nsec() / 1_000_000;
    mtime_ms == entry.mtime_ms && ctime_ms == entry.ctime_ms
}

fn relative_to_root(path: &str, root: &str) -> Option<String> {
    Path::new(path).strip_prefix(root).ok().map(|relative| {
        relative
            .to_string_lossy()
            .replace(std::path::MAIN_SEPARATOR, "/")
    })
}

fn paths_overlap(path: &str, pending: &str) -> bool {
    path.is_empty()
        || pending.is_empty()
        || path == pending
        || (path.len() > pending.len()
            && path.starts_with(pending)
            && path.as_bytes()[pending.len()] == b'/')
        || (pending.len() > path.len()
            && pending.starts_with(path)
            && pending.as_bytes()[path.len()] == b'/')
}

fn normalize_path(path: &str) -> String {
    let normalized: PathBuf = Path::new(path).components().collect();
    let value = normalized.to_string_lossy().into_owned();
    if value == "/" {
        value
    } else {
        value.trim_end_matches('/').to_string()
    }
}

fn normalize_relatives(values: Vec<String>) -> HashSet<String> {
    values
        .iter()
        .map(|value| normalize_relative(value))
        .filter(|value| !value.is_empty())
        .collect()
}

fn normalize_relative(path: &str) -> String {
    let normalized: PathBuf = Path::new(path).components().collect();
    let value = normalized
        .to_string_lossy()
        .replace(std::path::MAIN_SEPARATOR, "/");
    if value == "." {
        String::new()
    } else {
        value
    }
}

impl ExcludePattern {
    fn new(source: String) -> Option<Self> {
        let source_pattern = source.trim();
        let root_anchored_dir = source_pattern.starts_with('/') && source_pattern.ends_with('/');
        let pattern = if root_anchored_dir {
            source_pattern.trim_matches('/')
        } else {
            source_pattern
        };
        if pattern.is_empty() {
            return None;
        }
        let match_path = root_anchored_dir || pattern.contains('/');
        if !root_anchored_dir {
            if let Some(directory) = pattern.strip_suffix("/**") {
                let directory = directory.trim_start_matches('/');
                let escaped = regex::escape(directory);
                return Some(Self {
                    source: source.clone(),
                    regex: regex::Regex::new(&format!("(?:^|.*/){escaped}(?:/.*)?$")).ok()?,
                    match_path: true,
                });
            }
        }
        let mut regex = String::from("^");
        let chars: Vec<char> = pattern.chars().collect();
        let mut index = 0;
        while index < chars.len() {
            match chars[index] {
                '*' if chars.get(index + 1) == Some(&'*') => {
                    regex.push_str(".*");
                    index += 1;
                }
                '*' => regex.push_str("[^/]*"),
                '?' => regex.push_str("[^/]"),
                '[' => {
                    let end = chars[index + 1..]
                        .iter()
                        .position(|character| *character == ']')
                        .map(|offset| index + 1 + offset);
                    if let Some(end) = end {
                        regex.push('[');
                        let start = index + 1;
                        if chars.get(start) == Some(&'!') {
                            regex.push('^');
                        } else {
                            regex.push(chars[start]);
                        }
                        for character in &chars[(start + 1)..end] {
                            regex.push(*character);
                        }
                        regex.push(']');
                        index = end;
                    } else {
                        regex.push_str("\\[");
                    }
                }
                character => regex.push_str(&regex::escape(&character.to_string())),
            }
            index += 1;
        }
        if root_anchored_dir {
            regex.push_str("(?:/.*)?$");
        } else {
            regex.push('$');
        }
        Some(Self {
            source,
            regex: regex::Regex::new(&regex).ok()?,
            match_path,
        })
    }

    fn matches(&self, relative: &str, basename: &str) -> bool {
        let target = if self.match_path { relative } else { basename };
        let _ = &self.source;
        self.regex.is_match(target)
    }
}
