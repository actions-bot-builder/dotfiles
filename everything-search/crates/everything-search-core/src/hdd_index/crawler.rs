use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};

use ahash::AHashMap;
use rusqlite::{params, Connection};
use tracing::debug;

use crate::path_identity;
use crate::search::CompiledExcludeHandle;

use super::{compute_sorttime, CrawlStats, FileKind};

/// One file or directory row, already resolved to its parent directory id.
pub(super) struct CrawlEntry {
    pub dir_id: i64,
    pub name: String,
    pub size: i64,
    pub mtime: i64,
    pub ctime_ns: i64,
    pub sorttime: i64,
    pub kind: i32,
    pub symlink_target: String,
    pub dev: Option<i64>,
    pub ino: Option<i64>,
    pub indexed_at: i64,
}

/// Inserts or updates the `hdd_dirs` row for `dir` and returns its id.
///
/// `mtime` is the stamp the directory carried when it was read; the refresh
/// compares it with the current one to decide whether the folder needs re-reading.
pub(super) fn ensure_dir_row(
    conn: &Connection,
    root: &str,
    dir: &str,
    mtime: i64,
    mtime_ns: i64,
    link_ctime_ns: i64,
    run_ts: i64,
) -> Result<i64, rusqlite::Error> {
    conn.prepare_cached(
        "INSERT INTO hdd_dirs (root, path, mtime, mtime_ns, link_ctime_ns, refreshed_at)
         VALUES (?1, ?2, ?3, ?4, ?5, ?6)
         ON CONFLICT(path) DO UPDATE SET
             root = excluded.root,
             mtime = excluded.mtime,
             mtime_ns = excluded.mtime_ns,
             link_ctime_ns = excluded.link_ctime_ns,
             refreshed_at = excluded.refreshed_at
         WHERE hdd_dirs.root != excluded.root OR hdd_dirs.mtime != excluded.mtime
            OR hdd_dirs.mtime_ns != excluded.mtime_ns
            OR hdd_dirs.link_ctime_ns != excluded.link_ctime_ns",
    )?
    .execute(params![root, dir, mtime, mtime_ns, link_ctime_ns, run_ts])?;
    conn.prepare_cached("SELECT id FROM hdd_dirs WHERE path = ?1")?
        .query_row([dir], |row| row.get(0))
}

/// Directory mtime (seconds and nanoseconds) plus the symlink inode's ctime
/// when the path itself is a symlink.
#[derive(Debug, Clone, Copy)]
pub(super) struct DirStamps {
    pub mtime: i64,
    pub mtime_ns: i64,
    pub link_ctime_ns: i64,
}

/// Reads directory stamps with one `lstat` for ordinary directories (and one
/// extra `stat` only when `dir` itself is a symlink). Returns `None` when the
/// path or symlink target cannot be stat'ed.
pub(super) fn read_dir_stamps(dir: &Path) -> Option<DirStamps> {
    let link_meta = std::fs::symlink_metadata(dir).ok()?;
    if link_meta.file_type().is_symlink() {
        let link_ctime_ns = link_meta.ctime() * 1_000_000_000 + link_meta.ctime_nsec();
        let metadata = std::fs::metadata(dir).ok()?;
        let mtime = metadata.mtime();
        Some(DirStamps {
            mtime,
            mtime_ns: mtime * 1_000_000_000 + metadata.mtime_nsec(),
            link_ctime_ns,
        })
    } else {
        let mtime = link_meta.mtime();
        Some(DirStamps {
            mtime,
            mtime_ns: mtime * 1_000_000_000 + link_meta.mtime_nsec(),
            link_ctime_ns: 0,
        })
    }
}

/// Reads directory stamps, falling back to zeroes when `dir` cannot be stat'ed
/// (preserving the symlink's ctime when only its target is missing).
pub(super) fn dir_stamps(dir: &Path) -> DirStamps {
    let Ok(link_meta) = std::fs::symlink_metadata(dir) else {
        return DirStamps {
            mtime: 0,
            mtime_ns: 0,
            link_ctime_ns: 0,
        };
    };
    if link_meta.file_type().is_symlink() {
        let link_ctime_ns = link_meta.ctime() * 1_000_000_000 + link_meta.ctime_nsec();
        let (mtime, mtime_ns) = std::fs::metadata(dir)
            .map(|metadata| {
                let mtime = metadata.mtime();
                (mtime, mtime * 1_000_000_000 + metadata.mtime_nsec())
            })
            .unwrap_or((0, 0));
        DirStamps {
            mtime,
            mtime_ns,
            link_ctime_ns,
        }
    } else {
        let mtime = link_meta.mtime();
        DirStamps {
            mtime,
            mtime_ns: mtime * 1_000_000_000 + link_meta.mtime_nsec(),
            link_ctime_ns: 0,
        }
    }
}

#[allow(clippy::too_many_arguments)]
pub(super) fn walk_and_index(
    dir: &Path,
    root: &str,
    excludes: &CompiledExcludeHandle,
    run_ts: i64,
    batch: &mut Vec<CrawlEntry>,
    batch_size: usize,
    conn: &Connection,
    stats: &mut CrawlStats,
) -> Result<(), rusqlite::Error> {
    stats.dirs_visited += 1;

    let dir_str = path_identity::encode_os_path(dir);
    let entries = match std::fs::read_dir(dir) {
        Ok(entries) => entries,
        Err(error) => {
            debug!("Cannot read dir {}: {}", dir.display(), error);
            stats.errors += 1;
            stats.unreadable_dirs.push(dir_str);
            return Ok(());
        }
    };

    let initial = dir_stamps(dir);
    let dir_id = ensure_dir_row(
        conn,
        root,
        &dir_str,
        initial.mtime,
        initial.mtime_ns,
        initial.link_ctime_ns,
        run_ts,
    )?;
    // Track visitation in a TEMP table so a full crawl does not rewrite every
    // durable directory row just to distinguish seen directories from stale
    // ones during the sweep.
    conn.prepare_cached("INSERT OR IGNORE INTO crawl_seen_dirs (id) VALUES (?1)")?
        .execute([dir_id])?;

    let mut known: AHashMap<String, (i64, i64, i64, i32)> = AHashMap::new();
    {
        let mut stmt = conn.prepare_cached(
            "SELECT name, mtime, size, ctime_ns, kind FROM hdd_files WHERE dir_id = ?1 AND deleted = 0",
        )?;
        let mut rows = stmt.query([dir_id])?;
        while let Some(row) = rows.next()? {
            known.insert(
                row.get(0)?,
                (row.get(1)?, row.get(2)?, row.get(3)?, row.get(4)?),
            );
        }
    }

    let mut subdirs: Vec<PathBuf> = Vec::new();

    let mut complete = true;
    for entry in entries {
        let entry = match entry {
            Ok(entry) => entry,
            Err(_) => {
                stats.errors += 1;
                complete = false;
                continue;
            }
        };

        let path = entry.path();
        let path_str = path_identity::encode_os_path(&path);
        let name = path_identity::encode_os_str(&entry.file_name());
        if excludes.is_excluded(&path_str) {
            continue;
        }
        let previous = known.remove(&name);

        let metadata = match std::fs::symlink_metadata(&path) {
            Ok(metadata) => metadata,
            Err(_) => {
                stats.errors += 1;
                complete = false;
                // Keep the prior file row if this name was already indexed.
                // The path may itself be a directory, so protect its previous
                // descendants from the full-crawl stale sweep as well.
                stats.unreadable_dirs.push(path_str);
                continue;
            }
        };

        let file_type = metadata.file_type();
        let is_dir = file_type.is_dir();
        let is_symlink = file_type.is_symlink();
        let kind = file_kind(&path, &metadata, is_dir, is_symlink);
        let mtime = metadata.mtime();
        let ctime_ns = metadata.ctime() * 1_000_000_000 + metadata.ctime_nsec();
        let size = if is_dir { 0 } else { metadata.len() as i64 };

        if let Some((known_mtime, known_size, known_ctime_ns, known_kind)) = previous {
            if known_mtime == mtime
                && known_size == size
                && known_ctime_ns == ctime_ns
                && known_kind == kind as i32
            {
                stats.files_indexed += 1;
                if is_dir && !is_symlink {
                    subdirs.push(path);
                }
                continue;
            }
        }

        batch.push(entry_for_path(dir_id, &path, name, &metadata, kind, run_ts));

        if batch.len() >= batch_size {
            insert_batch(conn, batch, stats)?;
            batch.clear();
        }

        if is_dir && !is_symlink {
            subdirs.push(path);
        }
    }

    let final_stamps = dir_stamps(dir);
    if final_stamps.mtime_ns != initial.mtime_ns
        || final_stamps.link_ctime_ns != initial.link_ctime_ns
    {
        complete = false;
        stats.errors += 1;
    }

    if !complete {
        // A zero stamp guarantees that the next refresh rechecks this folder.
        conn.execute(
            "UPDATE hdd_dirs SET mtime = 0, mtime_ns = 0, link_ctime_ns = 0 WHERE id = ?1",
            [dir_id],
        )?;
        stats.unreadable_dirs.push(dir_str.clone());
    }

    if complete && !known.is_empty() {
        let mut del_stmt =
            conn.prepare_cached("DELETE FROM hdd_files WHERE dir_id = ?1 AND name = ?2")?;
        for (name, _) in known {
            del_stmt.execute(params![dir_id, name])?;
        }
    }

    for subdir in subdirs {
        walk_and_index(
            &subdir, root, excludes, run_ts, batch, batch_size, conn, stats,
        )?;
    }
    Ok(())
}

/// Builds the row for one entry. Shared with the incremental refresh, which
/// re-reads single directories instead of walking a whole root.
pub(super) fn entry_for_path(
    dir_id: i64,
    path: &Path,
    name: String,
    metadata: &std::fs::Metadata,
    kind: FileKind,
    run_ts: i64,
) -> CrawlEntry {
    let is_dir = metadata.file_type().is_dir();
    let is_symlink = metadata.file_type().is_symlink();
    let mtime = metadata.mtime();
    let sorttime = compute_sorttime(mtime, Some(metadata.ctime()), None);
    let size = if is_dir { 0 } else { metadata.len() as i64 };

    CrawlEntry {
        dir_id,
        name,
        size,
        mtime,
        ctime_ns: metadata.ctime() * 1_000_000_000 + metadata.ctime_nsec(),
        sorttime,
        kind: kind as i32,
        symlink_target: is_symlink
            .then(|| std::fs::read_link(path).ok())
            .flatten()
            .map(|target| path_identity::encode_os_path(&target))
            .unwrap_or_default(),
        dev: Some(metadata.dev() as i64),
        ino: Some(metadata.ino() as i64),
        indexed_at: run_ts,
    }
}

pub(super) fn file_kind(
    path: &Path,
    metadata: &std::fs::Metadata,
    is_dir: bool,
    is_symlink: bool,
) -> FileKind {
    let file_type = metadata.file_type();
    if is_symlink {
        return match std::fs::metadata(path) {
            Ok(metadata) if metadata.is_dir() => FileKind::SymlinkDir,
            Ok(_) => FileKind::Symlink,
            Err(_) => FileKind::BrokenSymlink,
        };
    }
    if is_dir {
        return FileKind::Dir;
    }
    if file_type.is_file() {
        return if metadata.nlink() > 1 {
            FileKind::Hardlink
        } else {
            FileKind::File
        };
    }

    use std::os::unix::fs::FileTypeExt;
    if file_type.is_fifo() {
        FileKind::Pipe
    } else if file_type.is_socket() {
        FileKind::Socket
    } else if file_type.is_block_device() {
        FileKind::BlockDev
    } else if file_type.is_char_device() {
        FileKind::CharDev
    } else {
        FileKind::Unknown
    }
}

pub(super) fn insert_batch(
    conn: &Connection,
    batch: &[CrawlEntry],
    stats: &mut CrawlStats,
) -> Result<(), rusqlite::Error> {
    let transaction = conn.unchecked_transaction()?;
    {
        let mut statement = transaction.prepare_cached(
            "INSERT OR REPLACE INTO hdd_files
             (dir_id, name, size, mtime, ctime_ns, sorttime, kind,
              symlink_target, dev, ino, indexed_at, deleted)
             VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, 0)",
        )?;
        let mut invalidate_image =
            transaction.prepare_cached("DELETE FROM hdd_images WHERE dir_id = ?1 AND name = ?2")?;

        for entry in batch {
            // A same-mtime image rewrite can have different contents while
            // keeping its path and size. Its cached OCR belongs to the old
            // inode state and must be recomputed.
            let is_indexed_image = matches!(
                FileKind::from_i32(entry.kind),
                FileKind::File | FileKind::Hardlink
            ) && super::is_image_path(&entry.name);
            if is_indexed_image {
                invalidate_image.execute(params![entry.dir_id, entry.name])?;
            }
            statement.execute(params![
                entry.dir_id,
                entry.name,
                entry.size,
                entry.mtime,
                entry.ctime_ns,
                entry.sorttime,
                entry.kind,
                entry.symlink_target,
                entry.dev,
                entry.ino,
                entry.indexed_at,
            ])?;
            stats.files_indexed += 1;
        }
    }
    transaction.commit()
}
