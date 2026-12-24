use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::Arc;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use ahash::{AHashMap, AHashSet};
use rayon::prelude::*;
use smol_str::SmolStr;

use crate::dolphin_status::{self, DolphinStatus};
use crate::hdd_index::{self, FileKind, HddFileRow, HddQuery, HddTypeFilter};
use crate::matching::{extract_basename, Matcher, TypeFilter};
use crate::search::{self, Backend};

pub(crate) const MAX_LIVE_CANDIDATES: usize = 800_000;

/// The query and everything `parse_query` derived from it. One value keeps the
/// two halves of a search from taking a dozen positional arguments, where the
/// two `bool`s and two `Vec<String>`s are interchangeable by mistake.
#[derive(Debug, Clone)]
pub struct SearchSpec {
    pub query: String,
    pub fuzzy: bool,
    pub case_sensitive: bool,
    pub type_filter: TypeFilter,
    pub tokens: Vec<String>,
    pub basename_groups: Vec<Vec<String>>,
    pub extensions: Vec<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EntryKind {
    File,
    Dir,
    Symlink,
    SymlinkDir,
    BrokenSymlink,
    Hardlink,
    Pipe,
    Socket,
    BlockDev,
    CharDev,
    Unknown,
}

impl EntryKind {
    pub fn to_i32(self) -> i32 {
        match self {
            Self::File => 0,
            Self::Dir => 1,
            Self::Symlink => 2,
            Self::SymlinkDir => 3,
            Self::BrokenSymlink => 4,
            Self::Hardlink => 5,
            Self::Pipe => 6,
            Self::Socket => 7,
            Self::BlockDev => 8,
            Self::CharDev => 9,
            Self::Unknown => 10,
        }
    }

    pub fn is_dir_like(self) -> bool {
        matches!(self, Self::Dir | Self::SymlinkDir)
    }
}

#[derive(Clone)]
pub struct PipelineResult {
    pub full_path: String,
    pub name: SmolStr,
    pub dir: Arc<str>,
    pub symlink_target: String,
    pub size_bytes: u64,
    pub mtime_sec: i64,
    pub sort_time_sec: i64,
    pub kind: EntryKind,
    pub dolphin_status: DolphinStatus,
    pub is_dir: bool,
    pub deprioritized: bool,
    pub match_priority: bool,
}

struct StatResult {
    kind: EntryKind,
    size: u64,
    mtime: SystemTime,
    sort_time: SystemTime,
}

fn parent_dir_for_open(path: &str) -> &str {
    match path.rfind('/') {
        Some(0) => "/",
        Some(i) => &path[..i],
        None => ".",
    }
}

fn open_parent_dir(path: &str) -> Option<rustix::fd::OwnedFd> {
    use rustix::fs::{open, Mode, OFlags};
    let fs_path = crate::path_identity::decode_path(path);
    let parent = fs_path.parent().unwrap_or_else(|| Path::new("."));
    open(
        parent,
        OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC,
        Mode::empty(),
    )
    .ok()
}

fn stat_via<Fd: rustix::fd::AsFd>(
    dir_fd: Fd,
    name: &std::ffi::OsStr,
    full_path: &Path,
) -> Option<StatResult> {
    use rustix::fs::{self as rfs, AtFlags, StatxFlags};

    let parse_ts = |sec: i64, nsec: u32| -> SystemTime {
        if sec >= 0 {
            UNIX_EPOCH
                .checked_add(Duration::new(sec as u64, nsec))
                .unwrap_or(UNIX_EPOCH)
        } else {
            UNIX_EPOCH
        }
    };

    match rfs::statx(
        dir_fd,
        name,
        AtFlags::SYMLINK_NOFOLLOW | AtFlags::STATX_DONT_SYNC,
        StatxFlags::TYPE
            | StatxFlags::MTIME
            | StatxFlags::CTIME
            | StatxFlags::SIZE
            | StatxFlags::NLINK,
    ) {
        Ok(sx) => {
            let kind = statx_kind(&sx, full_path);
            let mtime = parse_ts(sx.stx_mtime.tv_sec, sx.stx_mtime.tv_nsec);
            let ctime = parse_ts(sx.stx_ctime.tv_sec, sx.stx_ctime.tv_nsec);
            let sort_time = mtime.max(ctime);
            Some(StatResult {
                kind,
                size: sx.stx_size,
                mtime,
                sort_time,
            })
        }
        Err(_) => {
            let meta = std::fs::symlink_metadata(full_path).ok()?;
            let kind = match meta.file_type() {
                ft if ft.is_symlink() => match std::fs::metadata(full_path) {
                    Ok(m) if m.is_dir() => EntryKind::SymlinkDir,
                    Ok(_) => EntryKind::Symlink,
                    Err(_) => EntryKind::BrokenSymlink,
                },
                ft if ft.is_dir() => EntryKind::Dir,
                ft if ft.is_file() => {
                    use std::os::unix::fs::MetadataExt;
                    if meta.nlink() > 1 {
                        EntryKind::Hardlink
                    } else {
                        EntryKind::File
                    }
                }
                _ => EntryKind::Unknown,
            };
            let mtime = meta.modified().unwrap_or(UNIX_EPOCH);
            let sort_time = meta.created().map(|c| mtime.max(c)).unwrap_or(mtime);
            Some(StatResult {
                kind,
                size: meta.len(),
                mtime,
                sort_time,
            })
        }
    }
}

fn statx_kind(sx: &rustix::fs::Statx, path: &Path) -> EntryKind {
    const S_IFMT: u16 = 0o170000;
    const S_IFLNK: u16 = 0o120000;
    const S_IFDIR: u16 = 0o040000;
    const S_IFREG: u16 = 0o100000;
    const S_IFIFO: u16 = 0o010000;
    const S_IFSOCK: u16 = 0o140000;
    const S_IFBLK: u16 = 0o060000;
    const S_IFCHR: u16 = 0o020000;

    let ft = sx.stx_mode & S_IFMT;
    match ft {
        S_IFLNK => match std::fs::metadata(path) {
            Ok(m) if m.is_dir() => EntryKind::SymlinkDir,
            Ok(_) => EntryKind::Symlink,
            Err(_) => EntryKind::BrokenSymlink,
        },
        S_IFDIR => EntryKind::Dir,
        S_IFREG => {
            if sx.stx_nlink > 1 {
                EntryKind::Hardlink
            } else {
                EntryKind::File
            }
        }
        S_IFIFO => EntryKind::Pipe,
        S_IFSOCK => EntryKind::Socket,
        S_IFBLK => EntryKind::BlockDev,
        S_IFCHR => EntryKind::CharDev,
        _ => EntryKind::Unknown,
    }
}

fn normalize_result_path(mut path: String) -> String {
    let trimmed_len = path.trim_end_matches('/').len();
    let normalized_len = if trimmed_len == 0 && path.starts_with('/') {
        1
    } else {
        trimmed_len
    };
    path.truncate(normalized_len);
    path
}

pub async fn stream_search_paths(
    spec: SearchSpec,
    backend: Backend,
    tx: tokio::sync::mpsc::Sender<Vec<String>>,
) -> Option<String> {
    let SearchSpec {
        fuzzy,
        case_sensitive,
        tokens: mut toks,
        extensions,
        type_filter,
        ..
    } = spec;
    // Escape hatch: scan the whole filesystem with fd, ignoring the warm index
    // and every configured exclusion. Used sparingly to find files the index
    // cannot know about; the matcher still applies the user's query.
    if backend == Backend::LiveAll {
        let fd_tokens: &[String] = if fuzzy { &[] } else { &toks };
        let cmd = search::build_fd_all_cmd(fd_tokens, !case_sensitive, &type_filter);
        return search::stream_capture_lines_unfiltered(cmd, 120, 2_000, tx)
            .await
            .then(|| "Live fd scan timed out or failed; results may be incomplete.".to_string());
    }

    // Filter-only query (`ext:png`, `ext:jpg,webp`): there are no path tokens
    // to hand to fd, and an extension is not a point in time, so every entry
    // of the requested kind is a candidate and the matcher applies the
    // extension filter afterwards.
    if toks.is_empty() && !extensions.is_empty() {
        let (paths, _, incomplete) =
            search::search_fd_with_status(&[], 300_000, !case_sensitive, true, &type_filter, None)
                .await;
        for chunk in paths.chunks(1_000) {
            if tx.send(chunk.to_vec()).await.is_err() {
                return None;
            }
        }
        return incomplete
            .then(|| "Search backend timed out or failed; results may be incomplete.".to_string());
    }

    // Empty query: the recent view. `type:file` and `type:dir` (the window's
    // folders-only toggle) narrow the same recent set instead of falling back
    // to a full alphabetical scan, so a folder created or copied in since the
    // last index refresh is shown alongside the files.
    if toks.is_empty() {
        let (paths, _, incomplete) =
            search::search_recent_entries_with_status(type_filter.clone()).await;
        for chunk in paths.chunks(1_000) {
            if tx.send(chunk.to_vec()).await.is_err() {
                return None;
            }
        }
        return incomplete
            .then(|| "Search backend timed out or failed; results may be incomplete.".to_string());
    }

    toks = toks
        .into_iter()
        .map(|t| {
            let has_leading = t.starts_with('/');
            let has_trailing = t.ends_with('/');
            if !(has_leading || has_trailing) {
                return t;
            }
            let start = if has_leading { 1 } else { 0 };
            let end = if has_trailing && t.len() > start {
                t.len() - 1
            } else {
                t.len()
            };
            if start >= end {
                return t;
            }
            if t[start..end].contains('/') {
                t
            } else {
                t[start..end].to_string()
            }
        })
        .collect();

    match backend {
        Backend::LiveAll => unreachable!("handled before the token normalisation"),
        Backend::Indexed => {
            let fd_tokens: &[String] = if fuzzy { &[] } else { &toks };
            let (paths, _, incomplete) = search::search_fd_with_status(
                fd_tokens,
                300_000,
                !case_sensitive,
                true,
                &type_filter,
                None,
            )
            .await;
            for chunk in paths.chunks(1_000) {
                if tx.send(chunk.to_vec()).await.is_err() {
                    return None;
                }
            }
            incomplete.then(|| "fd timed out or failed; results may be incomplete.".to_string())
        }
    }
}

struct CollectedLiveCandidates {
    out: Vec<PipelineResult>,
    interner: AHashMap<String, Arc<str>>,
    stat_total: usize,
    stat_successes: usize,
    candidate_limit_hit: bool,
    content_warning: Option<String>,
}

fn collect_and_stat_live_candidates(
    paths_rx: tokio::sync::mpsc::Receiver<Vec<String>>,
    spec: &SearchSpec,
    backend: Backend,
    content_pattern: Option<&str>,
    cancelled: &AtomicBool,
) -> Result<CollectedLiveCandidates, usize> {
    let matcher = Matcher::new(
        &spec.query,
        spec.tokens.clone(),
        spec.basename_groups.clone(),
        spec.fuzzy,
        spec.case_sensitive,
    )
    .with_extensions(&spec.extensions);

    let mut seen: AHashSet<String> = AHashSet::with_capacity(50_000);
    let mut candidate_limit_hit = false;
    let mut content_warning = None;

    let excludes =
        (backend != Backend::LiveAll).then(search::CompiledExcludeHandle::from_config_cache);

    let mut rx = paths_rx;
    while let Some(chunk) = rx.blocking_recv() {
        if cancelled.load(Ordering::Relaxed) {
            break;
        }

        let chunk_results: Vec<String> = chunk
            .into_par_iter()
            .filter(|path| {
                matcher.matches(path)
                    && excludes
                        .as_ref()
                        .is_none_or(|handle| !handle.is_excluded(path))
            })
            .collect();

        for path in chunk_results {
            let path = normalize_result_path(path);
            if !seen.contains(&path) && seen.len() >= MAX_LIVE_CANDIDATES {
                candidate_limit_hit = true;
                break;
            }
            seen.insert(path);
        }
        if candidate_limit_hit {
            break;
        }
    }

    if cancelled.load(Ordering::Relaxed) {
        return Err(seen.len());
    }

    if !candidate_limit_hit && backend != Backend::LiveAll {
        for path in search::live_overlay_paths() {
            if matcher.matches(&path)
                && excludes
                    .as_ref()
                    .is_none_or(|handle| !handle.is_excluded(&path))
            {
                let path = normalize_result_path(path);
                if !seen.contains(&path) && seen.len() >= MAX_LIVE_CANDIDATES {
                    candidate_limit_hit = true;
                    break;
                }
                seen.insert(path);
            }
        }
    }

    // Content queries cannot use fd's recent-files shortcut: an older
    // document on an HDD is still an eligible rga candidate. Add the indexed
    // file paths in a bounded walk, applying the same parsed path filters and
    // removal state before the content helper opens them.
    if !candidate_limit_hit
        && backend == Backend::Indexed
        && content_pattern.is_some()
        && spec.type_filter != TypeFilter::Dir
    {
        let removed_paths: AHashSet<String> = search::live_removed_paths().into_iter().collect();
        let complete = hdd_index::visit_saved_file_rows(|row| {
            if cancelled.load(Ordering::Relaxed) {
                return false;
            }
            if search::path_is_removed(&row.full_path, &removed_paths)
                || !matcher.matches(&row.full_path)
            {
                return true;
            }
            let path = normalize_result_path(row.full_path);
            if !seen.contains(&path) && seen.len() >= MAX_LIVE_CANDIDATES {
                candidate_limit_hit = true;
                return false;
            }
            seen.insert(path);
            true
        });
        if !complete && !candidate_limit_hit && !cancelled.load(Ordering::Relaxed) {
            content_warning = Some(
                "Saved index content candidates could not be read; results may be incomplete."
                    .to_string(),
            );
        }
    }

    let mut scored: Vec<String> = seen.into_iter().collect();
    scored.par_sort_unstable_by(|a, b| parent_dir_for_open(a).cmp(parent_dir_for_open(b)));

    let scored = if let Some(pat) = content_pattern {
        let refs: Vec<&str> = scored.iter().map(|s| s.as_str()).collect();
        let content = search::search_content(refs, pat, !spec.case_sensitive, cancelled);
        if let Some(warning) = content.warning {
            content_warning = Some(match content_warning.take() {
                Some(saved_index_warning) => format!("{saved_index_warning} {warning}"),
                None => warning,
            });
        }
        content.matches
    } else {
        scored
    };
    let stat_total = scored.len();
    let stat_successes = AtomicUsize::new(0);

    let mut groups: Vec<&[String]> = Vec::new();
    let mut group_start = 0;
    for i in 1..scored.len() {
        if parent_dir_for_open(&scored[i]) != parent_dir_for_open(&scored[group_start]) {
            groups.push(&scored[group_start..i]);
            group_start = i;
        }
    }
    if group_start < scored.len() {
        groups.push(&scored[group_start..]);
    }

    let stat_results: Vec<(String, StatResult, String, SmolStr, String)> = groups
        .into_par_iter()
        .flat_map_iter(|group| {
            let dir_fd = if cancelled.load(Ordering::Relaxed) {
                None
            } else {
                open_parent_dir(&group[0])
            };
            let stat_successes = &stat_successes;
            let type_filter = spec.type_filter.clone();

            group.iter().filter_map(move |path| {
                if cancelled.load(Ordering::Relaxed) {
                    return None;
                }
                let fs_path = crate::path_identity::decode_path(path);
                let basename = fs_path.file_name().unwrap_or_default();
                let sr = match &dir_fd {
                    Some(fd) => stat_via(fd, basename, &fs_path)
                        .or_else(|| stat_via(rustix::fs::CWD, fs_path.as_os_str(), &fs_path)),
                    None => stat_via(rustix::fs::CWD, fs_path.as_os_str(), &fs_path),
                }?;
                stat_successes.fetch_add(1, Ordering::Relaxed);

                match &type_filter {
                    TypeFilter::File if sr.kind.is_dir_like() => return None,
                    TypeFilter::Dir if !sr.kind.is_dir_like() => return None,
                    _ => {}
                }

                let sym = if matches!(
                    sr.kind,
                    EntryKind::Symlink | EntryKind::SymlinkDir | EntryKind::BrokenSymlink
                ) {
                    std::fs::read_link(&fs_path)
                        .ok()
                        .map(|t| crate::path_identity::encode_os_path(&t))
                        .unwrap_or_default()
                } else {
                    String::new()
                };

                let raw_name = fs_path.file_name().unwrap_or_default().to_string_lossy();
                let name = SmolStr::new(raw_name);
                let dir_str =
                    crate::path_identity::encode_os_path(fs_path.parent().unwrap_or(Path::new("")));

                Some((path.clone(), sr, sym, name, dir_str))
            })
        })
        .collect();

    let stat_successes = stat_successes.load(Ordering::Relaxed);

    if cancelled.load(Ordering::Relaxed) {
        return Err(scored.len());
    }

    let stat_results_count = stat_results.len();
    let mut out: Vec<PipelineResult> = Vec::with_capacity(stat_results_count);
    let mut interner: AHashMap<String, Arc<str>> =
        AHashMap::with_capacity(stat_results_count / 4 + 1);

    for (path, sr, sym, name, dir_str) in stat_results {
        let dir = interner
            .entry(dir_str.clone())
            .or_insert_with(|| Arc::from(dir_str.as_str()))
            .clone();
        let match_priority = matcher.matches(extract_basename(&path));
        let mtime_sec = sr
            .mtime
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_secs() as i64)
            .unwrap_or(0);
        let sort_time_sec = sr
            .sort_time
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_secs() as i64)
            .unwrap_or(0);

        out.push(PipelineResult {
            full_path: path,
            name,
            dir,
            symlink_target: sym,
            size_bytes: sr.size,
            mtime_sec,
            sort_time_sec,
            kind: sr.kind,
            dolphin_status: DolphinStatus::Untracked,
            is_dir: sr.kind.is_dir_like(),
            deprioritized: false,
            match_priority,
        });
    }

    Ok(CollectedLiveCandidates {
        out,
        interner,
        stat_total,
        stat_successes,
        candidate_limit_hit,
        content_warning,
    })
}

pub fn execute_search_pipeline(
    paths_rx: tokio::sync::mpsc::Receiver<Vec<String>>,
    spec: SearchSpec,
    backend: Backend,
    content_pattern: Option<String>,
    max_results: usize,
    cancelled: &AtomicBool,
) -> (Vec<PipelineResult>, usize, f32, Option<String>) {
    let CollectedLiveCandidates {
        mut out,
        mut interner,
        stat_total,
        stat_successes,
        candidate_limit_hit,
        content_warning,
    } = match collect_and_stat_live_candidates(
        paths_rx,
        &spec,
        backend,
        content_pattern.as_deref(),
        cancelled,
    ) {
        Ok(collected) => collected,
        Err(seen_len) => return (vec![], seen_len, 0.0, None),
    };

    let matcher = Matcher::new(
        &spec.query,
        spec.tokens.clone(),
        spec.basename_groups.clone(),
        spec.fuzzy,
        spec.case_sensitive,
    )
    .with_extensions(&spec.extensions);

    // Count only paths that survived filesystem stat and the selected type
    // filter. Distinct hard-link names remain distinct search results.
    let mut total_matched = out.len();
    let current_paths: AHashSet<String> =
        out.iter().map(|result| result.full_path.clone()).collect();
    let removed_paths: AHashSet<String> = search::live_removed_paths().into_iter().collect();
    let (hdd_results, hdd_total) = if backend == Backend::Indexed {
        query_hdd_for_merge(
            &spec.query,
            &spec.tokens,
            &spec.basename_groups,
            &spec.extensions,
            &spec.type_filter,
            spec.fuzzy,
            spec.case_sensitive,
            max_results,
            content_pattern.as_deref(),
            &current_paths,
            &removed_paths,
        )
    } else {
        (vec![], 0)
    };
    total_matched = total_matched.saturating_add(hdd_total);
    let mut indexed_results: Vec<_> = hdd_results
        .into_iter()
        .map(|row| hdd_row_to_pipeline_result(row, &mut interner))
        .map(|mut result| {
            result.match_priority = matcher.matches(extract_basename(&result.full_path));
            result
        })
        .collect();
    if backend == Backend::Indexed && spec.query.trim().is_empty() && content_pattern.is_none() {
        refresh_recent_metadata(&mut indexed_results);
    }
    out.extend(indexed_results);
    rank_results(&mut out, max_results);

    let stale_ratio = if stat_total > 0 {
        (stat_total - stat_successes) as f32 / stat_total as f32
    } else {
        0.0
    };

    let warning = candidate_limit_hit
        .then(|| {
            format!(
                "Search reached the {}-candidate working-set limit; refine the query for complete results.",
                MAX_LIVE_CANDIDATES
            )
        })
        .or(content_warning);

    (out, total_matched, stale_ratio, warning)
}

/// Second-pass merge for the empty warm-index startup view: merges live recent
/// candidates with the warm top-K snapshot already computed in pass 1 instead
/// of re-scanning the entire warm arena.
pub(crate) fn merge_live_candidates_with_warm_snapshot(
    paths_rx: tokio::sync::mpsc::Receiver<Vec<String>>,
    spec: SearchSpec,
    max_results: usize,
    cancelled: &AtomicBool,
    warm_items: Vec<PipelineResult>,
    warm_total: usize,
) -> (Vec<PipelineResult>, usize, f32, Option<String>) {
    let CollectedLiveCandidates {
        mut out,
        mut interner,
        stat_total,
        stat_successes,
        candidate_limit_hit,
        content_warning,
    } = match collect_and_stat_live_candidates(
        paths_rx,
        &spec,
        Backend::Indexed,
        None,
        cancelled,
    ) {
        Ok(collected) => collected,
        Err(seen_len) => return (vec![], seen_len, 0.0, None),
    };

    let current_paths: AHashSet<String> =
        out.iter().map(|result| result.full_path.clone()).collect();
    let removed_paths: AHashSet<String> = search::live_removed_paths().into_iter().collect();
    let current_filter = hdd_index::current_hdd_result_filter();
    let warm_original_len = warm_items.len();
    let kept_warm: Vec<PipelineResult> = warm_items
        .into_iter()
        .filter(|item| {
            current_filter.allows_path(&item.full_path)
                && !search::path_is_removed(&item.full_path, &removed_paths)
                && !current_paths.contains(&item.full_path)
        })
        .collect();

    let total_matched = if out.len() + kept_warm.len() < max_results
        && warm_total > warm_original_len
    {
        let mut total = out.len();
        let (hdd_results, hdd_total) = query_hdd_for_merge(
            &spec.query,
            &spec.tokens,
            &spec.basename_groups,
            &spec.extensions,
            &spec.type_filter,
            spec.fuzzy,
            spec.case_sensitive,
            max_results,
            None,
            &current_paths,
            &removed_paths,
        );
        total = total.saturating_add(hdd_total);
        let mut indexed_results: Vec<_> = hdd_results
            .into_iter()
            .map(|row| hdd_row_to_pipeline_result(row, &mut interner))
            .map(|mut result| {
                result.match_priority = true;
                result
            })
            .collect();
        refresh_recent_metadata(&mut indexed_results);
        out.extend(indexed_results);
        total
    } else {
        let total = if warm_total <= warm_original_len {
            out.len().saturating_add(kept_warm.len())
        } else {
            warm_total.max(out.len().saturating_add(kept_warm.len()))
        };
        out.extend(kept_warm);
        total
    };

    rank_results(&mut out, max_results);

    let stale_ratio = if stat_total > 0 {
        (stat_total - stat_successes) as f32 / stat_total as f32
    } else {
        0.0
    };

    let warning = candidate_limit_hit
        .then(|| {
            format!(
                "Search reached the {}-candidate working-set limit; refine the query for complete results.",
                MAX_LIVE_CANDIDATES
            )
        })
        .or(content_warning);

    (out, total_matched, stale_ratio, warning)
}

/// The saved index covers home and extra roots even on hosts without HDD roots.
/// An absent, unreadable, empty or fully excluded snapshot leaves the live
/// newest-files scan available.
pub(crate) fn recent_index_results(
    db_path: &Path,
    limit: usize,
) -> Option<(Vec<PipelineResult>, usize)> {
    // A schema migration can hold an exclusive lock. Do not spend the startup
    // latency budget waiting long for an optional preview, but allow brief
    // WAL pragma contention to clear.
    let conn = hdd_index::open_db_readonly_with_timeout(db_path, Duration::from_millis(50))?;
    let current_filter = hdd_index::current_hdd_result_filter();
    let removed = search::live_removed_paths().into_iter().collect();
    // This is a provisional startup preview. Use the sorttime index to return
    // promptly; the loaded arena follows with the complete ranked result.
    let rows = hdd_index::query_hdd_index(
        &conn,
        &HddQuery {
            tokens: Vec::new(),
            type_filter: HddTypeFilter::All,
            limit: limit.saturating_add(limit / 2).max(200),
        },
    );
    let mut interner = AHashMap::new();
    let mut results: Vec<_> = rows
        .into_iter()
        .filter(|row| {
            current_filter.allows(row) && !search::path_is_removed(&row.full_path, &removed)
        })
        .map(|row| {
            let mut result = hdd_row_to_pipeline_result(row, &mut interner);
            result.match_priority = true; // The empty query matches every basename.
            result
        })
        .collect();
    if results.is_empty() {
        return None;
    }
    let total = results.len();
    refresh_recent_metadata(&mut results);
    rank_results(&mut results, limit);
    Some((results, total))
}

/// The directory sweep cannot detect writes to existing files: those writes do
/// not change their parent directory's mtime. Refresh the bounded recent result
/// candidates before displaying or ordering them.
fn refresh_recent_metadata(results: &mut [PipelineResult]) {
    results.par_iter_mut().for_each(|result| {
        let path = crate::path_identity::decode_path(&result.full_path);
        let Some(stat) = stat_via(rustix::fs::CWD, path.as_os_str(), &path) else {
            return;
        };
        result.size_bytes = stat.size;
        result.mtime_sec = stat
            .mtime
            .duration_since(UNIX_EPOCH)
            .map(|duration| duration.as_secs() as i64)
            .unwrap_or(0);
        result.sort_time_sec = stat
            .sort_time
            .duration_since(UNIX_EPOCH)
            .map(|duration| duration.as_secs() as i64)
            .unwrap_or(0);
        result.kind = stat.kind;
        result.is_dir = stat.kind.is_dir_like();
    });
}

pub(crate) fn rank_results(out: &mut Vec<PipelineResult>, max_results: usize) {
    let deprioritized_folder_names = search::get_config().deprioritized_folder_names;
    let encoded_deprioritized_names =
        dolphin_status::encode_deprioritized_folder_names(&deprioritized_folder_names);
    for result in out.iter_mut() {
        result.deprioritized = dolphin_status::is_deprioritized_path_encoded(
            &result.full_path,
            &encoded_deprioritized_names,
        );
    }

    let by_rank = |a: &PipelineResult, b: &PipelineResult| {
        a.deprioritized
            .cmp(&b.deprioritized)
            .then_with(|| b.match_priority.cmp(&a.match_priority))
            .then_with(|| b.sort_time_sec.cmp(&a.sort_time_sec))
            .then_with(|| a.full_path.cmp(&b.full_path))
    };

    // Bounded top-K: a broad query can match hundreds of thousands of paths,
    // but only `max_results` are ever displayed. Partition around the cut-off
    // and sort just the winners, instead of sorting every candidate.
    if out.len() > max_results {
        if max_results == 0 {
            out.clear();
        } else {
            out.select_nth_unstable_by(max_results - 1, by_rank);
            out.truncate(max_results);
        }
    }

    out.par_sort_unstable_by(by_rank);

    let paths: Vec<String> = out.iter().map(|r| r.full_path.clone()).collect();
    for (result, status) in out.iter_mut().zip(dolphin_status::classify_paths(&paths)) {
        result.dolphin_status = status;
    }
}

#[allow(clippy::too_many_arguments)]
fn query_hdd_for_merge(
    query: &str,
    tokens: &[String],
    basename_groups: &[Vec<String>],
    extensions: &[String],
    type_filter: &TypeFilter,
    fuzzy: bool,
    case_sensitive: bool,
    limit: usize,
    content_pattern: Option<&str>,
    current_paths: &AHashSet<String>,
    removed_paths: &AHashSet<String>,
) -> (Vec<HddFileRow>, usize) {
    let hdd_type = match type_filter {
        TypeFilter::File => HddTypeFilter::File,
        TypeFilter::Dir => HddTypeFilter::Dir,
        TypeFilter::All => HddTypeFilter::All,
    };

    let matcher = Matcher::new(
        query,
        tokens.to_vec(),
        basename_groups.to_vec(),
        fuzzy,
        case_sensitive,
    )
    .with_extensions(extensions);
    let current_filter = hdd_index::current_hdd_result_filter();
    let deprioritized_names = search::get_config().deprioritized_folder_names;
    let encoded_deprioritized_names =
        dolphin_status::encode_deprioritized_folder_names(&deprioritized_names);
    let eligible_path = |path: &str| {
        current_filter.allows_path(path)
            && !search::path_is_removed(path, removed_paths)
            && !current_paths.contains(path)
    };
    let rank_path = |path: &str, basename: &str| {
        (
            dolphin_status::is_deprioritized_path_encoded(path, &encoded_deprioritized_names),
            matcher.matches(basename),
        )
    };

    if let Some(results) = hdd_index::query_hdd_in_memory_ranked_paths(
        tokens,
        basename_groups,
        extensions,
        hdd_type,
        fuzzy,
        case_sensitive,
        limit,
        content_pattern,
        eligible_path,
        rank_path,
    ) {
        return results;
    }

    // The SQLite fallback cannot read image text, and `rga` already covers the
    // live candidates, so a content query has nothing to merge from it.
    if content_pattern.is_some() {
        return (vec![], 0);
    }

    let db_path = match hdd_index::configured_db_path() {
        Some(p) => p,
        None => return (vec![], 0),
    };

    let eligible_row = |row: &HddFileRow| {
        current_filter.allows(row)
            && matcher.matches(&row.full_path)
            && !search::path_is_removed(&row.full_path, removed_paths)
            && !current_paths.contains(&row.full_path)
    };
    let rank_row = |row: &HddFileRow| {
        (
            dolphin_status::is_deprioritized_path_encoded(&row.full_path, &encoded_deprioritized_names),
            matcher.matches(extract_basename(&row.full_path)),
        )
    };
    if let Some(conn) = hdd_index::open_db_readonly(&db_path) {
        hdd_index::query_hdd_index_ranked(
            &conn,
            hdd_type,
            limit,
            |path| matcher.matches(path),
            eligible_row,
            rank_row,
        )
    } else {
        (vec![], 0)
    }
}

fn hdd_row_to_pipeline_result(
    row: HddFileRow,
    interner: &mut AHashMap<String, Arc<str>>,
) -> PipelineResult {
    let kind = match row.kind {
        FileKind::File => EntryKind::File,
        FileKind::Dir => EntryKind::Dir,
        FileKind::Symlink => EntryKind::Symlink,
        FileKind::SymlinkDir => EntryKind::SymlinkDir,
        FileKind::BrokenSymlink => EntryKind::BrokenSymlink,
        FileKind::Hardlink => EntryKind::Hardlink,
        FileKind::Pipe => EntryKind::Pipe,
        FileKind::Socket => EntryKind::Socket,
        FileKind::BlockDev => EntryKind::BlockDev,
        FileKind::CharDev => EntryKind::CharDev,
        FileKind::Unknown => EntryKind::Unknown,
    };

    let dir = interner
        .entry(row.dir.clone())
        .or_insert_with(|| Arc::from(row.dir.as_str()))
        .clone();

    PipelineResult {
        full_path: row.full_path,
        name: SmolStr::new(row.name),
        dir,
        symlink_target: row.symlink_target,
        size_bytes: row.size,
        mtime_sec: row.mtime,
        sort_time_sec: row.sorttime,
        kind,
        dolphin_status: DolphinStatus::Untracked,
        is_dir: kind.is_dir_like(),
        deprioritized: false,
        match_priority: false,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::AtomicBool;

    fn run_pipeline(
        paths: Vec<String>,
        tokens: Vec<String>,
        extensions: Vec<String>,
        type_filter: TypeFilter,
    ) -> (Vec<String>, usize) {
        // LiveAll keeps this test's supplied candidate stream isolated from
        // the machine's warm index and fanotify overlay.
        let (tx, rx) = tokio::sync::mpsc::channel::<Vec<String>>(4);
        tx.blocking_send(paths).unwrap();
        drop(tx);

        let cancelled = AtomicBool::new(false);
        let (results, total, _stale, _warning) = execute_search_pipeline(
            rx,
            SearchSpec {
                query: String::new(),
                fuzzy: false,
                case_sensitive: false,
                type_filter,
                tokens,
                basename_groups: Vec::new(),
                extensions,
            },
            Backend::LiveAll,
            None,
            100,
            &cancelled,
        );
        let paths = results.into_iter().map(|row| row.full_path).collect();
        (paths, total)
    }

    #[test]
    fn basename_priority_is_applied_before_the_display_limit() {
        let tree = tempfile::tempdir().unwrap();
        let directory_match = tree.path().join("rankneedle/directory-only.txt");
        let basename_match = tree.path().join("a/rankneedle.txt");
        std::fs::create_dir_all(directory_match.parent().unwrap()).unwrap();
        std::fs::create_dir_all(basename_match.parent().unwrap()).unwrap();
        std::fs::write(&directory_match, b"x").unwrap();
        std::fs::write(&basename_match, b"x").unwrap();

        let (tx, rx) = tokio::sync::mpsc::channel::<Vec<String>>(2);
        tx.blocking_send(vec![
            directory_match.to_string_lossy().into_owned(),
            basename_match.to_string_lossy().into_owned(),
        ])
        .unwrap();
        drop(tx);
        let cancelled = AtomicBool::new(false);
        let (results, total, _, _) = execute_search_pipeline(
            rx,
            SearchSpec {
                query: "rankneedle".to_string(),
                fuzzy: false,
                case_sensitive: false,
                type_filter: TypeFilter::File,
                tokens: vec!["rankneedle".to_string()],
                basename_groups: Vec::new(),
                extensions: Vec::new(),
            },
            Backend::LiveAll,
            None,
            1,
            &cancelled,
        );

        assert_eq!(total, 2, "the count remains complete after display pruning");
        assert_eq!(results.len(), 1);
        assert_eq!(results[0].full_path, basename_match.to_string_lossy());
    }

    #[test]
    fn live_all_ignores_stale_rows_in_the_loaded_hdd_arena() {
        let tree = tempfile::tempdir().unwrap();
        let stale = tree.path().join("isolationneedle-stale.txt");
        let live = tree.path().join("isolationneedle-live.txt");
        std::fs::write(&stale, b"old").unwrap();
        std::fs::write(&live, b"new").unwrap();
        let db_dir = tempfile::tempdir().unwrap();
        let db_path = db_dir.path().join("hdd_index.db");
        let conn = hdd_index::open_db(&db_path).unwrap();
        let root = tree.path().to_string_lossy().into_owned();
        hdd_index::crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
        drop(conn);
        std::fs::remove_file(&stale).unwrap();

        let original = search::get_config();
        let mut config = original.clone();
        config.hdd_roots = vec![root];
        config.extra_roots.clear();
        config.follow_symlinks_roots.clear();
        config.exclude_patterns.clear();
        config.exclude_path_prefixes.clear();
        config.hdd_index_path = Some(db_dir.path().to_string_lossy().into_owned());
        search::update_config(config);

        let paths = hdd_index::with_test_loaded_index(&db_path, || {
            let (tx, rx) = tokio::sync::mpsc::channel::<Vec<String>>(1);
            tx.blocking_send(vec![live.to_string_lossy().into_owned()])
                .unwrap();
            drop(tx);
            let cancelled = AtomicBool::new(false);
            execute_search_pipeline(
                rx,
                SearchSpec {
                    query: "isolationneedle".into(),
                    fuzzy: false,
                    case_sensitive: false,
                    type_filter: TypeFilter::File,
                    tokens: vec!["isolationneedle".into()],
                    basename_groups: Vec::new(),
                    extensions: Vec::new(),
                },
                Backend::LiveAll,
                None,
                10,
                &cancelled,
            )
            .0
            .into_iter()
            .map(|result| result.full_path)
            .collect::<Vec<_>>()
        });
        search::update_config(original);

        assert_eq!(paths, vec![live.to_string_lossy().into_owned()]);
    }

    #[test]
    fn hard_link_aliases_remain_distinct_live_results() {
        let tree = tempfile::tempdir().unwrap();
        let first = tree.path().join("hardOnetoken.txt");
        let second = tree.path().join("hardTwotoken.txt");
        std::fs::write(&first, b"same inode").unwrap();
        std::fs::hard_link(&first, &second).unwrap();

        let original = search::get_config();
        let mut config = original.clone();
        config.hdd_roots.clear();
        config.extra_roots.clear();
        config.follow_symlinks_roots.clear();
        config.exclude_patterns.clear();
        config.exclude_path_prefixes.clear();
        let db_dir = tempfile::tempdir().unwrap();
        config.hdd_index_path = Some(db_dir.path().to_string_lossy().into_owned());
        search::update_config(config);
        hdd_index::open_db(&db_dir.path().join("hdd_index.db")).unwrap();

        let (paths, total) = run_pipeline(
            vec![
                first.to_string_lossy().into_owned(),
                second.to_string_lossy().into_owned(),
            ],
            vec!["hard".into(), "token".into()],
            Vec::new(),
            TypeFilter::File,
        );
        search::update_config(original);

        assert_eq!(total, 2);
        assert_eq!(paths.len(), 2);
        assert!(paths.contains(&first.to_string_lossy().into_owned()));
        assert!(paths.contains(&second.to_string_lossy().into_owned()));
    }

    #[test]
    fn extension_filter_applies_to_streamed_paths() {
        let dir = tempfile::tempdir().unwrap();
        let png = dir.path().join("photo.PNG");
        let txt = dir.path().join("notes.txt");
        std::fs::write(&png, b"x").unwrap();
        std::fs::write(&txt, b"y").unwrap();

        let (paths, total) = run_pipeline(
            vec![
                png.to_string_lossy().into_owned(),
                txt.to_string_lossy().into_owned(),
            ],
            Vec::new(),
            vec!["png".to_string()],
            TypeFilter::All,
        );

        assert_eq!(paths.len(), 1, "{paths:?}");
        assert!(paths[0].ends_with("photo.PNG"), "{paths:?}");
        assert_eq!(total, 1);
    }

    #[test]
    fn content_query_reads_old_documents_from_the_cold_saved_index() {
        if std::process::Command::new("rga")
            .arg("--version")
            .output()
            .is_err()
        {
            eprintln!("skipping: rga is not installed");
            return;
        }

        let tree = tempfile::tempdir().unwrap();
        let document = tree.path().join("older-document.txt");
        std::fs::write(&document, "the searchable contentprobe is here").unwrap();
        std::fs::write(
            tree.path().join("older-nonmatch.txt"),
            "other document text",
        )
        .unwrap();
        let db_dir = tempfile::tempdir().unwrap();
        let db_path = db_dir.path().join("hdd_index.db");
        let conn = hdd_index::open_db(&db_path).unwrap();
        let root = tree.path().to_string_lossy().into_owned();
        hdd_index::crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
        drop(conn);

        let original_config = search::get_config();
        let mut isolated = original_config.clone();
        isolated.hdd_roots = vec![root.clone()];
        isolated.extra_roots.clear();
        isolated.follow_symlinks_roots.clear();
        isolated.exclude_patterns.clear();
        isolated.exclude_path_prefixes.clear();
        isolated.hdd_index_path = Some(db_dir.path().to_string_lossy().into_owned());
        search::update_config(isolated);
        assert!(!hdd_index::is_in_memory_index_loaded());
        let mut saved_candidates = Vec::new();
        assert!(hdd_index::visit_saved_file_rows(|row| {
            saved_candidates.push(row.full_path);
            true
        }));
        assert!(
            saved_candidates.contains(&document.to_string_lossy().into_owned()),
            "cold saved-index candidates: {saved_candidates:?}"
        );

        let (tx, rx) = tokio::sync::mpsc::channel::<Vec<String>>(1);
        drop(tx);
        let cancelled = AtomicBool::new(false);
        let (results, total, _, _) = execute_search_pipeline(
            rx,
            SearchSpec {
                query: "content:contentprobe".to_string(),
                fuzzy: false,
                case_sensitive: false,
                type_filter: TypeFilter::All,
                tokens: Vec::new(),
                basename_groups: Vec::new(),
                extensions: Vec::new(),
            },
            Backend::Indexed,
            Some("contentprobe".to_string()),
            10,
            &cancelled,
        );

        search::update_config(original_config);
        assert_eq!(total, 1, "content count is after rga filtering");
        assert_eq!(results.len(), 1, "the older HDD document must be searched");
        assert_eq!(results[0].full_path, document.to_string_lossy());
    }

    #[test]
    fn content_query_keeps_saved_index_failure_warning() {
        let tree = tempfile::tempdir().unwrap();
        let candidate = tree.path().join("candidate.txt");
        std::fs::write(&candidate, "candidate content").unwrap();

        let original = search::get_config();
        let mut config = original.clone();
        config.hdd_roots.clear();
        config.extra_roots.clear();
        config.follow_symlinks_roots.clear();
        config.exclude_patterns.clear();
        config.exclude_path_prefixes.clear();
        let missing_db_dir = tempfile::tempdir().unwrap();
        config.hdd_index_path = Some(missing_db_dir.path().to_string_lossy().into_owned());
        search::update_config(config);

        let (tx, rx) = tokio::sync::mpsc::channel::<Vec<String>>(1);
        tx.blocking_send(vec![candidate.to_string_lossy().into_owned()])
            .unwrap();
        drop(tx);
        let cancelled = AtomicBool::new(false);
        let (_, _, _, warning) = execute_search_pipeline(
            rx,
            SearchSpec {
                query: String::new(),
                fuzzy: false,
                case_sensitive: false,
                type_filter: TypeFilter::File,
                tokens: Vec::new(),
                basename_groups: Vec::new(),
                extensions: Vec::new(),
            },
            Backend::Indexed,
            Some("not-present".into()),
            10,
            &cancelled,
        );
        search::update_config(original);

        assert!(warning
            .unwrap()
            .contains("Saved index content candidates could not be read"));
    }

    #[test]
    fn extension_filter_combines_with_tokens() {
        let dir = tempfile::tempdir().unwrap();
        let report = dir.path().join("report.pdf");
        let notes = dir.path().join("notes.pdf");
        std::fs::write(&report, b"x").unwrap();
        std::fs::write(&notes, b"y").unwrap();

        let (paths, total) = run_pipeline(
            vec![
                report.to_string_lossy().into_owned(),
                notes.to_string_lossy().into_owned(),
            ],
            vec!["report".to_string()],
            vec!["pdf".to_string()],
            TypeFilter::All,
        );

        assert_eq!(paths.len(), 1, "{paths:?}");
        assert!(paths[0].ends_with("report.pdf"), "{paths:?}");
        assert_eq!(total, 1);
    }
}
#[test]
fn empty_search_refreshes_metadata_for_overwritten_indexed_files() {
    use std::os::unix::fs::MetadataExt;

    let tree = tempfile::tempdir().unwrap();
    let path = tree.path().join("frequently-updated.txt");
    std::fs::write(&path, b"old").unwrap();
    let old = filetime::FileTime::from_unix_time(1_000_000_000, 0);
    filetime::set_file_mtime(&path, old).unwrap();
    let db_dir = tempfile::tempdir().unwrap();
    let db_path = db_dir.path().join("hdd_index.db");
    let conn = hdd_index::open_db(&db_path).unwrap();
    let root = tree.path().to_string_lossy().into_owned();
    hdd_index::crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
    drop(conn);

    let original = search::get_config();
    let mut config = original.clone();
    config.hdd_roots = vec![root];
    config.extra_roots.clear();
    config.follow_symlinks_roots.clear();
    config.exclude_patterns.clear();
    config.exclude_path_prefixes.clear();
    config.hdd_index_path = Some(db_dir.path().to_string_lossy().into_owned());
    search::update_config(config);

    hdd_index::with_test_loaded_index(&db_path, || {
        let directory_stamp = std::fs::metadata(tree.path()).unwrap().mtime();
        std::fs::write(&path, b"updated contents").unwrap();
        let new = filetime::FileTime::from_unix_time(1_600_000_000, 0);
        filetime::set_file_mtime(&path, new).unwrap();
        assert_eq!(
            directory_stamp,
            std::fs::metadata(tree.path()).unwrap().mtime()
        );

        let (preview, _) = recent_index_results(&db_path, 10).unwrap();
        let preview_row = preview
            .iter()
            .find(|row| row.full_path == path.to_string_lossy())
            .unwrap();
        assert_eq!(preview_row.mtime_sec, 1_600_000_000);
        assert_eq!(preview_row.size_bytes, 16);

        let (tx, rx) = tokio::sync::mpsc::channel(1);
        drop(tx);
        let (results, _, _, _) = execute_search_pipeline(
            rx,
            SearchSpec {
                query: String::new(),
                fuzzy: false,
                case_sensitive: false,
                type_filter: TypeFilter::All,
                tokens: vec![],
                basename_groups: vec![],
                extensions: vec![],
            },
            Backend::Indexed,
            None,
            10,
            &AtomicBool::new(false),
        );
        let row = results
            .iter()
            .find(|row| row.full_path == path.to_string_lossy())
            .unwrap();
        assert_eq!(row.mtime_sec, 1_600_000_000);
        assert_eq!(row.size_bytes, 16);
    });
    search::update_config(original);
}

#[test]
fn recent_scan_promotes_an_updated_file_outside_the_indexed_limit() {
    let tree = tempfile::tempdir().unwrap();
    let changed = tree.path().join("changed.txt");
    let indexed_first = tree.path().join("indexed-first.txt");
    std::fs::write(&changed, b"before").unwrap();
    std::fs::write(&indexed_first, b"other").unwrap();
    let db_dir = tempfile::tempdir().unwrap();
    let db_path = db_dir.path().join("hdd_index.db");
    let conn = hdd_index::open_db(&db_path).unwrap();
    let root = tree.path().to_string_lossy().into_owned();
    hdd_index::crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
    conn.execute(
        "UPDATE hdd_files SET sorttime = CASE WHEN name = 'changed.txt' THEN 1 ELSE 2 END",
        [],
    )
    .unwrap();
    drop(conn);

    let original = search::get_config();
    let mut config = original.clone();
    config.hdd_roots = vec![root];
    config.extra_roots.clear();
    config.follow_symlinks_roots.clear();
    config.exclude_patterns.clear();
    config.exclude_path_prefixes.clear();
    config.hdd_index_path = Some(db_dir.path().to_string_lossy().into_owned());
    search::update_config(config);

    hdd_index::with_test_loaded_index(&db_path, || {
        std::fs::write(&changed, b"recent change").unwrap();
        filetime::set_file_mtime(
            &changed,
            filetime::FileTime::from_unix_time(2_000_000_000, 0),
        )
        .unwrap();
        let (tx, rx) = tokio::sync::mpsc::channel(1);
        tx.blocking_send(vec![changed.to_string_lossy().into_owned()])
            .unwrap();
        drop(tx);
        let (results, total, _, _) = execute_search_pipeline(
            rx,
            SearchSpec {
                query: String::new(),
                fuzzy: false,
                case_sensitive: false,
                type_filter: TypeFilter::All,
                tokens: vec![],
                basename_groups: vec![],
                extensions: vec![],
            },
            Backend::Indexed,
            None,
            1,
            &AtomicBool::new(false),
        );
        assert_eq!(total, 2);
        assert_eq!(results.len(), 1);
        assert_eq!(results[0].full_path, changed.to_string_lossy());
        assert_eq!(results[0].size_bytes, 13);
    });
    search::update_config(original);
}

#[test]
fn warm_snapshot_merge_promotes_live_updates_without_rescanning() {
    let tree = tempfile::tempdir().unwrap();
    let updated = tree.path().join("updated.txt");
    let older = tree.path().join("older.txt");
    let new_live = tree.path().join("brand-new.txt");
    std::fs::write(&updated, b"old").unwrap();
    std::fs::write(&older, b"older").unwrap();
    let db_dir = tempfile::tempdir().unwrap();
    let db_path = db_dir.path().join("hdd_index.db");
    let conn = hdd_index::open_db(&db_path).unwrap();
    let root = tree.path().to_string_lossy().into_owned();
    hdd_index::crawl_root_with_excludes(&conn, &root, &[], &[]).unwrap();
    drop(conn);

    let original = search::get_config();
    let mut config = original.clone();
    config.hdd_roots = vec![root];
    config.extra_roots.clear();
    config.follow_symlinks_roots.clear();
    config.exclude_patterns.clear();
    config.exclude_path_prefixes.clear();
    config.hdd_index_path = Some(db_dir.path().to_string_lossy().into_owned());
    search::update_config(config);

    hdd_index::with_test_loaded_index(&db_path, || {
        let (tx1, rx1) = tokio::sync::mpsc::channel(1);
        drop(tx1);
        let spec = SearchSpec {
            query: String::new(),
            fuzzy: false,
            case_sensitive: false,
            type_filter: TypeFilter::File,
            tokens: vec![],
            basename_groups: vec![],
            extensions: vec![],
        };
        let (warm_items, warm_total, _, _) = execute_search_pipeline(
            rx1,
            spec.clone(),
            Backend::Indexed,
            None,
            10,
            &AtomicBool::new(false),
        );
        assert_eq!(warm_total, 2);

        std::fs::write(&updated, b"fresh-update").unwrap();
        filetime::set_file_mtime(
            &updated,
            filetime::FileTime::from_unix_time(2_000_000_000, 0),
        )
        .unwrap();
        std::fs::write(&new_live, b"new-live").unwrap();
        filetime::set_file_mtime(
            &new_live,
            filetime::FileTime::from_unix_time(2_000_000_010, 0),
        )
        .unwrap();

        let (tx2, rx2) = tokio::sync::mpsc::channel(2);
        tx2.blocking_send(vec![
            updated.to_string_lossy().into_owned(),
            new_live.to_string_lossy().into_owned(),
        ])
        .unwrap();
        drop(tx2);
        let (merged, merged_total, _, _) = merge_live_candidates_with_warm_snapshot(
            rx2,
            spec,
            10,
            &AtomicBool::new(false),
            warm_items,
            warm_total,
        );
        assert_eq!(merged_total, 3);
        assert_eq!(merged.len(), 3);
        assert_eq!(merged[0].full_path, new_live.to_string_lossy());
        assert_eq!(merged[1].full_path, updated.to_string_lossy());
        assert_eq!(merged[1].size_bytes, 12);
        assert_eq!(merged[2].full_path, older.to_string_lossy());
    });
    search::update_config(original);
}
