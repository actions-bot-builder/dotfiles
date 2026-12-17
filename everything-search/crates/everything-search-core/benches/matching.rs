use criterion::{criterion_group, criterion_main, BenchmarkId, Criterion, Throughput};
use everything_search_core::matching::Matcher;
use everything_search_core::search::{filter_excluded_chunk, path_matches_excludes};

fn bench_matcher_throughput(c: &mut Criterion) {
    let mut group = c.benchmark_group("matcher_matches");

    // Pure ASCII path typical of Linux systems
    let ascii_path = "/home/testuser/Projects/rust/everything-search/crates/everything-search-core/src/matching.rs";
    // Non-ASCII path with case variations
    let unicode_path = "/home/testuser/Bücher/Österreich/München/ñandú-projects/großes-file.txt";

    let test_cases = vec![
        (
            "ascii_single_token_no_match",
            vec!["nonexistent".to_string()],
            false,
            false,
            ascii_path,
        ),
        (
            "ascii_single_token_match",
            vec!["matching".to_string()],
            false,
            false,
            ascii_path,
        ),
        (
            "ascii_slash_prefix_match",
            vec!["/crates".to_string()],
            false,
            false,
            ascii_path,
        ),
        (
            "ascii_slash_suffix_match",
            vec!["core/".to_string()],
            false,
            false,
            ascii_path,
        ),
        (
            "ascii_exact_component_match",
            vec!["/src/".to_string()],
            false,
            false,
            ascii_path,
        ),
        (
            "ascii_multi_token_match",
            vec!["example".to_string(), "matching.rs".to_string()],
            false,
            false,
            ascii_path,
        ),
        (
            "ascii_fuzzy_match",
            vec!["prjct".to_string()],
            true,
            false,
            ascii_path,
        ),
        (
            "unicode_single_token_no_match",
            vec!["nonexistent".to_string()],
            false,
            false,
            unicode_path,
        ),
        (
            "unicode_single_token_match",
            vec!["münchen".to_string()],
            false,
            false,
            unicode_path,
        ),
        (
            "unicode_case_insensitive_match",
            vec!["ÖSTERREICH".to_string()],
            false,
            false,
            unicode_path,
        ),
        (
            "unicode_germanss_case_fold",
            vec!["grosses".to_string()],
            false,
            false,
            unicode_path,
        ),
        (
            "unicode_fuzzy_match",
            vec!["bchrs".to_string()],
            true,
            false,
            unicode_path,
        ),
    ];

    for (name, tokens, fuzzy, case_sensitive, text) in test_cases {
        let matcher = Matcher::new("query", tokens, vec![], fuzzy, case_sensitive);
        group.bench_function(name, |b| b.iter(|| matcher.matches(text)));
    }

    group.finish();
}

/// Benchmark the exclude-filter pipeline which is called for every path returned
/// by fd before the results reach the GUI.
///
/// Two variants are measured:
/// - `path_matches_excludes` — public API used in the HDD crawler (raw Vec<String>)
/// - `filter_excluded_chunk` — the hot streaming path (uses compiled caches)
fn bench_exclude_filter(c: &mut Criterion) {
    let mut group = c.benchmark_group("exclude_filter");

    let patterns = vec![
        ".cache".to_string(),
        "**/drive_c/windows".to_string(),
        "**/node_modules".to_string(),
        "**/dosdevices".to_string(),
    ];

    // Mix of matching and non-matching paths representative of a real search result stream.
    let paths: Vec<String> = vec![
        // Should be excluded
        "/home/testuser/.cache/chromium/Default/Cache/data_0".to_string(),
        "/home/testuser/Games/drive_c/windows/system32/ntdll.dll".to_string(),
        "/home/testuser/projects/my-app/node_modules/lodash/lodash.js".to_string(),
        "/home/testuser/Games/drive_c/dosdevices/c:".to_string(),
        // Should NOT be excluded — the bulk of results
        "/home/testuser/projects/rust/everything-search/src/lib.rs".to_string(),
        "/home/testuser/projects/rust/everything-search/Cargo.toml".to_string(),
        "/home/testuser/documents/invoices/2024-01.pdf".to_string(),
        "/home/testuser/music/albums/Pink Floyd/The Wall/01-Another Brick.flac".to_string(),
        "/home/testuser/projects/python/data-pipeline/src/main.py".to_string(),
        "/home/testuser/.config/nvim/init.lua".to_string(),
        "/home/testuser/projects/go/api-server/cmd/server/main.go".to_string(),
        "/home/testuser/downloads/linux-6.7.tar.gz".to_string(),
    ];

    group.throughput(Throughput::Elements(paths.len() as u64));

    // Benchmark path_matches_excludes (slow path: used during HDD crawl)
    group.bench_function("path_matches_excludes_per_path", |b| {
        b.iter(|| {
            for path in &paths {
                criterion::black_box(path_matches_excludes(
                    criterion::black_box(path),
                    criterion::black_box(&patterns),
                ));
            }
        })
    });

    // Benchmark filter_excluded_chunk (hot streaming path: called for every
    // fd output chunk; uses compiled Arc caches internally).
    // Requires the global CONFIG to be initialised (it uses the default config).
    group.bench_with_input(
        BenchmarkId::new("filter_excluded_chunk", paths.len()),
        &paths,
        |b, paths| b.iter(|| filter_excluded_chunk(criterion::black_box(paths.clone()))),
    );

    group.finish();
}

criterion_group!(benches, bench_matcher_throughput, bench_exclude_filter);
criterion_main!(benches);
