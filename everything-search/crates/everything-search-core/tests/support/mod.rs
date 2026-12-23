//! Fixture sandbox shared by the end-to-end completeness tests.
//!
//! Every fixture lives under `/dev/shm` (tmpfs) and `HOME`, `XDG_*` point
//! there too, so the suite neither writes to the SSD nor reads the developer's
//! real configuration, index or home tree. The search core keeps its
//! configuration, query caches and warm arena in process-global state, so each
//! test takes [`global_lock`] before creating a sandbox.

#![allow(dead_code)]

use std::ffi::OsString;
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Mutex, MutexGuard};

use everything_search_core::hdd_index;
use everything_search_core::matching::{parse_query, TypeFilter};
use everything_search_core::path_identity;
use everything_search_core::pipeline::{execute_search_pipeline, stream_search_paths, SearchSpec};
use everything_search_core::search::{self, Backend, Config};

static GLOBAL_LOCK: Mutex<()> = Mutex::new(());
static SANDBOX_COUNTER: AtomicUsize = AtomicUsize::new(0);

/// Serialize tests that mutate the core's process-global configuration.
pub fn global_lock() -> MutexGuard<'static, ()> {
    GLOBAL_LOCK
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
}

/// The tmpfs the fixtures must live on. `/dev/shm` is a tmpfs on every Linux
/// system this suite runs on; the fallback keeps it runnable elsewhere.
fn fixture_root() -> PathBuf {
    let shm = PathBuf::from("/dev/shm");
    if shm.is_dir() {
        return shm;
    }
    std::env::temp_dir()
}

#[derive(Debug, Clone)]
pub struct Options {
    pub fuzzy: bool,
    pub case_sensitive: bool,
    pub type_filter: Option<TypeFilter>,
    pub limit: usize,
    pub backend: Backend,
    pub content_pattern: Option<String>,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            fuzzy: false,
            case_sensitive: false,
            type_filter: None,
            limit: 1000,
            backend: Backend::Indexed,
            content_pattern: None,
        }
    }
}

#[derive(Debug, Default)]
pub struct Outcome {
    pub paths: Vec<String>,
    pub total: usize,
    pub stale_ratio: f32,
    pub warning: Option<String>,
}

impl Outcome {
    pub fn contains(&self, path: &Path) -> bool {
        let encoded = path_identity::encode_os_path(path);
        self.paths.contains(&encoded)
    }

    pub fn missing(&self, path: &Path) -> String {
        format!(
            "{} was skipped; {} results (total {}): {:?}",
            path.display(),
            self.paths.len(),
            self.total,
            self.paths
                .iter()
                .map(|path| path_identity::display_path(path))
                .collect::<Vec<_>>()
        )
    }

    pub fn contains_name(&self, name: &str) -> bool {
        self.paths
            .iter()
            .any(|path| path_identity::display_path(path).ends_with(name))
    }
}

pub struct Sandbox {
    pub base: PathBuf,
    pub home: PathBuf,
    pub db_path: PathBuf,
    previous: Config,
    previous_env: Vec<(&'static str, Option<OsString>)>,
}

impl Sandbox {
    /// A fresh home tree, XDG directories and warm-index database on tmpfs.
    pub fn new(name: &str) -> Self {
        let counter = SANDBOX_COUNTER.fetch_add(1, Ordering::Relaxed);
        let base = fixture_root().join(format!(
            "everything-search-tests/{}-{}-{name}",
            std::process::id(),
            counter
        ));
        let home = base.join("home");
        let xdg_config = base.join("xdg/config");
        let xdg_cache = base.join("xdg/cache");
        let xdg_data = base.join("xdg/data");
        for directory in [&home, &xdg_config, &xdg_cache, &xdg_data] {
            std::fs::create_dir_all(directory).expect("create fixture directory");
        }

        let env = [
            ("HOME", home.as_os_str().to_owned()),
            ("XDG_CONFIG_HOME", xdg_config.as_os_str().to_owned()),
            ("XDG_CACHE_HOME", xdg_cache.as_os_str().to_owned()),
            ("XDG_DATA_HOME", xdg_data.as_os_str().to_owned()),
            ("XDG_STATE_HOME", base.join("xdg/state").into_os_string()),
            ("TMPDIR", base.join("tmp").into_os_string()),
        ];
        let mut previous_env = Vec::with_capacity(env.len());
        for (key, value) in env {
            previous_env.push((key, std::env::var_os(key)));
            std::env::set_var(key, value);
        }
        std::fs::create_dir_all(base.join("tmp")).expect("create fixture tmp");

        let previous = search::get_config();
        let db_path = base.join("warm-index/hdd_index.db");
        std::fs::create_dir_all(db_path.parent().unwrap()).unwrap();
        let sandbox = Self {
            base,
            home,
            db_path,
            previous,
            previous_env,
        };
        sandbox.write_config(|config| {
            config.extra_roots.clear();
            config.exclude_patterns.clear();
            config.excluded_editor_extensions.clear();
            config.exclude_path_prefixes.clear();
            config.follow_symlinks_roots.clear();
            config.hdd_roots.clear();
            config.query_history.clear();
            config.deprioritized_folder_names.clear();
            // A fixed freshness window: the fixtures' ctimes are "now", the
            // copied files' mtimes are old, and the machine's boot time must
            // not decide whether they count as recent.
            config.fd_changed_within = Some("7d".to_string());
            config.hdd_index_path = Some(
                sandbox
                    .base
                    .join("warm-index")
                    .to_string_lossy()
                    .into_owned(),
            );
        });
        sandbox
    }

    fn write_config(&self, mutate: impl FnOnce(&mut Config)) {
        let mut config = search::get_config();
        mutate(&mut config);
        search::update_config(config);
    }

    pub fn config(&self) -> Config {
        search::get_config()
    }

    pub fn config_mut(&self, mutate: impl FnOnce(&mut Config)) {
        self.write_config(mutate);
    }

    pub fn path(&self, relative: &str) -> PathBuf {
        self.home.join(relative)
    }

    /// A fixture file with arbitrary bytes, e.g. a generated PDF.
    pub fn write_raw(&self, relative: &str, contents: &[u8]) -> PathBuf {
        let path = self.path(relative);
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent).expect("create fixture parent");
        }
        std::fs::write(&path, contents).expect("write fixture file");
        path
    }

    /// A UTF-8 fixture file in the home tree.
    pub fn write(&self, relative: &str, contents: &str) -> PathBuf {
        let path = self.path(relative);
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent).expect("create fixture parent");
        }
        std::fs::write(&path, contents).expect("write fixture file");
        path
    }

    /// A fixture file whose name is not valid UTF-8.
    pub fn write_bytes(&self, relative: &[u8], contents: &str) -> PathBuf {
        let path = self
            .home
            .join(Path::new(std::ffi::OsStr::from_bytes(relative)));
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent).expect("create fixture parent");
        }
        std::fs::write(&path, contents).expect("write fixture file");
        path
    }

    pub fn mkdir(&self, relative: &str) -> PathBuf {
        let path = self.path(relative);
        std::fs::create_dir_all(&path).expect("create fixture directory");
        path
    }

    pub fn symlink(&self, target: impl AsRef<Path>, relative: &str) -> PathBuf {
        let path = self.path(relative);
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent).unwrap();
        }
        std::os::unix::fs::symlink(target, &path).expect("create fixture symlink");
        path
    }

    /// Crawls the fixture home into the sandbox database and loads the warm
    /// arena, exactly as a rebuild from the GUI would.
    pub fn index(&self) {
        let config = search::get_config();
        let conn = hdd_index::open_db(&self.db_path).expect("open fixture index");
        hdd_index::crawl_root_with_excludes(
            &conn,
            &self.home.to_string_lossy(),
            &config.exclude_patterns,
            &config.exclude_path_prefixes,
        )
        .expect("crawl fixture home");
        drop(conn);
        hdd_index::reload_in_memory_index(&self.db_path);
    }

    /// Runs the whole search path the FFI layer runs: the candidate stream
    /// (`fd`, the newest-files scan or the saved index) followed by the
    /// matcher/stat/merge pipeline.
    pub fn search(&self, query: &str, options: &Options) -> Outcome {
        let mut parsed = parse_query(query);
        if let Some(type_filter) = &options.type_filter {
            parsed.type_filter = type_filter.clone();
        }
        let spec = SearchSpec {
            query: query.to_string(),
            fuzzy: options.fuzzy,
            case_sensitive: options.case_sensitive,
            type_filter: parsed.type_filter.clone(),
            tokens: parsed.tokens.clone(),
            basename_groups: parsed.basename_groups.clone(),
            extensions: parsed.extensions.clone(),
        };
        let backend = options.backend;
        let limit = options.limit;
        let content_pattern = options.content_pattern.clone();

        let runtime = tokio::runtime::Builder::new_multi_thread()
            .worker_threads(2)
            .enable_all()
            .build()
            .expect("search runtime");
        runtime.block_on(async move {
            let (tx, rx) = tokio::sync::mpsc::channel::<Vec<String>>(32);
            let stream_spec = spec.clone();
            let stream =
                tokio::spawn(async move { stream_search_paths(stream_spec, backend, tx).await });
            let cancelled = std::sync::Arc::new(AtomicBool::new(false));
            let cancelled_for_pipeline = std::sync::Arc::clone(&cancelled);
            let pipeline = tokio::task::spawn_blocking(move || {
                execute_search_pipeline(
                    rx,
                    spec,
                    backend,
                    content_pattern,
                    limit,
                    &cancelled_for_pipeline,
                )
            })
            .await
            .expect("join search pipeline");
            let stream_warning = stream.await.expect("join candidate stream");
            let (items, total, stale_ratio, pipeline_warning) = pipeline;
            Outcome {
                paths: items
                    .into_iter()
                    .map(|item| item.full_path)
                    .collect::<Vec<_>>(),
                total,
                stale_ratio,
                warning: pipeline_warning.or(stream_warning),
            }
        })
    }
}

impl Drop for Sandbox {
    fn drop(&mut self) {
        search::update_config(self.previous.clone());
        for (key, value) in self.previous_env.drain(..) {
            match value {
                Some(value) => std::env::set_var(key, value),
                None => std::env::remove_var(key),
            }
        }
        let _ = std::fs::remove_dir_all(&self.base);
    }
}
