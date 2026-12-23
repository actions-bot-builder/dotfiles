//! Benchmark: ctime-based recent-file search strategies.
//!
//! Compares three implementations that find files whose inode-change time
//! (ctime) falls within a given window — the mechanism used to catch files
//! that were *copied* with a preserved mtime:
//!
//! | Strategy          | Description |
//! |-------------------|-------------|
//! | `bfs`             | `bfs -O3 -ignore_readdir_race -cmin` (io_uring, parallel) |
//! | `find`            | GNU `find -O3 -ignore_readdir_race -cmin` (single-threaded) |
//! | `native_rayon`    | Pure-Rust rayon walker using `MetadataExt::ctime()` |
//!
//! # Running
//! ```bash
//! cargo bench -p everything-search-core
//! # HTML report: target/criterion/ctime_search/report/index.html
//! ```
//!
//! # Interpreting results
//! Results are measured on a **warm page-cache** (the OS has already loaded
//! directory entries from disk). This reflects the typical user experience
//! when searching repeatedly. For cold-cache results on spinning disks or
//! large NVMe arrays, `bfs` (io_uring) will show a larger advantage.

use criterion::{criterion_group, criterion_main, BenchmarkId, Criterion, Throughput};
use std::{
    path::Path,
    process::Command,
    time::{Duration, SystemTime, UNIX_EPOCH},
};
use tempfile::TempDir;

use everything_search_core::search::{
    build_find_ctime_cmd, run_capture_lines, search_newest_by_ctime,
};

// ── helpers ──────────────────────────────────────────────────────────────────

fn which_exists(name: &str) -> bool {
    Command::new("which")
        .arg(name)
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .status()
        .map(|s| s.success())
        .unwrap_or(false)
}

/// Create a synthetic directory tree:
/// `depth` levels, `width` sub-directories per level, `files` files per dir.
///
/// All files get mtime set to 2 years ago so fd's `--changed-within` would
/// NOT find them, but ctime remains recent (the inode was just created).
fn build_test_tree(base: &Path, depth: u32, width: u32, files: u32) -> u64 {
    if depth == 0 {
        return 0;
    }
    let mut count = 0u64;
    for d in 0..width {
        let dir = base.join(format!("d{d:03}"));
        std::fs::create_dir_all(&dir).unwrap();
        for f in 0..files {
            let file = dir.join(format!("f{f:04}.dat"));
            std::fs::write(&file, b"x").unwrap();
            // Preserve ancient mtime; ctime stays at now.
            let two_years_ago = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_secs() as i64
                - 2 * 365 * 24 * 3600;
            filetime::set_file_mtime(&file, filetime::FileTime::from_unix_time(two_years_ago, 0))
                .unwrap();
            count += 1;
        }
        count += build_test_tree(&dir, depth - 1, width, files);
    }
    count
}

// ── benchmark trees ──────────────────────────────────────────────────────────

struct BenchTree {
    _dir: TempDir, // keeps the directory alive for the lifetime of the bench
    roots: Vec<String>,
    file_count: u64,
    /// Number of minutes back to search (all files were just created, so 5
    /// minutes is more than enough to find every file via ctime).
    minutes: u64,
    /// Equivalent UNIX threshold for the native Rust walker.
    threshold_unix: i64,
}

impl BenchTree {
    /// Small tree: ~500 files in ~25 directories (3-level, width=5, 20 files)
    fn small() -> Self {
        Self::new("small", 3, 5, 20)
    }

    /// Large tree: ~5 000 files in ~125 directories (3-level, width=5, 40 files)
    fn large() -> Self {
        Self::new("large", 3, 5, 40)
    }

    fn new(_label: &str, depth: u32, width: u32, files: u32) -> Self {
        let dir = TempDir::new().expect("tempdir");
        let file_count = build_test_tree(dir.path(), depth, width, files);
        let roots = vec![dir.path().to_string_lossy().into_owned()];
        let minutes = 5u64;
        let threshold_unix = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_secs() as i64
            - (minutes as i64 * 60);
        BenchTree {
            _dir: dir,
            roots,
            file_count,
            minutes,
            threshold_unix,
        }
    }
}

// ── actual benchmarks ─────────────────────────────────────────────────────────

fn bench_ctime_search(c: &mut Criterion) {
    let rt = tokio::runtime::Builder::new_multi_thread()
        .enable_all()
        .build()
        .unwrap();

    for tree in [BenchTree::small(), BenchTree::large()] {
        let label = format!("{}files", tree.file_count);

        let mut group = c.benchmark_group(format!("ctime_search/{label}"));
        group.throughput(Throughput::Elements(tree.file_count));
        group.sample_size(20);
        group.measurement_time(Duration::from_secs(25));

        // ── bfs ────────────────────────────────────────────────────────────
        if which_exists("bfs") {
            group.bench_with_input(
                BenchmarkId::new("bfs", &label),
                &(&tree.roots, tree.minutes),
                |b, (roots, minutes)| {
                    b.iter(|| {
                        rt.block_on(async {
                            // Force bfs regardless of FIND_BINARY selection.
                            let mut cmd = tokio::process::Command::new("bfs");
                            cmd.args(["-O3", "-ignore_readdir_race"]);
                            cmd.args(*roots);
                            cmd.args(["-type", "f", "-cmin", &format!("-{minutes}"), "-print"]);
                            run_capture_lines(cmd, 30).await
                        })
                    })
                },
            );
        }

        // ── GNU find ───────────────────────────────────────────────────────
        group.bench_with_input(
            BenchmarkId::new("find", &label),
            &(&tree.roots, tree.minutes),
            |b, (roots, minutes)| {
                b.iter(|| {
                    rt.block_on(async {
                        let mut cmd = tokio::process::Command::new("find");
                        cmd.args(["-O3", "-ignore_readdir_race"]);
                        cmd.args(*roots);
                        cmd.args(["-type", "f", "-cmin", &format!("-{minutes}"), "-print"]);
                        run_capture_lines(cmd, 30).await
                    })
                })
            },
        );

        // ── native Rust rayon walker ───────────────────────────────────────
        group.bench_with_input(
            BenchmarkId::new("native_rayon", &label),
            &(&tree.roots, tree.threshold_unix),
            |b, (roots, threshold)| {
                b.iter(|| {
                    rt.block_on(async { search_newest_by_ctime(*threshold, roots.to_vec()).await })
                })
            },
        );

        // ── production path (build_find_ctime_cmd = bfs or find) ──────────
        group.bench_with_input(
            BenchmarkId::new("production_auto", &label),
            &(&tree.roots, tree.minutes),
            |b, (roots, minutes)| {
                b.iter(|| {
                    rt.block_on(async {
                        run_capture_lines(build_find_ctime_cmd(*minutes, roots), 30).await
                    })
                })
            },
        );

        group.finish();
    }
}

criterion_group!(benches, bench_ctime_search);
criterion_main!(benches);
