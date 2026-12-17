//! PDF text for `content:` queries.
//!
//! A PDF's text layer costs little to keep, a whole-disk PDF collection does
//! not: only the directories listed in `pdf_text_roots` are ever read. Scanned
//! PDFs carry no text layer at all, so they are stored as an empty string —
//! the same "read, nothing to match" row a blank screenshot leaves behind —
//! and are not read again until their mtime changes.

use std::io::Read;
use std::path::Path;
use std::process::{Command, Stdio};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use rusqlite::{params, Connection};
use tracing::{debug, info, warn};

use crate::path_identity::decode_path;
use crate::search::{expand_roots, get_config, normalize_path};

const PDFTOTEXT: &str = "pdftotext";
/// Text kept per PDF, in bytes.
///
/// A 500-page book is roughly 1 MB of text; this covers its first few hundred
/// pages, which is enough for `content:` to find the document without turning
/// a book library into a multi-gigabyte arena.
const MAX_PDF_TEXT_BYTES: usize = 256 * 1024;
/// PDFs above this are scans or bundles: `pdftotext` would walk the whole file
/// for no text.
pub(super) const MAX_PDF_BYTES: u64 = 200 * 1024 * 1024;
/// PDFs read per pass, so a first pass over a large library stays incremental.
pub(super) const MAX_PDFS_PER_RUN: usize = 400;
const PDF_TEXT_TIMEOUT: Duration = Duration::from_secs(30);
/// A failed read (timeout, unreadable helper) is retried after this long; a
/// successful read is not repeated until the file's mtime changes.
const FAILURE_RETRY_INTERVAL_MS: i64 = 60 * 60 * 1000;

/// Directories whose PDFs are read, from `pdf_text_roots`.
///
/// Entries expand like other roots, so a glob can cover a removable-drive
/// layout; entries that do not resolve to an existing directory are dropped
/// instead of being reported on every pass.
pub fn pdf_text_roots() -> Vec<String> {
    let mut roots: Vec<String> = Vec::new();
    for root in &get_config().pdf_text_roots {
        for expanded in expand_roots(std::slice::from_ref(root)) {
            let normalized = normalize_path(&expanded);
            if !roots.contains(&normalized) && decode_path(&normalized).is_dir() {
                roots.push(normalized);
            }
        }
    }
    roots
}

/// Reads the text layer of the configured PDFs into the index.
///
/// Returns how many PDFs were read, including those without a text layer: the
/// caller uses that to tell a finished backlog from a run capped by
/// [`MAX_PDFS_PER_RUN`].
pub(super) fn index_pdf_text(conn: &Connection, max_pdfs: usize) -> Result<usize, rusqlite::Error> {
    let roots = pdf_text_roots();
    if roots.is_empty() || max_pdfs == 0 {
        // Still purge: clearing the list is how the user turns the feature off
        // and takes its disk space back.
        return purge_unselected_pdf_text(conn, &roots).map(|_| 0);
    }
    let program = Path::new(PDFTOTEXT);
    if !helper_available(program) {
        debug!("PDF text indexing skipped: {PDFTOTEXT} is not installed");
        return purge_unselected_pdf_text(conn, &roots).map(|_| 0);
    }
    index_pdf_text_with(conn, &roots, max_pdfs, program)
}

fn helper_available(program: &Path) -> bool {
    Command::new(program)
        .arg("-v")
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .is_ok()
}

/// `true` when `path` is `root` or lives below it. Roots are normalized (no
/// trailing slash except `/`), so a plain prefix test would match siblings.
fn path_is_under(path: &str, root: &str) -> bool {
    path == root
        || (root == "/" && path.starts_with('/'))
        || path
            .strip_prefix(root)
            .is_some_and(|rest| rest.starts_with('/'))
}

/// Drops stored PDF text for directories that are no longer selected.
///
/// Text is tied to the selection: removing a root, or clearing the list, must
/// stop those PDFs from answering `content:` queries instead of keeping their
/// text in the arena and on disk forever.
fn purge_unselected_pdf_text(conn: &Connection, roots: &[String]) -> Result<(), rusqlite::Error> {
    let mut stmt = conn.prepare(
        "SELECT d.path, i.dir_id, i.name
           FROM hdd_images i JOIN hdd_dirs d ON d.id = i.dir_id
          WHERE i.name LIKE '%.pdf'",
    )?;
    let rows = stmt.query_map([], |row| {
        Ok((
            row.get::<_, String>(0)?,
            row.get::<_, i64>(1)?,
            row.get::<_, String>(2)?,
        ))
    })?;
    let mut unselected = Vec::new();
    for row in rows {
        let (dir, dir_id, name) = row?;
        if !roots.iter().any(|root| path_is_under(&dir, root)) {
            unselected.push((dir_id, name));
        }
    }
    drop(stmt);

    if unselected.is_empty() {
        return Ok(());
    }

    let count = unselected.len();
    let transaction = conn.unchecked_transaction()?;
    {
        let mut delete =
            transaction.prepare("DELETE FROM hdd_images WHERE dir_id = ?1 AND name = ?2")?;
        for (dir_id, name) in unselected {
            delete.execute(params![dir_id, name])?;
        }
    }
    transaction.commit()?;
    debug!("PDF text: dropped text of {count} unselected PDF(s)");
    Ok(())
}

/// One PDF the pass will read, with the ids its text row is keyed by.
struct PdfCandidate {
    path: String,
    dir_id: i64,
    name: String,
    mtime: i64,
}

pub(super) fn index_pdf_text_with(
    conn: &Connection,
    roots: &[String],
    max_pdfs: usize,
    program: &Path,
) -> Result<usize, rusqlite::Error> {
    purge_unselected_pdf_text(conn, roots)?;
    if roots.is_empty() || max_pdfs == 0 {
        return Ok(0);
    }

    // Name `LIKE '%.pdf'` is ASCII case-insensitive in SQLite, so `.PDF` is
    // covered. Newest first: a paper read this week matters more than the
    // backlog, and a run is capped.
    let sql = "SELECT d.path, f.name, f.dir_id, f.mtime, f.size
                 FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id
                 LEFT JOIN hdd_image_failures x
                        ON x.dir_id = f.dir_id AND x.name = f.name
                WHERE f.deleted = 0 AND f.kind IN (0, 5) AND f.name LIKE '%.pdf'
                  AND (d.path = ?1
                       OR (?1 = '/' AND substr(d.path, 1, 1) = '/')
                       OR substr(d.path, 1, length(?1) + 1) = ?1 || '/')
                  AND (x.last_attempt_at IS NULL OR ?2 - x.last_attempt_at >= ?3)
                ORDER BY f.mtime DESC";

    let now_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as i64;

    let mut seen = conn.prepare("SELECT mtime FROM hdd_images WHERE dir_id = ?1 AND name = ?2")?;
    let mut candidates: Vec<PdfCandidate> = Vec::new();
    'roots: for root in roots {
        let mut stmt = conn.prepare_cached(sql)?;
        let mut rows = stmt.query(params![root, now_ms, FAILURE_RETRY_INTERVAL_MS])?;
        while let Some(row) = rows.next()? {
            if candidates.len() >= max_pdfs {
                break 'roots;
            }
            let dir: String = row.get(0)?;
            let name: String = row.get(1)?;
            let dir_id: i64 = row.get(2)?;
            let mtime: i64 = row.get(3)?;
            let size: i64 = row.get(4)?;
            if size as u64 > MAX_PDF_BYTES {
                continue;
            }
            let already_done = seen
                .query_row(params![dir_id, name], |row| row.get::<_, i64>(0))
                .map(|stored| stored == mtime)
                .unwrap_or(false);
            if already_done
                || candidates
                    .iter()
                    .any(|known| known.dir_id == dir_id && known.name == name)
            {
                continue;
            }
            let path = if dir == "/" {
                format!("/{name}")
            } else {
                format!("{dir}/{name}")
            };
            candidates.push(PdfCandidate {
                path,
                dir_id,
                name,
                mtime,
            });
        }
    }

    if candidates.is_empty() {
        return Ok(0);
    }

    // pdftotext is CPU bound and a large file can take seconds; the indexer
    // runs under a memory cap, so a couple of workers is the whole budget.
    use rayon::prelude::*;
    let pool = rayon::ThreadPoolBuilder::new()
        .num_threads(2)
        .thread_name(|index| format!("es-pdf-text-{index}"))
        .build();
    let texts: Vec<Result<String, ()>> = match pool {
        Ok(pool) => pool.install(|| {
            candidates
                .par_iter()
                .map(|candidate| extract_pdf_text(program, &decode_path(&candidate.path)))
                .collect()
        }),
        Err(_) => candidates
            .iter()
            .map(|candidate| extract_pdf_text(program, &decode_path(&candidate.path)))
            .collect(),
    };

    let transaction = conn.unchecked_transaction()?;
    let mut extracted = 0;
    let mut without_text = 0;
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
        for (candidate, text) in candidates.iter().zip(texts) {
            match text {
                Ok(text) => {
                    if text.is_empty() {
                        without_text += 1;
                    } else {
                        extracted += 1;
                    }
                    // An empty string is the cached "no text layer" answer:
                    // the arena skips it, and the mtime match above keeps the
                    // pass from re-reading the scan every hour.
                    insert.execute(params![
                        candidate.dir_id,
                        candidate.name,
                        candidate.mtime,
                        text
                    ])?;
                    clear_failure.execute(params![candidate.dir_id, candidate.name])?;
                }
                Err(()) => {
                    record_failure.execute(params![
                        candidate.dir_id,
                        candidate.name,
                        candidate.mtime,
                        now_ms
                    ])?;
                }
            }
        }
    }
    transaction.commit()?;

    if extracted > 0 || without_text > 0 {
        info!("PDF text: indexed {extracted} file(s), {without_text} without a text layer");
    }
    if extracted + without_text < candidates.len() {
        warn!(
            "PDF text: {} file(s) could not be read and will be retried",
            candidates.len() - extracted - without_text
        );
    }

    Ok(extracted + without_text)
}

/// Reads the text layer of one PDF with `program`.
///
/// `Ok("")` means the PDF has no text layer (a scan that was never OCR'd) and
/// is the expected outcome for those files; `Err` is a read that failed and
/// should be retried later.
fn extract_pdf_text(program: &Path, path: &Path) -> Result<String, ()> {
    let mut child = Command::new(program)
        .args(["-q", "-enc", "UTF-8"])
        .arg(path)
        .arg("-")
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|_| ())?;

    // Drain stdout on a helper thread first: pdftotext blocks once the pipe
    // buffer is full, and the wait below would then only ever see a hang.
    let mut stdout = child.stdout.take().ok_or(())?;
    let reader = std::thread::spawn(move || {
        // A character can straddle the cap, so keep a few extra bytes and let
        // the truncation below land on a boundary.
        let limit = MAX_PDF_TEXT_BYTES + 4;
        let mut kept = Vec::with_capacity(8192);
        let mut chunk = [0u8; 8192];
        loop {
            match stdout.read(&mut chunk) {
                Ok(0) => break,
                Ok(read) => {
                    // Keep draining after the cap instead of closing the pipe:
                    // the child has to reach EOF for the wait to finish.
                    if kept.len() < limit {
                        let room = limit - kept.len();
                        kept.extend_from_slice(&chunk[..read.min(room)]);
                    }
                }
                Err(error) if error.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(_) => break,
            }
        }
        kept
    });

    let deadline = Instant::now() + PDF_TEXT_TIMEOUT;
    let finished = loop {
        match child.try_wait() {
            Ok(Some(_)) => break true,
            Ok(None) if Instant::now() < deadline => {
                std::thread::sleep(Duration::from_millis(20));
            }
            Ok(None) => {
                let _ = child.kill();
                let _ = child.wait();
                break false;
            }
            Err(_) => {
                let _ = child.kill();
                break false;
            }
        }
    };

    let bytes = reader.join().map_err(|_| ())?;
    if !finished {
        return Err(());
    }

    // The exit status is deliberately ignored: poppler reports damaged pages
    // and still prints every page it could read, which is what a content
    // search wants. No output at all is the "not OCR'd" case.
    let text = String::from_utf8_lossy(&bytes);
    // Collapse the layout whitespace and page breaks: matching only needs the
    // words, and one long line keeps the arena copy compact.
    let mut text = text.split_whitespace().collect::<Vec<_>>().join(" ");
    if text.len() > MAX_PDF_TEXT_BYTES {
        // `truncate` panics on a non-char boundary: walk back to one first.
        let mut end = MAX_PDF_TEXT_BYTES;
        while end > 0 && !text.is_char_boundary(end) {
            end -= 1;
        }
        text.truncate(end);
        if let Some(boundary) = text.rfind(' ') {
            text.truncate(boundary);
        }
    }
    Ok(text)
}
