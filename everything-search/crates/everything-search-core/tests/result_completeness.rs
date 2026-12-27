//! End-to-end completeness: a path the filesystem holds and the query selects
//! must reach the caller.
//!
//! These tests drive the same two stages the FFI layer drives — the candidate
//! stream (`fd`, the recent-entries scan, the saved index) and
//! `execute_search_pipeline` — against a real tmpfs fixture tree and a real
//! warm arena. Every table row is a way a search could silently drop a result:
//! the `fd` prefilter narrowing below the matcher, a type filter applied too
//! early, an exclusion applied too broadly, the display limit applied before
//! ranking, or the recent-entries scan ignoring directories.
//!
//! Fixtures live on `/dev/shm` with `HOME`/`XDG_*` redirected there (see
//! `support::Sandbox`), so the suite does not touch the developer's SSD, home
//! tree or real index.

mod support;

use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use everything_search_core::matching::TypeFilter;
use support::{global_lock, Options, Sandbox};

const OLD_MTIME_SECS: i64 = 978_307_200; // 2001-01-01
/// A name that is not valid UTF-8. Its display form (U+FFFD) cannot identify
/// it, so the expected path is built from the raw bytes.
const NON_UTF8_RELATIVE: &[u8] = b"raw/bad\xffneedle.txt";
const NON_UTF8_EXPECTED: &str = "raw/<non-utf8>";

fn set_mtime(path: &Path, seconds: i64) {
    filetime::set_file_mtime(path, filetime::FileTime::from_unix_time(seconds, 0))
        .unwrap_or_else(|error| panic!("set mtime on {}: {error}", path.display()));
}

fn now_secs() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_secs() as i64
}

/// Query cases that exercise the live `fd` prefilter against the matcher.
///
/// The prefilter must always be a superset of the matcher's answer: it passes
/// only one of the query's tokens to `fd` (as a regex after escaping), while
/// the matcher requires all of them on the whole path. A table row here fails
/// when the prefilter is narrower than the matcher or when escaping breaks.
fn query_cases() -> Vec<(&'static str, &'static str, Options, Vec<&'static str>)> {
    let ci = Options::default();
    let case_sensitive = Options {
        case_sensitive: true,
        ..Options::default()
    };
    let fuzzy = Options {
        fuzzy: true,
        ..Options::default()
    };
    vec![
        (
            "plain word",
            "report-final",
            ci.clone(),
            vec!["projects/report-final.txt"],
        ),
        (
            "case-insensitive name",
            "mixedcase",
            ci.clone(),
            vec!["projects/MixedCase.TXT"],
        ),
        (
            "case-sensitive name",
            "MixedCase",
            case_sensitive.clone(),
            vec!["projects/MixedCase.TXT"],
        ),
        (
            "folds accents",
            "cancion",
            ci.clone(),
            vec!["music/Canción.mp3"],
        ),
        (
            "keeps explicit accents",
            "canción",
            ci.clone(),
            vec!["music/Canción.mp3"],
        ),
        (
            "decomposed name folds",
            "niño",
            ci.clone(),
            vec!["docs/niño.txt"],
        ),
        (
            "regex metacharacters are literal",
            "a.+b",
            ci.clone(),
            vec!["notes/a.+b.txt"],
        ),
        (
            "brackets are literal",
            "[xy]",
            ci.clone(),
            vec!["notes/[xy].txt"],
        ),
        (
            "percent and spaces are literal",
            "100%",
            ci.clone(),
            vec!["notes/100% (copy).txt"],
        ),
        (
            "all tokens are required",
            "report final",
            ci.clone(),
            vec!["docs/monthly report final.pdf"],
        ),
        (
            "hidden entries are searched",
            "secret-needle",
            ci.clone(),
            vec!["docs/.secret-needle"],
        ),
        (
            "non-latin names",
            "报告",
            ci.clone(),
            vec!["docs/文件-报告.txt"],
        ),
        (
            "exact directory component",
            "/exactdir/",
            ci.clone(),
            vec!["exactdir", "exactdir/inner.txt"],
        ),
        (
            "directory suffix component",
            "trailingdir/ type:dir",
            ci.clone(),
            vec!["trailingdir"],
        ),
        (
            "fd prefilter uses the longest token",
            "alpha beta longtokenhere",
            ci.clone(),
            vec!["projects/alpha beta longtokenhere.txt"],
        ),
        (
            "extension-only query",
            "ext:png",
            ci.clone(),
            vec!["pics/picture.PNG"],
        ),
        (
            "file type filter",
            "picture type:file",
            ci.clone(),
            vec!["pics/picture.PNG"],
        ),
        (
            "symlink to a file",
            "alias-file",
            ci.clone(),
            vec!["links/alias-file.txt"],
        ),
        (
            "broken symlink",
            "broken-marker",
            ci.clone(),
            vec!["links/broken-marker"],
        ),
        ("non-UTF-8 name", "bad", ci.clone(), vec![NON_UTF8_EXPECTED]),
        (
            "hardlink alias one",
            "one-token",
            ci.clone(),
            vec!["hard/one-token.txt"],
        ),
        (
            "hardlink alias two",
            "two-token",
            ci.clone(),
            vec!["hard/two-token.txt"],
        ),
        (
            "fuzzy subsequence",
            "prjct",
            fuzzy,
            vec!["projects/report-final.txt"],
        ),
    ]
}

fn build_fixture(sandbox: &Sandbox) -> Vec<(&'static str, PathBuf)> {
    let first_hard_link = sandbox.write("hard/one-token.txt", "same inode");
    std::fs::hard_link(&first_hard_link, sandbox.path("hard/two-token.txt")).unwrap();
    vec![
        (
            "projects/report-final.txt",
            sandbox.write("projects/report-final.txt", "one"),
        ),
        (
            "projects/MixedCase.TXT",
            sandbox.write("projects/MixedCase.TXT", "two"),
        ),
        (
            "music/Canción.mp3",
            sandbox.write("music/Canción.mp3", "three"),
        ),
        ("docs/niño.txt", sandbox.write("docs/niño.txt", "four")),
        ("notes/a.+b.txt", sandbox.write("notes/a.+b.txt", "five")),
        ("notes/[xy].txt", sandbox.write("notes/[xy].txt", "six")),
        (
            "notes/100% (copy).txt",
            sandbox.write("notes/100% (copy).txt", "seven"),
        ),
        (
            "docs/monthly report final.pdf",
            sandbox.write("docs/monthly report final.pdf", "eight"),
        ),
        (
            "docs/.secret-needle",
            sandbox.write("docs/.secret-needle", "nine"),
        ),
        (
            "docs/文件-报告.txt",
            sandbox.write("docs/文件-报告.txt", "ten"),
        ),
        (
            "projects/alpha beta longtokenhere.txt",
            sandbox.write("projects/alpha beta longtokenhere.txt", "eleven"),
        ),
        (
            "pics/picture.PNG",
            sandbox.write("pics/picture.PNG", "twelve"),
        ),
        ("exactdir", sandbox.mkdir("exactdir")),
        (
            "exactdir/inner.txt",
            sandbox.write("exactdir/inner.txt", "thirteen"),
        ),
        ("trailingdir", sandbox.mkdir("trailingdir")),
        (
            "trailingdir/inside.txt",
            sandbox.write("trailingdir/inside.txt", "fourteen"),
        ),
        (
            "links/alias-file.txt",
            sandbox.symlink(
                sandbox.path("projects/report-final.txt"),
                "links/alias-file.txt",
            ),
        ),
        (
            "links/broken-marker",
            sandbox.symlink("missing-target", "links/broken-marker"),
        ),
        (
            "raw/<non-utf8>",
            sandbox.write_bytes(NON_UTF8_RELATIVE, "fifteen"),
        ),
        ("hard/one-token.txt", first_hard_link),
        ("hard/two-token.txt", sandbox.path("hard/two-token.txt")),
    ]
}

#[test]
fn typed_queries_reach_every_matching_path() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("typed-queries");
    build_fixture(&sandbox);
    sandbox.index();
    assert!(everything_search_core::hdd_index::is_in_memory_index_loaded());

    for (name, query, options, expected) in query_cases() {
        let outcome = sandbox.search(query, &options);
        for relative in expected {
            let path = if relative == NON_UTF8_EXPECTED {
                sandbox
                    .home
                    .join(Path::new(std::ffi::OsStr::from_bytes(NON_UTF8_RELATIVE)))
            } else {
                sandbox.path(relative)
            };
            assert!(
                outcome.contains(&path),
                "{name}: {query:?} -> {}",
                outcome.missing(&path)
            );
        }
    }
}

/// A query that matches nothing must not invent results, so the table above
/// cannot pass by matching every path.
#[test]
fn a_query_without_matches_returns_nothing() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("no-matches");
    build_fixture(&sandbox);
    sandbox.index();

    let outcome = sandbox.search("zz-no-such-path-zz", &Options::default());
    assert!(outcome.paths.is_empty(), "{:?}", outcome.paths);
    assert_eq!(outcome.total, 0);
}

/// The empty query is the app's launch view: the recent entries. Anything that
/// appeared since the last index refresh must show up, including a directory
/// copied in with preserved timestamps and a directory that contains no file.
#[test]
fn empty_query_shows_files_and_directories_created_since_the_index() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("recent-entries");

    // Index first, then make the changes: this is the launch sequence the app
    // sees when the user copied something in before starting it.
    sandbox.write("archive/old-note.txt", "already indexed");
    let imports = sandbox.mkdir("imports");
    sandbox.index();

    let after_index_file = sandbox.write("inbox/new-download.txt", "written after the crawl");
    let after_index_dir = sandbox.mkdir("inbox/new-folder");

    // `cp -a` keeps the source mtimes, which is exactly why the mtime-only
    // `fd --changed-within` pass cannot see a copied tree.
    let source = sandbox.base.join("outside/copied-old-tree");
    std::fs::create_dir_all(source.join("nested")).unwrap();
    std::fs::write(source.join("2020-note.txt"), "old").unwrap();
    std::fs::write(source.join("nested/2021-note.txt"), "also old").unwrap();
    set_mtime(&source.join("2020-note.txt"), OLD_MTIME_SECS);
    set_mtime(&source.join("nested/2021-note.txt"), OLD_MTIME_SECS);
    set_mtime(&source.join("nested"), OLD_MTIME_SECS);
    set_mtime(&source, OLD_MTIME_SECS);
    let status = std::process::Command::new("cp")
        .args(["-a"])
        .arg(&source)
        .arg(&imports)
        .status()
        .expect("run cp -a");
    assert!(status.success());
    let copied = imports.join("copied-old-tree");

    // An in-place rewrite keeps the file's mtime when an application restores
    // it; only the inode change time moves.
    let rewritten = sandbox.write("inbox/rewritten.txt", "before");
    set_mtime(&rewritten, OLD_MTIME_SECS);
    std::fs::write(&rewritten, "after, same mtime").unwrap();
    set_mtime(&rewritten, OLD_MTIME_SECS);

    let outcome = sandbox.search("", &Options::default());
    for path in [
        &after_index_file,
        &after_index_dir,
        &copied,
        &copied.join("2020-note.txt"),
        &copied.join("nested"),
        &rewritten,
    ] {
        assert!(outcome.contains(path), "{}", outcome.missing(path));
    }
}

/// Folders-only (`type:dir`, the window's Ctrl+3) with an empty query is the
/// same recent view restricted to directories.
#[test]
fn empty_query_with_folders_only_shows_directories_created_since_the_index() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("recent-folders");
    sandbox.write("archive/old-note.txt", "already indexed");
    sandbox.index();

    let folder = sandbox.mkdir("inbox/fresh-folder");
    let file = sandbox.write("inbox/fresh-file.txt", "not a directory");

    let outcome = sandbox.search(
        "",
        &Options {
            type_filter: Some(TypeFilter::Dir),
            ..Options::default()
        },
    );
    assert!(outcome.contains(&folder), "{}", outcome.missing(&folder));
    assert!(
        !outcome.contains(&file),
        "a file reached a directory-only view"
    );
}

/// The display limit may prune rows, but never before ranking and never the
/// reported match count.
#[test]
fn display_limit_prunes_after_ranking_and_keeps_the_total_complete() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("limits");
    let base = now_secs() - 10_000;
    for index in 0..12 {
        let relative = format!("many/manyitem-{index:02}.txt");
        let path = sandbox.write(&relative, "x");
        set_mtime(&path, base + index);
    }
    sandbox.index();

    for limit in [1usize, 5, 12, 50] {
        let outcome = sandbox.search(
            "manyitem",
            &Options {
                limit,
                ..Options::default()
            },
        );
        assert_eq!(outcome.total, 12, "limit {limit} lost matches in the total");
        assert_eq!(
            outcome.paths.len(),
            limit.min(12),
            "limit {limit} returned {} rows",
            outcome.paths.len()
        );
        if limit == 12 {
            for index in 0..12 {
                assert!(
                    outcome.contains_name(&format!("manyitem-{index:02}.txt")),
                    "limit 12 dropped manyitem-{index:02}"
                );
            }
        }
    }

    // A trimmed top-K must be a prefix of the untrimmed ranking.
    let full = sandbox.search(
        "manyitem",
        &Options {
            limit: 12,
            ..Options::default()
        },
    );
    let top = sandbox.search(
        "manyitem",
        &Options {
            limit: 5,
            ..Options::default()
        },
    );
    assert_eq!(top.paths, full.paths[..5].to_vec());
}

/// Exclusions must be applied identically by the live scan and the arena: an
/// excluded pattern hides its subtree, but an explicitly configured extra root
/// inside it stays searchable.
#[test]
fn exclusions_agree_between_the_live_scan_and_the_warm_index() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("exclusions");
    let cache_file = sandbox.write(".cache/exclusionneedle.txt", "excluded by pattern");
    let kept_root_file = sandbox.write(".cache/keep-root/exclusionneedle.txt", "explicit root");
    let vendor_file = sandbox.write("vendor/exclusionneedle.txt", "excluded by prefix");
    let vendor_kept = sandbox.write("vendor/keep/exclusionneedle.txt", "explicit root");
    sandbox.config_mut(|config| {
        config.exclude_patterns = vec![".cache".to_string()];
        config.exclude_path_prefixes = vec![sandbox.path("vendor").to_string_lossy().into_owned()];
        config.extra_roots = vec![
            sandbox
                .path(".cache/keep-root")
                .to_string_lossy()
                .into_owned(),
            sandbox.path("vendor/keep").to_string_lossy().into_owned(),
        ];
    });
    sandbox.index();

    let outcome = sandbox.search("exclusionneedle", &Options::default());
    assert!(
        !outcome.contains(&cache_file),
        "pattern exclusion was not applied"
    );
    assert!(
        !outcome.contains(&vendor_file),
        "prefix exclusion was not applied"
    );
    assert!(
        outcome.contains(&kept_root_file),
        "{}",
        outcome.missing(&kept_root_file)
    );
    assert!(
        outcome.contains(&vendor_kept),
        "{}",
        outcome.missing(&vendor_kept)
    );
}

/// A path the caller reported as deleted stops coming from the warm arena
/// immediately, before the background sweep reaches its directory. The GUI
/// reports its own trash operations this way.
#[test]
fn reported_deletions_are_suppressed_and_other_rows_survive() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("deleted");
    let removed = sandbox.write("gone/deletedneedle.txt", "x");
    let kept = sandbox.write("kept/deletedneedle.txt", "y");
    sandbox.index();
    std::fs::remove_file(&removed).unwrap();
    everything_search_core::search::record_paths_removed(&[
        everything_search_core::path_identity::encode_os_path(&removed),
    ]);

    let outcome = sandbox.search("deletedneedle", &Options::default());
    assert!(
        !outcome.contains(&removed),
        "a reported-deleted path was served from the arena"
    );
    assert!(outcome.contains(&kept), "{}", outcome.missing(&kept));
}

/// Guards the fixture itself: the suite must stay on tmpfs so repeated runs do
/// not write fixture trees to the SSD.
#[test]
fn fixture_trees_live_on_tmpfs() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("tmpfs-check");
    let filesystem = std::process::Command::new("stat")
        .args(["-f", "-c", "%T"])
        .arg(&sandbox.home)
        .output()
        .expect("run stat");
    let kind = String::from_utf8_lossy(&filesystem.stdout)
        .trim()
        .to_string();
    assert_eq!(kind, "tmpfs", "fixtures must live on tmpfs, found {kind}");
    assert!(
        sandbox.base.starts_with("/dev/shm"),
        "sandbox escaped /dev/shm: {}",
        sandbox.base.display()
    );
}

/// A one-page PDF with a text layer (`Some`) or without one (`None`), i.e. a
/// page whose only content is a drawing: the shape of a scan that was never
/// OCR'd. Written by hand so the suite needs no PDF tooling besides
/// `pdftotext` itself, and with the xref offsets computed from the real object
/// positions so poppler parses it.
fn pdf_fixture(text: Option<&str>) -> Vec<u8> {
    let content = match text {
        Some(text) => format!("BT /F1 24 Tf 72 700 Td ({text}) Tj ET"),
        None => "0 0 1 rg 72 700 100 100 re f".to_string(),
    };
    let objects = [
        "<< /Type /Catalog /Pages 2 0 R >>".to_string(),
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>".to_string(),
        match text {
            Some(_) => "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R \
                        /Resources << /Font << /F1 5 0 R >> >> >>"
                .to_string(),
            None => "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R >>"
                .to_string(),
        },
        format!(
            "<< /Length {} >>\nstream\n{content}\nendstream",
            content.len()
        ),
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>".to_string(),
    ];

    let mut pdf = String::from("%PDF-1.4\n");
    let mut offsets = Vec::with_capacity(objects.len());
    for (index, body) in objects.iter().enumerate() {
        offsets.push(pdf.len());
        pdf.push_str(&format!("{} 0 obj\n{body}\nendobj\n", index + 1));
    }
    let xref = pdf.len();
    pdf.push_str(&format!(
        "xref\n0 {}\n0000000000 65535 f \n",
        objects.len() + 1
    ));
    for offset in offsets {
        pdf.push_str(&format!("{offset:010} 00000 n \n"));
    }
    pdf.push_str(&format!(
        "trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n",
        objects.len() + 1
    ));
    pdf.into_bytes()
}

/// Real `pdftotext`, real crawl, real arena: a selected PDF's text layer
/// answers `content:` from the warm index, a PDF with no text layer never
/// matches, and a PDF outside the selected directories is never read.
#[test]
fn pdf_text_layer_is_searchable_from_the_warm_index() {
    let _guard = global_lock();
    if std::process::Command::new("pdftotext")
        .arg("-v")
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .status()
        .is_err()
    {
        eprintln!("skipping: pdftotext is not installed");
        return;
    }

    let sandbox = Sandbox::new("pdf-text-layer");
    let papers = sandbox.mkdir("papers");
    let guide = sandbox.write_raw(
        "papers/guide.pdf",
        &pdf_fixture(Some("Bicycle repair manual")),
    );
    let scanned = sandbox.write_raw("papers/scanned.pdf", &pdf_fixture(None));
    let unselected = sandbox.write_raw(
        "private/unselected.pdf",
        &pdf_fixture(Some("Bicycle repair manual")),
    );
    sandbox.config_mut(|config| {
        config.pdf_text_roots = vec![papers.to_string_lossy().into_owned()];
    });

    // The indexer entry point: crawl, run the text passes, reload the arena.
    let crawled = everything_search_core::hdd_index::crawl_all_roots(&sandbox.db_path)
        .expect("crawl the fixture home");
    assert!(!crawled.is_empty());

    let hits = everything_search_core::hdd_index::query_hdd_in_memory(
        &[],
        &[],
        &[],
        everything_search_core::hdd_index::HddTypeFilter::File,
        false,
        false,
        50,
        Some("bicycle repair"),
    )
    .expect("the warm arena answers");
    let paths: Vec<&str> = hits.iter().map(|row| row.full_path.as_str()).collect();
    let encoded = |path: &Path| everything_search_core::path_identity::encode_os_path(path);

    assert!(
        paths.contains(&encoded(&guide).as_str()),
        "the indexed text layer was not searchable: {paths:?}"
    );
    assert!(
        !paths.contains(&encoded(&scanned).as_str()),
        "a PDF without a text layer answered a content query: {paths:?}"
    );
    assert!(
        !paths.contains(&encoded(&unselected).as_str()),
        "a PDF outside pdf_text_roots was read: {paths:?}"
    );
}

/// Default exclusions must match exact directory names (`build`, `target`,
/// `.cache`, `Cache`), not substrings like `actions-bot-builder` that hide an
/// entire repository tree from the warm index.
#[test]
fn default_exclusions_keep_paths_with_build_or_cache_substrings_in_warm_index() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("default-excludes-substring");
    let design_tokens =
        sandbox.mkdir("Repos/github.com/actions-bot-builder/dotfiles/libs/design-tokens");
    let token_file = sandbox.write(
        "Repos/github.com/actions-bot-builder/dotfiles/libs/design-tokens/tokens.json",
        "{}",
    );
    let excluded_build = sandbox.write("Repos/project/build/artifact.o", "obj");
    let excluded_cache = sandbox.write("Repos/project/.cache/index.bin", "cache");

    sandbox.config_mut(|config| {
        config.exclude_patterns = everything_search_core::search::Config::default().exclude_patterns;
    });
    sandbox.index();
    assert!(everything_search_core::hdd_index::is_in_memory_index_loaded());

    let warm_single = everything_search_core::hdd_index::query_hdd_in_memory(
        &["design-tokens".to_string()],
        &[],
        &[],
        everything_search_core::hdd_index::HddTypeFilter::All,
        false,
        false,
        50,
        None,
    )
    .expect("warm index answers");
    let encoded_design_tokens =
        everything_search_core::path_identity::encode_os_path(&design_tokens);
    assert!(
        warm_single
            .iter()
            .any(|row| row.full_path == encoded_design_tokens),
        "warm arena missed {encoded_design_tokens}: {:?}",
        warm_single
            .iter()
            .map(|row| row.full_path.as_str())
            .collect::<Vec<_>>()
    );

    for query in ["design-tokens", "design tokens"] {
        let outcome = sandbox.search(query, &Options::default());
        assert!(
            outcome.contains(&design_tokens),
            "{query:?}: {}",
            outcome.missing(&design_tokens)
        );
        assert!(
            outcome.contains(&token_file),
            "{query:?}: {}",
            outcome.missing(&token_file)
        );
        assert!(
            !outcome.contains(&excluded_build),
            "exact build dir should still be excluded"
        );
        assert!(
            !outcome.contains(&excluded_cache),
            "exact .cache dir should still be excluded"
        );
    }
}

/// Default exclusions must match exact artifact directory names (`build`,
/// `target`, `.cache`, `Cache`), not substrings like `actions-bot-builder`
/// that exclude an entire repository tree from the warm index.
#[test]
fn default_exclusions_preserve_substring_paths_in_warm_index_and_search() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("default-excludes-substring");

    let design_tokens =
        sandbox.mkdir("Repos/github.com/actions-bot-builder/dotfiles/libs/design-tokens");
    let token_file = sandbox.write(
        "Repos/github.com/actions-bot-builder/dotfiles/libs/design-tokens/tokens.json",
        "{}",
    );
    let app_build = sandbox.write("Repos/code/builder/app_build.py", "print(1)");
    let symlink_target = sandbox.write("Repos/code/retarget/symlink_target.rs", "fn f() {}");
    let lru_cache = sandbox.write("Repos/code/cache-notes/lru_cache.h", "#pragma once");
    let cache_mgr = sandbox.write("Repos/code/CacheHelpers/CacheManager.cpp", "class C {};");

    let excluded_paths = [
        sandbox.write("Repos/code/build/design-tokens-artifact.o", "obj"),
        sandbox.write("Repos/code/target/design-tokens-bin", "bin"),
        sandbox.write("Repos/code/.cache/design-tokens-cache", "cache"),
        sandbox.write("Repos/code/Cache/design-tokens-Cache", "Cache"),
    ];

    sandbox.config_mut(|config| {
        config.exclude_patterns = everything_search_core::search::Config::default().exclude_patterns;
    });
    sandbox.index();
    assert!(everything_search_core::hdd_index::is_in_memory_index_loaded());

    let query_table: &[(&str, &[&str], &[&Path])] = &[
        (
            "design-tokens",
            &["design-tokens"],
            &[&design_tokens, &token_file],
        ),
        (
            "design tokens",
            &["design", "tokens"],
            &[&design_tokens, &token_file],
        ),
        (
            "actions-bot-builder",
            &["actions-bot-builder"],
            &[&design_tokens, &token_file],
        ),
        ("app_build", &["app_build"], &[&app_build]),
        ("symlink_target", &["symlink_target"], &[&symlink_target]),
        ("lru_cache", &["lru_cache"], &[&lru_cache]),
        ("CacheManager", &["CacheManager"], &[&cache_mgr]),
    ];

    for &(query, warm_tokens, expected_paths) in query_table {
        let warm_tokens: Vec<String> = warm_tokens.iter().map(|t| (*t).to_string()).collect();
        let warm_hits = everything_search_core::hdd_index::query_hdd_in_memory(
            &warm_tokens,
            &[],
            &[],
            everything_search_core::hdd_index::HddTypeFilter::All,
            false,
            false,
            200,
            None,
        )
        .expect("warm index answers");
        let warm_paths: Vec<&str> = warm_hits.iter().map(|row| row.full_path.as_str()).collect();

        for expected in expected_paths {
            let encoded = everything_search_core::path_identity::encode_os_path(expected);
            assert!(
                warm_paths.contains(&encoded.as_str()),
                "warm arena missed {encoded} for {query:?}: {warm_paths:?}"
            );
        }
        for excluded in &excluded_paths {
            let encoded = everything_search_core::path_identity::encode_os_path(excluded);
            assert!(
                !warm_paths.contains(&encoded.as_str()),
                "warm arena leaked excluded path {encoded} for {query:?}"
            );
        }

        let outcome = sandbox.search(query, &Options::default());
        for expected in expected_paths {
            assert!(
                outcome.contains(expected),
                "{query:?}: {}",
                outcome.missing(expected)
            );
        }
        for excluded in &excluded_paths {
            assert!(
                !outcome.contains(excluded),
                "pipeline leaked excluded path {} for {query:?}",
                excluded.display()
            );
        }
    }
}

/// Sanity check on the timestamps the copied-tree fixture relies on.
#[test]
fn preserved_mtime_is_older_than_any_freshness_window() {
    let _guard = global_lock();
    let sandbox = Sandbox::new("mtime-check");
    let file = sandbox.write("old.txt", "x");
    set_mtime(&file, OLD_MTIME_SECS);
    let mtime = std::fs::metadata(&file).unwrap().modified().unwrap();
    assert!(
        mtime < SystemTime::now() - Duration::from_secs(365 * 24 * 3600),
        "fixture mtime was not preserved"
    );
}
