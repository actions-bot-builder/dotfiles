use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_void};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use ahash::AHashSet;
use once_cell::sync::Lazy;
use tokio::runtime::Runtime;

use crate::hdd_index;
use crate::matching::{parse_query, Matcher};
use crate::pipeline::{
    execute_search_pipeline, merge_live_candidates_with_warm_snapshot, rank_results,
    recent_index_results, stream_search_paths, PipelineResult, SearchSpec, MAX_LIVE_CANDIDATES,
};
use crate::process::kill_all_children;
use crate::search::{self, Backend};

const CORE_VERSION_CSTR: &str = concat!(env!("CARGO_PKG_VERSION"), "\0");

/// Returns the NUL-terminated crate version of `everything-search-core`.
#[no_mangle]
pub extern "C" fn es_core_version() -> *const c_char {
    CORE_VERSION_CSTR.as_ptr().cast()
}

/// Whether the GUI is in the foreground. Background upkeep (stat sweeps, text
/// parks while this is false: an unfocused window must not burn CPU.
static UI_ACTIVE: AtomicBool = AtomicBool::new(true);

/// Read by the background maintenance loops. Defaults to `true` so a process
/// that never calls [`es_set_ui_active`] keeps the old behaviour.
pub fn ui_is_active() -> bool {
    UI_ACTIVE.load(Ordering::Relaxed)
}

static TOKIO_RT: Lazy<Runtime> = Lazy::new(|| {
    tokio::runtime::Builder::new_multi_thread()
        .worker_threads(4)
        .enable_all()
        .build()
        .expect("Failed to initialize background Tokio runtime for search FFI")
});

// Retain completion even if the loader finishes between the SQLite callback
// and its wait. Dropping a search session cancels its wait along with the task.
static INITIAL_INDEX_LOADING: Lazy<tokio::sync::watch::Sender<bool>> =
    Lazy::new(|| tokio::sync::watch::channel(false).0);
static INITIAL_INDEX_LOAD_PENDING: AtomicBool = AtomicBool::new(false);

pub(crate) fn initial_index_loading() -> bool {
    INITIAL_INDEX_LOAD_PENDING.load(Ordering::Acquire)
}

#[repr(C)]
pub struct EsResultItem {
    pub full_path: *const c_char,
    pub name: *const c_char,
    pub dir: *const c_char,
    pub symlink_target: *const c_char,
    pub size_bytes: u64,
    pub mtime_sec: i64,
    pub sort_time_sec: i64,
    pub kind: i32,
    pub dolphin_status: i32,
    pub is_dir: bool,
    pub deprioritized: bool,
    pub match_priority: bool,
    pub full_path_bytes: *const u8,
    pub full_path_bytes_len: usize,
}

#[repr(C)]
pub struct EsSearchResultPayload {
    pub items: *const EsResultItem,
    pub count: usize,
    pub total_matched: usize,
    pub elapsed_sec: f64,
    pub stale_ratio: f32,
    pub warning_message: *const c_char,
    pub is_preview: bool,
}

#[repr(C)]
pub struct EsSearchRequest {
    pub query: *const c_char,
    pub fuzzy: bool,
    pub case_sensitive: bool,
    pub folders_only: bool,
    pub backend: i32,
    pub max_results: u32,
}

pub type EsSearchCallback =
    extern "C" fn(payload: *const EsSearchResultPayload, user_data: *mut c_void);

pub struct EsSearchSession {
    cancelled: Arc<AtomicBool>,
    handle: Option<tokio::task::JoinHandle<()>>,
    callback_open: Arc<Mutex<bool>>,
}

/// Holds the open/closed lock through each callback. This suppresses
/// both snapshot and final callbacks after close and makes close
/// wait for an active callback without a separate in-flight counter.
fn with_callback_gate(callback_open: &Mutex<bool>, callback: impl FnOnce()) -> bool {
    let open = callback_open
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    if !*open {
        return false;
    }
    callback();
    true
}

#[no_mangle]
pub extern "C" fn es_core_init() {
    let _ = &*TOKIO_RT;
    search::persist_migrated_config_if_needed();
    if let Some(db_path) = hdd_index::configured_db_path() {
        let load_path = db_path.clone();
        INITIAL_INDEX_LOAD_PENDING.store(true, Ordering::Release);
        INITIAL_INDEX_LOADING.send_replace(true);
        std::thread::spawn(move || {
            hdd_index::reload_in_memory_index(&load_path);
            INITIAL_INDEX_LOAD_PENDING.store(false, Ordering::Release);
            INITIAL_INDEX_LOADING.send_replace(false);
        });
        // Keep the warm index fresh while the GUI runs: new files are indexed
        // without waiting for the hourly crawl.
        let text_db_path = db_path.clone();
        std::thread::Builder::new()
            .name("es-warm-refresh".into())
            .spawn(move || hdd_index::run_incremental_refresh_loop(db_path))
            .expect("failed to spawn warm-index refresh thread");
        // Extracted text (image OCR and configured PDF text layers) is read
        // once at startup and then hourly, and skipped while the
        // crawl/indexer holds the index lock.
        std::thread::Builder::new()
            .name("es-index-text".into())
            .spawn(move || hdd_index::run_index_text_loop(text_db_path))
            .expect("failed to spawn text extraction thread");
    }
    TOKIO_RT.spawn(async {
        let roots = search::get_search_roots_cached().await;
        search::init_live_overlay(roots);
    });
}

#[no_mangle]
pub extern "C" fn es_core_shutdown() {
    kill_all_children();
}

/// Tells the core whether the GUI window is focused/visible. While `active` is
/// false the warm-index refresh and text extraction loops sleep without touching the
/// disk, so an unfocused app costs nothing, then catch up on refocus.
#[no_mangle]
pub extern "C" fn es_set_ui_active(active: bool) {
    UI_ACTIVE.store(active, Ordering::Relaxed);
}

/// Return freed heap pages to the OS. Cheap enough to call after every search
/// so the resident set tracks the live working set instead of the peak.
#[no_mangle]
pub extern "C" fn es_core_trim_memory() {
    crate::memory::release_memory();
}

/// # Safety
/// `request` must point to a valid request whose `query` is NUL-terminated,
/// and `user_data` must stay alive until the callback has run and the session
/// is freed.
#[no_mangle]
pub unsafe extern "C" fn es_search_start(
    request: *const EsSearchRequest,
    callback: EsSearchCallback,
    user_data: *mut c_void,
) -> *mut EsSearchSession {
    if request.is_null() {
        return std::ptr::null_mut();
    }

    let req = unsafe { &*request };
    let query_str = if req.query.is_null() {
        String::new()
    } else {
        unsafe { CStr::from_ptr(req.query) }
            .to_string_lossy()
            .into_owned()
    };

    let fuzzy = req.fuzzy;
    let case_sensitive = req.case_sensitive;
    let folders_only = req.folders_only;
    let backend = match req.backend {
        1 => Backend::LiveAll,
        _ => Backend::Indexed,
    };
    let max_results = req.max_results as usize;

    let cancelled = Arc::new(AtomicBool::new(false));
    let cancelled_clone = Arc::clone(&cancelled);
    let callback_open = Arc::new(Mutex::new(true));
    let callback_open_for_task = Arc::clone(&callback_open);
    let user_data_raw = user_data as usize;

    let handle = TOKIO_RT.spawn(async move {
        let mut parsed = parse_query(&query_str);
        if folders_only {
            parsed.type_filter = crate::matching::TypeFilter::Dir;
        }

        if backend == Backend::Indexed
            && query_str.trim().is_empty()
            && !folders_only
            && max_results > 0
            && !hdd_index::is_in_memory_index_loaded()
        {
            let mut loading = INITIAL_INDEX_LOADING.subscribe();
            let snapshot = tokio::task::spawn_blocking(move || {
                let start = Instant::now();
                let (items, total_matched) =
                    recent_index_results(&hdd_index::configured_db_path()?, max_results)?;
                Some(ResultBatch {
                    total_matched,
                    items,
                    elapsed_sec: start.elapsed().as_secs_f64(),
                    stale_ratio: 0.0,
                    warning: None,
                    is_preview: true,
                })
            })
            .await
            .ok()
            .flatten();
            if let Some(batch) = snapshot {
                dispatch_results_to_c(
                    batch,
                    callback,
                    user_data_raw as *mut c_void,
                    &callback_open_for_task,
                );
                let _ = loading.wait_for(|pending| !pending).await;
                if !hdd_index::is_in_memory_index_loaded() {
                    // The snapshot is still usable if the full arena load failed.
                    return;
                }
            }
        }

        // Warm-index fast path: the in-RAM arena already holds every path, so
        // spawning `fd` per keystroke would only add latency. The live-all
        // backend opts out and scans the filesystem instead; content queries
        // still stream because `rga` needs live candidates to read.
        let warm_index = backend == Backend::Indexed
            && hdd_index::is_in_memory_index_loaded()
            && parsed.content_pattern.is_none();

        let spec = SearchSpec {
            query: query_str.clone(),
            fuzzy,
            case_sensitive,
            type_filter: parsed.type_filter.clone(),
            tokens: parsed.tokens.clone(),
            basename_groups: parsed.basename_groups.clone(),
            extensions: parsed.extensions.clone(),
        };
        // Deliver the warm answer first, then merge a recent-entries scan for
        // the empty view. An existing file can change without its directory
        // mtime changing, and a folder can be copied in after the last crawl,
        // so the incremental directory sweep alone cannot find either. The
        // scan honours the folders-only toggle, so it also fills the recent
        // directory view from the live tree.
        let recent_spec = (warm_index && query_str.trim().is_empty()).then(|| spec.clone());

        if backend == Backend::LiveAll {
            run_live_fd_search(
                spec,
                max_results,
                callback,
                user_data_raw,
                &callback_open_for_task,
                &cancelled_clone,
            )
            .await;
            return;
        }

        let (paths_tx, paths_rx) = tokio::sync::mpsc::channel::<Vec<String>>(32);
        let stream_task = if warm_index {
            drop(paths_tx);
            None
        } else {
            // The live stream matches whole paths, so the basename groups are
            // just more tokens to hand to fd.
            let mut stream_spec = spec.clone();
            for group in &stream_spec.basename_groups {
                stream_spec.tokens.extend(group.iter().cloned());
            }
            Some(tokio::spawn(async move {
                stream_search_paths(stream_spec, backend, paths_tx).await
            }))
        };

        let cancel_flag = Arc::clone(&cancelled_clone);
        let cancel_for_thread = Arc::clone(&cancel_flag);
        let content_pattern = parsed.content_pattern.clone();

        let (results, total_matches, stale_ratio, warning, elapsed_sec) =
            tokio::task::spawn_blocking(move || {
                let start = Instant::now();
                let (res, total, stale, warn) = execute_search_pipeline(
                    paths_rx,
                    spec,
                    backend,
                    content_pattern,
                    max_results,
                    &cancel_for_thread,
                );
                (res, total, stale, warn, start.elapsed().as_secs_f64())
            })
            .await
            .unwrap_or_default();

        let stream_warning = match stream_task {
            Some(task) => task.await.ok().flatten(),
            None => None,
        };
        let warning = warning.or(stream_warning);

        if cancel_flag.load(Ordering::Relaxed) {
            return;
        }

        let warm_snapshot = recent_spec
            .as_ref()
            .map(|_| (results.clone(), total_matches));

        dispatch_results_to_c(
            ResultBatch {
                items: results,
                total_matched: total_matches,
                stale_ratio,
                elapsed_sec,
                warning,
                is_preview: recent_spec.is_some(),
            },
            callback,
            user_data_raw as *mut c_void,
            &callback_open_for_task,
        );

        if let (Some(spec), Some((warm_items, warm_total))) = (recent_spec, warm_snapshot) {
            let (tx, rx) = tokio::sync::mpsc::channel::<Vec<String>>(32);
            let stream_spec = spec.clone();
            let stream = tokio::spawn(async move {
                stream_search_paths(stream_spec, Backend::Indexed, tx).await
            });
            let cancel_for_scan = Arc::clone(&cancel_flag);
            let result = tokio::task::spawn_blocking(move || {
                let start = Instant::now();
                let (items, total_matched, stale_ratio, warning) =
                    merge_live_candidates_with_warm_snapshot(
                        rx,
                        spec,
                        max_results,
                        &cancel_for_scan,
                        warm_items,
                        warm_total,
                    );
                ResultBatch {
                    items,
                    total_matched,
                    stale_ratio,
                    warning,
                    elapsed_sec: start.elapsed().as_secs_f64(),
                    is_preview: false,
                }
            })
            .await;
            let stream_warning = stream.await.ok().flatten();
            if !cancel_flag.load(Ordering::Relaxed) {
                if let Ok(mut batch) = result {
                    batch.warning = batch.warning.or(stream_warning);
                    dispatch_results_to_c(
                        batch,
                        callback,
                        user_data_raw as *mut c_void,
                        &callback_open_for_task,
                    );
                }
            }
        }
    });

    let session = Box::new(EsSearchSession {
        cancelled,
        handle: Some(handle),
        callback_open,
    });
    Box::into_raw(session)
}

async fn run_live_fd_search(
    spec: SearchSpec,
    max_results: usize,
    callback: EsSearchCallback,
    user_data: usize,
    callback_open: &Mutex<bool>,
    cancelled: &Arc<AtomicBool>,
) {
    let roots = search::live_fd_roots().await;
    run_live_fd_search_roots(
        spec,
        max_results,
        callback,
        user_data,
        callback_open,
        cancelled,
        roots,
    )
    .await;
}

async fn run_live_fd_search_roots(
    spec: SearchSpec,
    max_results: usize,
    callback: EsSearchCallback,
    user_data: usize,
    callback_open: &Mutex<bool>,
    cancelled: &Arc<AtomicBool>,
    roots: Vec<String>,
) {
    let started = Instant::now();
    let pending = roots.clone();
    let candidate_count = Arc::new(AtomicUsize::new(0));
    let candidate_limit_hit = Arc::new(AtomicBool::new(false));
    let mut scans = tokio::task::JoinSet::new();

    for root in &roots {
        let root = root.clone();
        let scan_spec = spec.clone();
        let candidate_count = Arc::clone(&candidate_count);
        let candidate_limit_hit = Arc::clone(&candidate_limit_hit);
        let cancelled = Arc::clone(cancelled);
        scans.spawn(async move {
            let mut fd_tokens = scan_spec.tokens.clone();
            for group in &scan_spec.basename_groups {
                fd_tokens.extend(group.iter().cloned());
            }
            if scan_spec.fuzzy {
                fd_tokens.clear();
            }
            let matcher = Matcher::new(
                &scan_spec.query,
                scan_spec.tokens.clone(),
                scan_spec.basename_groups.clone(),
                scan_spec.fuzzy,
                scan_spec.case_sensitive,
            )
            .with_extensions(&scan_spec.extensions);
            let cmd = search::build_fd_all_cmd_for_root(
                &fd_tokens,
                !scan_spec.case_sensitive,
                &scan_spec.type_filter,
                &root,
            );

            let (tx, mut rx) = tokio::sync::mpsc::channel::<Vec<String>>(32);
            let scan = tokio::spawn(search::stream_capture_lines_unfiltered(cmd, 120, 2_000, tx));
            let mut paths = Vec::new();
            let mut seen = AHashSet::with_capacity(50_000);

            while let Some(chunk) = rx.recv().await {
                if cancelled.load(Ordering::Relaxed) {
                    break;
                }
                for path in chunk {
                    if candidate_count.load(Ordering::Relaxed) >= MAX_LIVE_CANDIDATES {
                        candidate_limit_hit.store(true, Ordering::Relaxed);
                        continue;
                    }
                    if !matcher.matches(&path) || !seen.insert(path.clone()) {
                        continue;
                    }
                    let reserved =
                        candidate_count.try_update(Ordering::Relaxed, Ordering::Relaxed, |count| {
                            (count < MAX_LIVE_CANDIDATES).then_some(count + 1)
                        });
                    if reserved.is_ok() {
                        paths.push(path);
                    } else {
                        candidate_limit_hit.store(true, Ordering::Relaxed);
                    }
                }
            }

            let incomplete = scan.await.unwrap_or(true);
            (root, paths, incomplete)
        });
    }

    if cancelled.load(Ordering::Relaxed) {
        scans.abort_all();
        return;
    }

    publish_live_fd_search_results(LiveFdSearchProgress {
        spec,
        max_results,
        callback,
        user_data,
        callback_open,
        cancelled,
        started,
        pending,
        candidate_limit_hit,
        scans,
    })
    .await;
}

struct LiveFdSearchProgress<'a> {
    spec: SearchSpec,
    max_results: usize,
    callback: EsSearchCallback,
    user_data: usize,
    callback_open: &'a Mutex<bool>,
    cancelled: &'a Arc<AtomicBool>,
    started: Instant,
    pending: Vec<String>,
    candidate_limit_hit: Arc<AtomicBool>,
    scans: tokio::task::JoinSet<(String, Vec<String>, bool)>,
}

async fn publish_live_fd_search_results(progress: LiveFdSearchProgress<'_>) {
    let LiveFdSearchProgress {
        spec,
        max_results,
        callback,
        user_data,
        callback_open,
        cancelled,
        started,
        mut pending,
        candidate_limit_hit,
        mut scans,
    } = progress;

    if cancelled.load(Ordering::Relaxed) {
        scans.abort_all();
        return;
    }

    dispatch_results_to_c(
        ResultBatch {
            items: Vec::new(),
            total_matched: 0,
            stale_ratio: 0.0,
            elapsed_sec: started.elapsed().as_secs_f64(),
            warning: live_fd_warning(&pending, &[], false),
            is_preview: false,
        },
        callback,
        user_data as *mut c_void,
        callback_open,
    );

    let mut failed_roots = Vec::new();
    let mut all_results = Vec::new();
    let mut visible_paths = AHashSet::new();
    let mut total_matched = 0usize;

    while let Some(joined) = scans.join_next().await {
        if cancelled.load(Ordering::Relaxed) {
            scans.abort_all();
            return;
        }

        let (root, paths, incomplete) = match joined {
            Ok(result) => result,
            Err(_) => {
                failed_roots.push("an unknown filesystem".to_string());
                continue;
            }
        };
        pending.retain(|pending_root| pending_root != &root);
        if incomplete {
            failed_roots.push(root.clone());
        }

        let (tx, rx) = tokio::sync::mpsc::channel::<Vec<String>>(32);
        let pipeline_spec = spec.clone();
        let pipeline_cancelled = Arc::clone(cancelled);
        let pipeline = tokio::task::spawn_blocking(move || {
            let (items, total, stale, warning) = execute_search_pipeline(
                rx,
                pipeline_spec,
                Backend::LiveAll,
                None,
                max_results,
                &pipeline_cancelled,
            );
            (items, total, stale, warning)
        });
        for chunk in paths.chunks(2_000) {
            if tx.send(chunk.to_vec()).await.is_err() {
                break;
            }
        }
        drop(tx);

        let (items, root_total, _stale, pipeline_warning) = pipeline.await.unwrap_or_default();
        total_matched = total_matched.saturating_add(root_total);
        for item in items {
            if visible_paths.insert(item.full_path.clone()) {
                all_results.push(item);
            }
        }
        rank_results(&mut all_results, max_results);

        if pipeline_warning.is_some() {
            candidate_limit_hit.store(true, Ordering::Relaxed);
        }
        if cancelled.load(Ordering::Relaxed) {
            scans.abort_all();
            return;
        }

        dispatch_results_to_c(
            ResultBatch {
                items: all_results.clone(),
                total_matched,
                stale_ratio: 0.0,
                elapsed_sec: started.elapsed().as_secs_f64(),
                warning: live_fd_warning(
                    &pending,
                    &failed_roots,
                    candidate_limit_hit.load(Ordering::Relaxed),
                ),
                is_preview: false,
            },
            callback,
            user_data as *mut c_void,
            callback_open,
        );
    }

    if cancelled.load(Ordering::Relaxed) {
        return;
    }

    dispatch_results_to_c(
        ResultBatch {
            items: all_results,
            total_matched,
            stale_ratio: 0.0,
            elapsed_sec: started.elapsed().as_secs_f64(),
            warning: live_fd_warning(
                &pending,
                &failed_roots,
                candidate_limit_hit.load(Ordering::Relaxed),
            ),
            is_preview: false,
        },
        callback,
        user_data as *mut c_void,
        callback_open,
    );
}

fn live_fd_warning(
    pending: &[String],
    failed: &[String],
    candidate_limit_hit: bool,
) -> Option<String> {
    let mut warnings = Vec::new();
    if !pending.is_empty() {
        let roots = pending
            .iter()
            .map(|root| crate::path_identity::display_path(root))
            .collect::<Vec<_>>()
            .join(", ");
        warnings.push(format!(
            "Live fd is still searching these disks; their results are not shown yet: {roots}."
        ));
    }
    if !failed.is_empty() {
        let roots = failed
            .iter()
            .map(|root| crate::path_identity::display_path(root))
            .collect::<Vec<_>>()
            .join(", ");
        warnings.push(format!("Live fd could not fully search: {roots}."));
    }
    if candidate_limit_hit {
        warnings.push(format!(
            "Search reached the {MAX_LIVE_CANDIDATES}-candidate limit; refine the query for complete results."
        ));
    }
    (!warnings.is_empty()).then(|| warnings.join(" "))
}

/// Everything one search reports back, kept together so the delivery call does
/// not take a field per argument.
struct ResultBatch {
    items: Vec<PipelineResult>,
    total_matched: usize,
    stale_ratio: f32,
    elapsed_sec: f64,
    warning: Option<String>,
    is_preview: bool,
}

fn dispatch_results_to_c(
    batch: ResultBatch,
    callback: EsSearchCallback,
    user_data: *mut c_void,
    callback_open: &Mutex<bool>,
) {
    let ResultBatch {
        items,
        total_matched,
        stale_ratio,
        elapsed_sec,
        warning,
        is_preview,
    } = batch;
    let mut c_strings: Vec<(CString, CString, CString, CString)> = Vec::with_capacity(items.len());
    let mut raw_paths: Vec<Vec<u8>> = Vec::with_capacity(items.len());
    let mut c_items: Vec<EsResultItem> = Vec::with_capacity(items.len());

    for item in items {
        let raw_path = crate::path_identity::decode_bytes(&item.full_path);
        let full_path =
            CString::new(crate::path_identity::display_path(&item.full_path)).unwrap_or_default();
        let name = CString::new(crate::path_identity::display_path(&item.name)).unwrap_or_default();
        let dir = CString::new(crate::path_identity::display_path(&item.dir)).unwrap_or_default();
        let symlink = CString::new(crate::path_identity::display_path(&item.symlink_target))
            .unwrap_or_default();

        c_items.push(EsResultItem {
            full_path: full_path.as_ptr(),
            name: name.as_ptr(),
            dir: dir.as_ptr(),
            symlink_target: symlink.as_ptr(),
            size_bytes: item.size_bytes,
            mtime_sec: item.mtime_sec,
            sort_time_sec: item.sort_time_sec,
            kind: item.kind.to_i32(),
            dolphin_status: item.dolphin_status as i32,
            is_dir: item.is_dir,
            deprioritized: item.deprioritized,
            match_priority: item.match_priority,
            full_path_bytes: std::ptr::null(),
            full_path_bytes_len: raw_path.len(),
        });

        c_strings.push((full_path, name, dir, symlink));
        raw_paths.push(raw_path);
    }
    for (c_item, raw_path) in c_items.iter_mut().zip(&raw_paths) {
        c_item.full_path_bytes = raw_path.as_ptr();
    }

    let c_warning = warning.and_then(|w| CString::new(w).ok());
    let payload = EsSearchResultPayload {
        items: c_items.as_ptr(),
        count: c_items.len(),
        total_matched,
        elapsed_sec,
        stale_ratio,
        warning_message: c_warning
            .as_ref()
            .map(|w| w.as_ptr())
            .unwrap_or(std::ptr::null()),
        is_preview,
    };

    with_callback_gate(callback_open, || callback(&payload, user_data));
}

/// # Safety
/// `session` must be null or a live pointer returned by `es_search_start` that
/// has not been freed.
#[no_mangle]
pub unsafe extern "C" fn es_search_cancel(session: *mut EsSearchSession) {
    if session.is_null() {
        return;
    }
    unsafe {
        let s = &*session;
        s.cancelled.store(true, Ordering::Relaxed);
        if let Some(ref h) = s.handle {
            h.abort();
        }
    }
    kill_all_children();
}

#[no_mangle]
/// Cancels the session and releases its handle. Returns without waiting for
/// search work to finish, but waits for any callback already using `user_data`;
/// callbacks that have not started are suppressed before this returns.
///
/// # Safety
/// `session` must be a pointer returned by `es_search_start` that has not been
/// freed, and must not be used again afterwards.
pub unsafe extern "C" fn es_search_free(session: *mut EsSearchSession) {
    if !session.is_null() {
        unsafe {
            let s = Box::from_raw(session);
            s.cancelled.store(true, Ordering::Relaxed);
            if let Some(ref h) = s.handle {
                h.abort();
            }
            let mut callback_open = s
                .callback_open
                .lock()
                .unwrap_or_else(|poisoned| poisoned.into_inner());
            *callback_open = false;
        }
    }
}

/// Tells the core that `count` paths at `paths` are gone, so the warm arena
/// stops offering them before its background sweep reaches their directory.
/// Used by the GUI right after it moves a selection to the trash.
///
/// # Safety
/// `paths` must hold `count` readable NUL-terminated strings, or be null.
#[no_mangle]
pub unsafe extern "C" fn es_report_removed_paths(paths: *const *const c_char, count: usize) {
    if paths.is_null() {
        return;
    }
    let mut removed: Vec<String> = Vec::with_capacity(count);
    for index in 0..count {
        let raw = unsafe { *paths.add(index) };
        if raw.is_null() {
            continue;
        }
        let path = unsafe { CStr::from_ptr(raw) }.to_string_lossy();
        removed.push(crate::path_identity::encode_text(&path));
    }
    search::record_paths_removed(&removed);
}

/// Length-delimited byte-safe variant of [`es_report_removed_paths`]. The
/// slices are canonical POSIX path bytes without NUL terminators.
///
/// # Safety
/// `paths` and `lengths` must each point to `count` readable entries (or be
/// null). Every non-null path pointer must address `lengths[i]` readable bytes.
#[no_mangle]
pub unsafe extern "C" fn es_report_removed_paths_bytes(
    paths: *const *const u8,
    lengths: *const usize,
    count: usize,
) {
    if paths.is_null() || lengths.is_null() {
        return;
    }
    let mut removed = Vec::with_capacity(count);
    for index in 0..count {
        let raw = unsafe { *paths.add(index) };
        let len = unsafe { *lengths.add(index) };
        if raw.is_null() {
            continue;
        }
        let bytes = unsafe { std::slice::from_raw_parts(raw, len) };
        removed.push(crate::path_identity::encode_bytes(bytes));
    }
    search::record_paths_removed(&removed);
}

/// # Safety
/// `error_out` must be null or point to writable storage; a string it receives
/// must later be released with `es_string_free`.
#[no_mangle]
pub unsafe extern "C" fn es_index_hdd(error_out: *mut *mut c_char) -> bool {
    unsafe { run_index_hdd(error_out, true) }
}

/// Same crawl for the one-shot indexer process.
///
/// That process exits as soon as this returns, so building the query arena
/// would allocate the whole index (and its resident text) for nothing. A
/// running GUI picks the new rows up on its own reload schedule.
///
/// # Safety
/// As [`es_index_hdd`].
#[no_mangle]
pub unsafe extern "C" fn es_index_hdd_without_arena(error_out: *mut *mut c_char) -> bool {
    unsafe { run_index_hdd(error_out, false) }
}

unsafe fn run_index_hdd(error_out: *mut *mut c_char, reload_arena: bool) -> bool {
    let db_path = match hdd_index::configured_db_path() {
        Some(p) => p,
        None => {
            if !error_out.is_null() {
                unsafe {
                    *error_out = CString::new("HDD index path not configured in settings")
                        .unwrap()
                        .into_raw();
                }
            }
            return false;
        }
    };

    let crawled = if reload_arena {
        hdd_index::crawl_all_roots(&db_path)
    } else {
        hdd_index::crawl_all_roots_without_arena(&db_path)
    };
    match crawled {
        Ok(results) => match hdd_index::crawl_partial_summary(&results) {
            None => true,
            Some(message) => {
                if !error_out.is_null() {
                    unsafe {
                        *error_out = CString::new(message).unwrap_or_default().into_raw();
                    }
                }
                false
            }
        },
        Err(e) => {
            if !error_out.is_null() {
                unsafe {
                    *error_out = CString::new(e).unwrap_or_default().into_raw();
                }
            }
            false
        }
    }
}

#[no_mangle]
pub extern "C" fn es_in_memory_index_len() -> usize {
    hdd_index::in_memory_index_len()
}

#[no_mangle]
pub extern "C" fn es_is_hdd_stale() -> bool {
    // This flag is specifically about configured HDDs that are mounted now.
    // Overall crawl coverage has separate search warnings and can be incomplete
    // for unrelated roots such as home or /tmp.
    !hdd_index::stale_hdd_roots(Duration::from_secs(2 * 60 * 60)).is_empty()
}

#[no_mangle]
pub extern "C" fn es_config_get_json() -> *mut c_char {
    let cfg = search::get_config();
    let json = serde_json::to_string_pretty(&cfg).unwrap_or_else(|_| "{}".to_string());
    CString::new(json).unwrap_or_default().into_raw()
}

/// # Safety
/// `json_str` must be a readable NUL-terminated string, and `error_out` must be
/// null or point to writable storage whose string is freed with
/// `es_string_free`.
#[no_mangle]
pub unsafe extern "C" fn es_config_set_json(
    json_str: *const c_char,
    error_out: *mut *mut c_char,
) -> bool {
    if json_str.is_null() {
        return false;
    }
    let c_str = unsafe { CStr::from_ptr(json_str) };
    let s = c_str.to_string_lossy();
    match search::load_config_from_str(&s) {
        Ok(new_cfg) => {
            search::update_config(new_cfg.clone());
            if let Err(e) = search::save_config(&new_cfg) {
                if !error_out.is_null() {
                    unsafe {
                        *error_out = CString::new(e).unwrap_or_default().into_raw();
                    }
                }
                return false;
            }
            true
        }
        Err(e) => {
            if !error_out.is_null() {
                unsafe {
                    *error_out = CString::new(e.to_string()).unwrap_or_default().into_raw();
                }
            }
            false
        }
    }
}

/// # Safety
/// `query` must be a readable NUL-terminated string, and `error_out` must be
/// null or point to writable storage whose string is freed with
/// `es_string_free`.
#[no_mangle]
pub unsafe extern "C" fn es_remember_query(
    query: *const c_char,
    error_out: *mut *mut c_char,
) -> bool {
    if query.is_null() {
        return false;
    }
    let c_str = unsafe { CStr::from_ptr(query) };
    match search::remember_query(&c_str.to_string_lossy()) {
        Ok(()) => true,
        Err(e) => {
            if !error_out.is_null() {
                unsafe {
                    *error_out = CString::new(e).unwrap_or_default().into_raw();
                }
            }
            false
        }
    }
}

/// # Safety
/// `s` must be null or a string this module handed out with `into_raw`, and it
/// must be freed exactly once.
#[no_mangle]
pub unsafe extern "C" fn es_string_free(s: *mut c_char) {
    if !s.is_null() {
        unsafe {
            let _ = CString::from_raw(s);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::dolphin_status::DolphinStatus;
    use std::sync::mpsc;
    use std::thread;

    #[derive(Default)]
    struct CapturedProgress {
        batches: Vec<(Vec<String>, Option<String>)>,
        progress_tx: Option<tokio::sync::mpsc::UnboundedSender<(Vec<String>, Option<String>)>>,
    }

    extern "C" fn capture_progress(payload: *const EsSearchResultPayload, user_data: *mut c_void) {
        let payload = unsafe { &*payload };
        let items = unsafe { std::slice::from_raw_parts(payload.items, payload.count) };
        let paths = items
            .iter()
            .map(|item| {
                unsafe { CStr::from_ptr(item.full_path) }
                    .to_string_lossy()
                    .into_owned()
            })
            .collect();
        let warning = if payload.warning_message.is_null() {
            None
        } else {
            Some(
                unsafe { CStr::from_ptr(payload.warning_message) }
                    .to_string_lossy()
                    .into_owned(),
            )
        };
        let captured = unsafe { &mut *(user_data as *mut CapturedProgress) };
        let batch = (paths, warning);
        captured.batches.push(batch.clone());
        if let Some(progress_tx) = &captured.progress_tx {
            let _ = progress_tx.send(batch);
        }
    }

    #[test]
    fn live_fd_progress_warning_names_pending_mounts_and_clears_when_done() {
        let warning = live_fd_warning(
            &[
                "/mnt/slow-disk".to_string(),
                "/run/media/user/backup".to_string(),
            ],
            &[],
            false,
        )
        .unwrap();
        assert!(warning.contains("/mnt/slow-disk"), "{warning}");
        assert!(warning.contains("/run/media/user/backup"), "{warning}");
        assert!(warning.contains("not shown yet"), "{warning}");

        assert_eq!(live_fd_warning(&[], &[], false), None);
    }

    #[tokio::test]
    async fn live_fd_search_publishes_each_completed_mount_while_the_other_is_pending() {
        let first_root = tempfile::tempdir_in("/dev/shm").unwrap();
        let second_root = tempfile::tempdir_in("/dev/shm").unwrap();
        let first_path = first_root.path().join("live-parallel-first.txt");
        let second_path = second_root.path().join("live-parallel-second.txt");
        std::fs::write(&first_path, b"first").unwrap();
        std::fs::write(&second_path, b"second").unwrap();

        let roots = vec![
            first_root.path().to_string_lossy().into_owned(),
            second_root.path().to_string_lossy().into_owned(),
        ];
        let first_path = first_path.to_string_lossy().into_owned();
        let second_path = second_path.to_string_lossy().into_owned();
        let (release_slow_scan, slow_scan_released) = tokio::sync::oneshot::channel();
        let mut scans = tokio::task::JoinSet::new();
        let fast_root = roots[0].clone();
        let fast_path = first_path.clone();
        scans.spawn(async move { (fast_root, vec![fast_path], false) });
        let slow_root = roots[1].clone();
        let slow_path = second_path.clone();
        scans.spawn(async move {
            let _ = slow_scan_released.await;
            (slow_root, vec![slow_path], false)
        });

        let (progress_tx, mut progress_rx) = tokio::sync::mpsc::unbounded_channel();
        let mut captured = Box::new(CapturedProgress {
            progress_tx: Some(progress_tx),
            ..CapturedProgress::default()
        });
        let user_data = &mut *captured as *mut CapturedProgress as usize;
        let search_roots = roots.clone();
        let publish = tokio::spawn(async move {
            let callback_open = Mutex::new(true);
            let cancelled = Arc::new(AtomicBool::new(false));
            publish_live_fd_search_results(LiveFdSearchProgress {
                spec: SearchSpec {
                    query: "live-parallel".to_string(),
                    fuzzy: false,
                    case_sensitive: false,
                    type_filter: crate::matching::TypeFilter::File,
                    tokens: vec!["live-parallel".to_string()],
                    basename_groups: Vec::new(),
                    extensions: Vec::new(),
                },
                max_results: 20,
                callback: capture_progress,
                user_data,
                callback_open: &callback_open,
                cancelled: &cancelled,
                started: Instant::now(),
                pending: search_roots,
                candidate_limit_hit: Arc::new(AtomicBool::new(false)),
                scans,
            })
            .await;
            captured.batches
        });

        let (initial_paths, initial_warning) = progress_rx.recv().await.unwrap();
        assert!(initial_paths.is_empty());
        let initial_warning = initial_warning.as_deref().unwrap();
        for root in &roots {
            assert!(initial_warning.contains(root), "{initial_warning}");
        }

        let (partial_paths, partial_warning) = progress_rx.recv().await.unwrap();
        assert_eq!(partial_paths, vec![first_path.clone()]);
        let partial_warning = partial_warning.as_deref().unwrap();
        assert!(partial_warning.contains(&roots[1]), "{partial_warning}");
        assert!(!partial_warning.contains(&roots[0]), "{partial_warning}");

        assert!(release_slow_scan.send(()).is_ok());
        let batches = publish.await.unwrap();
        let (final_paths, final_warning) = batches.last().unwrap();
        assert_eq!(final_paths.len(), 2, "{final_paths:?}");
        assert!(final_paths.contains(&first_path));
        assert!(final_paths.contains(&second_path));
        assert!(final_warning.is_none());
    }

    #[test]
    fn callback_keeps_raw_path_identity_separate_from_lossy_display() {
        struct Captured {
            display: String,
            identity: Vec<u8>,
        }

        extern "C" fn capture(payload: *const EsSearchResultPayload, user_data: *mut c_void) {
            let captured = unsafe { &mut *(user_data as *mut Captured) };
            let payload = unsafe { &*payload };
            let item = unsafe { &*payload.items };
            captured.display = unsafe { CStr::from_ptr(item.full_path) }
                .to_string_lossy()
                .into_owned();
            captured.identity = unsafe {
                std::slice::from_raw_parts(item.full_path_bytes, item.full_path_bytes_len)
            }
            .to_vec();
        }

        let encoded_path = crate::path_identity::encode_bytes(b"/tmp/result-\xff.txt");
        let batch = ResultBatch {
            items: vec![PipelineResult {
                full_path: encoded_path,
                name: crate::path_identity::encode_bytes(b"result-\xff.txt").into(),
                dir: Arc::from("/tmp"),
                symlink_target: String::new(),
                size_bytes: 1,
                mtime_sec: 0,
                sort_time_sec: 0,
                kind: crate::pipeline::EntryKind::File,
                dolphin_status: DolphinStatus::Untracked,
                is_dir: false,
                deprioritized: false,
                match_priority: true,
            }],
            total_matched: 1,
            stale_ratio: 0.0,
            elapsed_sec: 0.0,
            warning: None,
            is_preview: false,
        };
        let mut captured = Captured {
            display: String::new(),
            identity: Vec::new(),
        };
        dispatch_results_to_c(
            batch,
            capture,
            (&mut captured as *mut Captured).cast(),
            &Mutex::new(true),
        );

        assert_eq!(captured.display, "/tmp/result-\u{fffd}.txt");
        assert_eq!(captured.identity, b"/tmp/result-\xff.txt");
    }

    #[test]
    fn byte_removal_api_preserves_non_utf8_identity() {
        let path = b"/tmp/removed-\xff.txt";
        let pointers = [path.as_ptr()];
        let lengths = [path.len()];
        unsafe {
            es_report_removed_paths_bytes(pointers.as_ptr(), lengths.as_ptr(), 1);
        }

        let encoded = crate::path_identity::encode_bytes(path);
        let removed: ahash::AHashSet<String> = search::live_removed_paths().into_iter().collect();
        assert!(search::path_is_removed(&encoded, &removed));
    }

    #[test]
    fn hdd_index_ffi_reports_partial_roots_and_keeps_healthy_progress() {
        struct RestoreConfigAndHome {
            config: search::Config,
            home: Option<std::ffi::OsString>,
        }
        impl Drop for RestoreConfigAndHome {
            fn drop(&mut self) {
                search::update_config(self.config.clone());
                if let Some(home) = &self.home {
                    std::env::set_var("HOME", home);
                } else {
                    std::env::remove_var("HOME");
                }
            }
        }

        let original_config = search::get_config();
        let restore = RestoreConfigAndHome {
            config: original_config.clone(),
            home: std::env::var_os("HOME"),
        };
        let home = tempfile::tempdir().unwrap();
        let second_root = tempfile::tempdir().unwrap();
        let db_dir = tempfile::tempdir().unwrap();
        std::env::set_var("HOME", home.path());
        std::fs::write(home.path().join("healthy.txt"), b"kept").unwrap();
        std::fs::write(second_root.path().join("reject.txt"), b"rejected").unwrap();

        let mut config = original_config;
        config.extra_roots.clear();
        config.follow_symlinks_roots.clear();
        config.hdd_roots = vec![second_root.path().to_string_lossy().into_owned()];
        config.exclude_patterns.clear();
        config.exclude_path_prefixes.clear();
        config.hdd_index_path = Some(db_dir.path().to_string_lossy().into_owned());
        search::update_config(config);

        let db_path = hdd_index::configured_db_path().unwrap();
        let conn = hdd_index::open_db(&db_path).unwrap();
        conn.execute_batch(
            "CREATE TRIGGER reject_fixture_row BEFORE INSERT ON hdd_files
             WHEN NEW.name = 'reject.txt'
             BEGIN SELECT RAISE(ABORT, 'injected fixture failure'); END;",
        )
        .unwrap();
        drop(conn);

        let mut error = std::ptr::null_mut();
        let success = unsafe { es_index_hdd(&mut error) };
        let message = if error.is_null() {
            String::new()
        } else {
            let message = unsafe { CStr::from_ptr(error) }
                .to_string_lossy()
                .into_owned();
            unsafe { es_string_free(error) };
            message
        };
        assert!(!success);
        assert!(message.contains("Partial crawl"), "{message}");
        assert!(message.contains("1/2 roots completed"), "{message}");

        let conn = hdd_index::open_db_readonly(&db_path).unwrap();
        let healthy_path = home.path().join("healthy.txt");
        let indexed: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
                  WHERE f.deleted = 0 AND d.path || '/' || f.name = ?1",
                [crate::path_identity::encode_os_path(&healthy_path)],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(
            indexed, 1,
            "healthy-root progress must survive a partial crawl"
        );
        let successful_roots: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM index_runs WHERE root = ?1 AND success = 1",
                [crate::path_identity::encode_os_path(home.path())],
                |row| row.get(0),
            )
            .unwrap();
        assert_eq!(successful_roots, 1);
        drop(conn);
        drop(restore);
    }

    /// The GUI hands over the whole trash selection in one call: a batch must be
    /// marshalled in full, or the trashed rows come back from the warm arena.
    #[test]
    fn reports_the_whole_removed_batch() {
        let paths = [
            CString::new("/tmp/es-ffi-demo/one.txt").unwrap(),
            CString::new("/tmp/es-ffi-demo/two.txt").unwrap(),
        ];
        let raw: Vec<*const c_char> = paths.iter().map(|p| p.as_ptr()).collect();

        unsafe {
            es_report_removed_paths(raw.as_ptr(), raw.len());
            es_report_removed_paths(std::ptr::null(), 3);
        }

        let removed: ahash::AHashSet<String> = search::live_removed_paths().into_iter().collect();
        for path in ["/tmp/es-ffi-demo/one.txt", "/tmp/es-ffi-demo/two.txt"] {
            assert!(search::path_is_removed(path, &removed), "{path} missing");
        }
    }

    /// The GUI's window focus events drive the flag the background loops poll;
    /// a round trip must be visible to them.
    #[test]
    fn ui_active_flag_round_trips() {
        let previous = ui_is_active();
        es_set_ui_active(false);
        assert!(!ui_is_active());
        es_set_ui_active(true);
        assert!(ui_is_active());
        es_set_ui_active(previous);
    }

    #[test]
    fn closing_search_waits_for_callback_before_user_data_can_be_freed() {
        let callback_open = Arc::new(Mutex::new(true));
        let callback_gate = Arc::clone(&callback_open);
        let gate_after_free = Arc::clone(&callback_open);
        let user_data = Arc::new(AtomicBool::new(false));
        let callback_user_data = Arc::clone(&user_data);
        let (entered_tx, entered_rx) = mpsc::channel();
        let (resume_tx, resume_rx) = mpsc::channel();
        let callback = thread::spawn(move || {
            let started = with_callback_gate(&callback_gate, || {
                entered_tx.send(()).unwrap();
                resume_rx.recv().unwrap();
                callback_user_data.store(true, Ordering::Release);
            });
            assert!(started);
        });
        entered_rx.recv().unwrap();

        let cancelled = Arc::new(AtomicBool::new(false));
        let session = Box::into_raw(Box::new(EsSearchSession {
            cancelled: Arc::clone(&cancelled),
            handle: None,
            callback_open,
        }));
        let (closed_tx, closed_rx) = mpsc::channel();
        let session_address = session as usize;
        let closer = thread::spawn(move || {
            unsafe { es_search_free(session_address as *mut EsSearchSession) };
            closed_tx.send(()).unwrap();
        });

        // `free` sets cancellation before it waits on the callback mutex. Wait
        // for that externally visible transition, with a bound in case the
        // closer thread fails before reaching the FFI function.
        let deadline = Instant::now() + Duration::from_secs(2);
        while !cancelled.load(Ordering::Acquire) {
            assert!(Instant::now() < deadline, "free did not start in time");
            thread::sleep(Duration::from_millis(1));
        }
        assert!(matches!(
            closed_rx.recv_timeout(Duration::from_millis(20)),
            Err(mpsc::RecvTimeoutError::Timeout)
        ));

        resume_tx.send(()).unwrap();
        closed_rx.recv_timeout(Duration::from_secs(2)).unwrap();
        callback.join().unwrap();
        closer.join().unwrap();

        assert!(user_data.load(Ordering::Acquire));
        assert!(!with_callback_gate(&gate_after_free, || panic!(
            "callback ran after es_search_free"
        )));
    }
}
