use criterion::{criterion_group, criterion_main, BenchmarkId, Criterion, Throughput};
use everything_search_core::dolphin_status::is_deprioritized_path;
use everything_search_core::hdd_index::{
    crawl_root_with_excludes, filter_hdd_results, open_db, query_hdd_index, HddQuery,
    HddTypeFilter, InMemIndex,
};
use everything_search_core::search::{CompiledExcludeHandle, Config};
use rusqlite::Connection;
use std::fs;
use tempfile::TempDir;

struct Fixture {
    _tree: TempDir,
    database: TempDir,
    root: String,
    files: u64,
}

impl Fixture {
    fn new(directories: u32, files_per_directory: u32) -> Self {
        let tree = tempfile::tempdir().expect("create tree");
        let mut files = 0;

        for directory in 0..directories {
            let path = tree.path().join(format!("directory-{directory:04}"));
            fs::create_dir_all(&path).expect("create directory");

            for file in 0..files_per_directory {
                fs::write(
                    path.join(format!("file-{file:05}-searchable.txt")),
                    b"benchmark data",
                )
                .expect("write fixture file");
                files += 1;
            }
        }

        Self {
            root: tree.path().to_string_lossy().into_owned(),
            _tree: tree,
            database: tempfile::tempdir().expect("create database directory"),
            files,
        }
    }

    fn database_path(&self) -> std::path::PathBuf {
        self.database.path().join("hddindex.db")
    }
}

fn seed_index(fixture: &Fixture) -> Connection {
    let connection = open_db(&fixture.database_path()).expect("open database");
    crawl_root_with_excludes(&connection, &fixture.root, &[], &[]).expect("seed index");
    connection
}

fn bench_hdd_index(c: &mut Criterion) {
    let fixture = Fixture::new(50, 100);
    let mut group = c.benchmark_group("hdd_index");
    group.throughput(Throughput::Elements(fixture.files));

    group.bench_with_input(
        BenchmarkId::new("full_crawl", fixture.files),
        &fixture,
        |bench, fixture| {
            bench.iter(|| {
                let connection = open_db(&fixture.database_path()).expect("open database");
                crawl_root_with_excludes(&connection, &fixture.root, &[], &[])
                    .expect("crawl fixture");
            });
        },
    );

    let connection = seed_index(&fixture);

    // SQLite fallback path (used only while the in-RAM arena is not loaded).
    // "file-00000" appears in every directory — 50 results out of 5 000.
    group.bench_with_input(
        BenchmarkId::new("query_token", fixture.files),
        &fixture,
        |bench, _| {
            bench.iter(|| {
                let rows = query_hdd_index(
                    &connection,
                    &HddQuery {
                        tokens: vec!["file-00000".to_owned()],
                        type_filter: HddTypeFilter::File,
                        limit: 100,
                    },
                );
                assert!(!rows.is_empty());
            });
        },
    );

    group.finish();
}

/// Documents how the SQLite fallback scales on a larger fixture
/// (500 directories × 20 files = 10 000 rows).
///
/// The arena answers normal keystrokes; this path only runs at cold start, so
/// its numbers are a floor, not the user-visible latency.
fn bench_hdd_query_scale(c: &mut Criterion) {
    // 500 dirs × 20 files = 10 000 rows — representative of a mid-size HDD mount.
    let fixture = Fixture::new(500, 20);
    let connection = seed_index(&fixture);

    let mut group = c.benchmark_group("hdd_index");
    group.throughput(Throughput::Elements(fixture.files));

    // Single-token substring query: matches ~20 files out of 10 000
    // (one per directory).
    group.bench_with_input(
        BenchmarkId::new("query_token_fts", fixture.files),
        &fixture,
        |bench, _| {
            bench.iter(|| {
                let rows = query_hdd_index(
                    &connection,
                    &HddQuery {
                        tokens: vec!["00000".to_owned()],
                        type_filter: HddTypeFilter::File,
                        limit: 100,
                    },
                );
                // "00000" appears in every directory as file-00000-searchable.txt
                assert!(!rows.is_empty());
            });
        },
    );

    // Multi-token query, matches ~20 files.
    group.bench_with_input(
        BenchmarkId::new("query_multi_token_fts", fixture.files),
        &fixture,
        |bench, _| {
            bench.iter(|| {
                let rows = query_hdd_index(
                    &connection,
                    &HddQuery {
                        tokens: vec!["directory-0001".to_owned(), "00000".to_owned()],
                        type_filter: HddTypeFilter::All,
                        limit: 50,
                    },
                );
                assert!(!rows.is_empty());
            });
        },
    );

    // Short token — regression guard for the LIKE path.
    group.bench_with_input(
        BenchmarkId::new("query_short_token_like", fixture.files),
        &fixture,
        |bench, _| {
            bench.iter(|| {
                let rows = query_hdd_index(
                    &connection,
                    &HddQuery {
                        tokens: vec!["rs".to_owned()],
                        type_filter: HddTypeFilter::File,
                        limit: 50,
                    },
                );
                // "rs" appears in "directory-XXXX" paths — may or may not match.
                let _ = rows;
            });
        },
    );

    group.finish();
}

/// Large-fixture benchmark: 500 dirs × 100 files = 50 000 rows.
/// Exercises the fallback at a scale representative of a mid-size HDD mount
/// (a 2 TB drive typically holds 500 k–2 M files).
/// The fixture is intentionally smaller than production data so the benchmark
/// finishes in a few seconds, but the scaling should be clear in the Criterion
/// HTML report when compared against `bench_hdd_query_scale` (10 000 rows).
fn bench_hdd_large_fixture(c: &mut Criterion) {
    let fixture = Fixture::new(500, 100); // 50 000 rows
    let connection = seed_index(&fixture);

    let mut group = c.benchmark_group("hdd_index");
    group.throughput(Throughput::Elements(fixture.files));

    let default_config = Config::default();
    let excludes = CompiledExcludeHandle::from_patterns(
        &default_config.exclude_patterns,
        &[
            "/proc".to_string(),
            "/sys".to_string(),
            "/var/cache".to_string(),
        ],
    );
    let deprioritized_names = default_config.deprioritized_folder_names;
    let arena = InMemIndex::load_from_db(&connection).expect("load arena");
    for (name, tokens) in [
        ("warm_empty", vec![]),
        ("warm_selective", vec!["file-00000".to_owned()]),
    ] {
        group.bench_function(name, |bench| {
            bench.iter(|| {
                let (rows, total) = arena.query_index_ranked_paths(
                    &tokens,
                    &[],
                    &[],
                    HddTypeFilter::All,
                    false,
                    false,
                    1000,
                    None,
                    |path| !excludes.is_excluded(path),
                    |path, _| (is_deprioritized_path(path, &deprioritized_names), true),
                );
                assert!(!rows.is_empty() && total >= rows.len());
            });
        });
    }

    // Selective query: "file-00000" appears once per directory (500 matches out of 50 000).
    group.bench_with_input(
        BenchmarkId::new("query_token_fts_50k", fixture.files),
        &fixture,
        |bench, _| {
            bench.iter(|| {
                let rows = query_hdd_index(
                    &connection,
                    &HddQuery {
                        tokens: vec!["00000".to_owned()],
                        type_filter: HddTypeFilter::File,
                        limit: 1000,
                    },
                );
                assert!(!rows.is_empty());
            });
        },
    );

    // Multi-token: narrows to ~1 file out of 50 000.
    group.bench_with_input(
        BenchmarkId::new("query_multi_token_fts_50k", fixture.files),
        &fixture,
        |bench, _| {
            bench.iter(|| {
                let rows = query_hdd_index(
                    &connection,
                    &HddQuery {
                        tokens: vec!["directory-0001".to_owned(), "00000".to_owned()],
                        type_filter: HddTypeFilter::All,
                        limit: 50,
                    },
                );
                assert!(!rows.is_empty());
            });
        },
    );

    // Empty-token query (returns all rows up to limit) — exercises sorttime-ordered scan.
    group.bench_with_input(
        BenchmarkId::new("query_all_limit_50k", fixture.files),
        &fixture,
        |bench, _| {
            bench.iter(|| {
                let rows = query_hdd_index(
                    &connection,
                    &HddQuery {
                        tokens: vec![],
                        type_filter: HddTypeFilter::All,
                        limit: 1000,
                    },
                );
                assert_eq!(rows.len(), 1000);
            });
        },
    );

    group.finish();
}

/// Benchmark `filter_hdd_results` at two sizes to document the per-row Arc-clone
/// cost reduction introduced by the batched `CompiledExcludeHandle` optimisation.
///
/// We seed a real DB and query for all rows, then filter them.  The default
/// config has no HDD roots so all rows pass through (no exclusions apply);
/// this exercises the overhead of the exclude check itself, not the filter rate.
fn bench_filter_hdd_results(c: &mut Criterion) {
    let mut group = c.benchmark_group("hdd_index");

    for (dirs, files_per_dir) in [(50u32, 20u32), (500u32, 20u32)] {
        let total_files = (dirs * files_per_dir) as u64;
        let fixture = Fixture::new(dirs, files_per_dir);
        let connection = seed_index(&fixture);

        // Query only files (type filter) so the assertion matches the known file count.
        // Directories are also indexed, so an All filter would return total_files + dirs.
        let all_rows = query_hdd_index(
            &connection,
            &HddQuery {
                tokens: vec![],
                type_filter: HddTypeFilter::File,
                limit: total_files as usize + 1000,
            },
        );
        assert_eq!(
            all_rows.len() as u64,
            total_files,
            "expected all file rows to be returned"
        );

        group.throughput(Throughput::Elements(total_files));
        group.bench_with_input(
            BenchmarkId::new("filter_hdd_results", total_files),
            &all_rows,
            |b, rows| {
                b.iter(|| {
                    let _ = filter_hdd_results(criterion::black_box(rows.clone()));
                });
            },
        );
    }
    group.finish();
}

criterion_group!(
    benches,
    bench_hdd_index,
    bench_hdd_query_scale,
    bench_hdd_large_fixture,
    bench_filter_hdd_results
);
criterion_main!(benches);
