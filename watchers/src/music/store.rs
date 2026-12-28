use super::{matcher, Event, MatchCandidate, PlayRecord, TagChange};
use rusqlite::{params, Connection, OptionalExtension, Transaction};
use serde::Serialize;
use std::collections::HashMap;
use std::error::Error;
use std::fs::{self, File, OpenOptions};
use std::io::{BufRead, BufReader, BufWriter, Write};
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, MutexGuard};

type Result<T> = std::result::Result<T, Box<dyn Error + Send + Sync>>;

const MAX_TRACK_ID_BYTES: usize = 1_024;
const MAX_TAG_BYTES: usize = 128;
const NORMAL_FLUSH_DELAY_MS: i64 = 10 * 60 * 1_000;
const TAB_CLOSE_FLUSH_DELAY_MS: i64 = 30 * 1_000;
const FLUSH_THRESHOLD: i64 = 250;

pub struct Store {
    conn: Mutex<Connection>,
    batches_dir: PathBuf,
    writer_id: String,
    ingested_cache: Mutex<HashMap<String, i64>>,
}

#[derive(Debug, Serialize)]
pub(crate) struct Status {
    pub revision: i64,
    pub played_count: i64,
    pub pending_count: i64,
    pub tags: Vec<String>,
}

#[derive(Debug, Serialize)]
pub(crate) struct MatchResult {
    pub request_id: String,
    pub played: bool,
}

impl Store {
    pub fn open(state_dir: PathBuf, batches_dir: PathBuf) -> Result<Self> {
        fs::create_dir_all(&state_dir)?;
        fs::set_permissions(&state_dir, fs::Permissions::from_mode(0o700))?;
        fs::create_dir_all(&batches_dir)?;

        let database_path = state_dir.join("history.sqlite3");
        let connection = Connection::open(&database_path)?;
        connection.busy_timeout(std::time::Duration::from_secs(5))?;
        connection.execute_batch(
            "PRAGMA journal_mode = WAL;
             PRAGMA synchronous = FULL;
             PRAGMA cache_size = -2048;
             PRAGMA temp_store = MEMORY;
             PRAGMA mmap_size = 0;
             PRAGMA foreign_keys = ON;
             CREATE TABLE IF NOT EXISTS meta (
                 key TEXT PRIMARY KEY,
                 value TEXT NOT NULL
             );
             CREATE TABLE IF NOT EXISTS played (
                 track_id TEXT PRIMARY KEY,
                 day INTEGER NOT NULL
             );
             CREATE TABLE IF NOT EXISTS spotify_tracks (
                 track_id TEXT PRIMARY KEY,
                 title TEXT NOT NULL,
                 artists TEXT NOT NULL
             );
             CREATE INDEX IF NOT EXISTS spotify_title_idx ON spotify_tracks(title);
             CREATE TABLE IF NOT EXISTS soundcloud_tracks (
                 track_id TEXT PRIMARY KEY,
                 user TEXT NOT NULL,
                 track TEXT NOT NULL
             );
             CREATE TABLE IF NOT EXISTS soundcloud_suffixes (
                 track_id TEXT NOT NULL,
                 suffix TEXT NOT NULL,
                 PRIMARY KEY(track_id, suffix)
             );
             CREATE INDEX IF NOT EXISTS soundcloud_suffix_idx ON soundcloud_suffixes(suffix);
             CREATE TABLE IF NOT EXISTS pending_played (
                 track_id TEXT PRIMARY KEY,
                 day INTEGER NOT NULL,
                 generation INTEGER NOT NULL
             );
             CREATE TABLE IF NOT EXISTS tags (
                 tag TEXT PRIMARY KEY,
                 blocked INTEGER NOT NULL,
                 clock INTEGER NOT NULL,
                 writer TEXT NOT NULL
             );
             CREATE TABLE IF NOT EXISTS pending_tags (
                 op_id TEXT PRIMARY KEY,
                 tag TEXT NOT NULL,
                 blocked INTEGER NOT NULL,
                 clock INTEGER NOT NULL,
                 writer TEXT NOT NULL
             );
             CREATE TABLE IF NOT EXISTS tag_ops (
                 op_id TEXT PRIMARY KEY
             );
             CREATE TABLE IF NOT EXISTS imported_batches (
                 name TEXT PRIMARY KEY,
                 byte_length INTEGER NOT NULL
             );
             PRAGMA user_version = 1;",
        )?;
        fs::set_permissions(&database_path, fs::Permissions::from_mode(0o600))?;
        if meta_value(&connection, "revision")?.is_none() {
            set_meta(&connection, "revision", "1")?;
        }

        let writer_id = match meta_value(&connection, "writer_id")? {
            Some(writer_id) => writer_id,
            None => {
                let writer_id = random_id()?;
                set_meta(&connection, "writer_id", &writer_id)?;
                writer_id
            }
        };

        let store = Self {
            conn: Mutex::new(connection),
            batches_dir,
            writer_id,
            ingested_cache: Mutex::new(HashMap::new()),
        };
        store.ingest_available()?;
        Ok(store)
    }

    pub fn ingest_available(&self) -> Result<usize> {
        let mut candidates = Vec::new();
        for entry in fs::read_dir(&self.batches_dir)?.filter_map(std::result::Result::ok) {
            let path = entry.path();
            if !path.extension().is_some_and(|ext| ext == "jsonl") {
                continue;
            }
            let Some(name) = path.file_name().and_then(|name| name.to_str()).map(str::to_owned) else {
                continue;
            };
            let byte_length = entry.metadata()?.len() as i64;
            candidates.push((name, path, byte_length));
        }
        candidates.sort_by(|a, b| a.0.cmp(&b.0));
        {
            let cache = self
                .ingested_cache
                .lock()
                .unwrap_or_else(|poisoned| poisoned.into_inner());
            if candidates
                .iter()
                .all(|(name, _, len)| cache.get(name) == Some(len))
            {
                return Ok(0);
            }
        }

        let conn = self.lock()?;
        let mut imported = 0;
        let mut newly_verified = Vec::new();
        for (name, path, byte_length) in candidates {
            let known_length = conn
                .query_row(
                    "SELECT byte_length FROM imported_batches WHERE name = ?1",
                    [&name],
                    |row| row.get::<_, i64>(0),
                )
                .optional()?;
            if let Some(known_length) = known_length {
                if known_length != byte_length {
                    return Err(format!(
                        "immutable music batch {} changed size after import",
                        path.display()
                    )
                    .into());
                }
                newly_verified.push((name, byte_length));
                continue;
            }

            let tx = conn.unchecked_transaction()?;
            let mut changed = false;
            for (line_number, line) in BufReader::new(File::open(&path)?).lines().enumerate() {
                let line = line?;
                if line.trim().is_empty() {
                    continue;
                }
                let event: Event = serde_json::from_str(&line).map_err(|err| {
                    format!(
                        "{}:{}: invalid music event: {err}",
                        path.display(),
                        line_number + 1
                    )
                })?;
                changed |= apply_event(&tx, event)?;
            }
            tx.execute(
                "INSERT INTO imported_batches(name, byte_length) VALUES (?1, ?2)",
                params![name, byte_length],
            )?;
            if changed {
                increment_revision(&tx)?;
            }
            tx.commit()?;
            newly_verified.push((name, byte_length));
            imported += 1;
        }
        if !newly_verified.is_empty() {
            let mut cache = self
                .ingested_cache
                .lock()
                .unwrap_or_else(|poisoned| poisoned.into_inner());
            for (name, len) in newly_verified {
                cache.insert(name, len);
            }
        }
        Ok(imported)
    }

    pub fn record_plays(&self, records: &[PlayRecord]) -> Result<Vec<String>> {
        let mut conn = self.lock()?;
        let tx = conn.transaction()?;
        let pending_before = count_rows(&tx, "pending_played")? + count_rows(&tx, "pending_tags")?;
        let mut changed = false;
        let mut acknowledgements = Vec::with_capacity(records.len());

        for record in records {
            validate_request_id(&record.request_id)?;
            validate_track(&record.track_id, record.day)?;
            let id = normalize_track_id(&record.track_id);
            let existing = tx
                .query_row("SELECT day FROM played WHERE track_id = ?1", [&id], |row| {
                    row.get::<_, i64>(0)
                })
                .optional()?;
            match existing {
                Some(day) if day <= record.day => {}
                Some(_) => {
                    tx.execute(
                        "UPDATE played SET day = ?2 WHERE track_id = ?1",
                        params![id, record.day],
                    )?;
                    upsert_pending_play(&tx, &id, record.day)?;
                    changed = true;
                }
                None => {
                    tx.execute(
                        "INSERT INTO played(track_id, day) VALUES (?1, ?2)",
                        params![id, record.day],
                    )?;
                    matcher::index_track(&tx, &id)?;
                    upsert_pending_play(&tx, &id, record.day)?;
                    changed = true;
                }
            }
            acknowledgements.push(record.request_id.clone());
        }

        if changed {
            increment_revision(&tx)?;
        }
        if pending_before == 0
            && count_rows(&tx, "pending_played")? + count_rows(&tx, "pending_tags")? > 0
        {
            set_meta(
                &tx,
                "flush_due_at",
                &(now_ms() + NORMAL_FLUSH_DELAY_MS).to_string(),
            )?;
        }
        tx.commit()?;
        Ok(acknowledgements)
    }

    pub fn set_tags(&self, changes: &[TagChange]) -> Result<Vec<String>> {
        let mut conn = self.lock()?;
        let tx = conn.transaction()?;
        let pending_before = count_rows(&tx, "pending_played")? + count_rows(&tx, "pending_tags")?;
        let mut changed = false;
        let mut acknowledgements = Vec::with_capacity(changes.len());

        for change in changes {
            validate_request_id(&change.request_id)?;
            let tag = normalize_tag(&change.tag)?;
            let writer = self.writer_id.as_str();
            let already_seen = tx
                .query_row(
                    "SELECT 1 FROM tag_ops WHERE op_id = ?1",
                    [&change.request_id],
                    |_| Ok(()),
                )
                .optional()?
                .is_some();
            if !already_seen {
                let clock = next_tag_clock(&tx, change.clock)?;
                tx.execute(
                    "INSERT INTO tag_ops(op_id) VALUES (?1)",
                    [&change.request_id],
                )?;
                let current = tx
                    .query_row(
                        "SELECT blocked, clock, writer FROM tags WHERE tag = ?1",
                        [&tag],
                        |row| {
                            Ok((
                                row.get::<_, bool>(0)?,
                                row.get::<_, i64>(1)?,
                                row.get::<_, String>(2)?,
                            ))
                        },
                    )
                    .optional()?;
                let wins = current
                    .as_ref()
                    .is_none_or(|(_, old_clock, previous_writer)| {
                        (clock, writer) > (*old_clock, previous_writer.as_str())
                    });
                let state_changed = current
                    .as_ref()
                    .is_none_or(|(blocked, _, _)| *blocked != change.blocked);
                if wins {
                    tx.execute(
                        "INSERT INTO tags(tag, blocked, clock, writer) VALUES (?1, ?2, ?3, ?4)
                         ON CONFLICT(tag) DO UPDATE SET blocked=excluded.blocked, clock=excluded.clock, writer=excluded.writer",
                        params![tag, change.blocked, clock, writer],
                    )?;
                    if state_changed {
                        tx.execute(
                            "INSERT INTO pending_tags(op_id, tag, blocked, clock, writer)
                             VALUES (?1, ?2, ?3, ?4, ?5)",
                            params![change.request_id, tag, change.blocked, clock, writer],
                        )?;
                        changed = true;
                    }
                }
            }
            acknowledgements.push(change.request_id.clone());
        }

        if changed {
            increment_revision(&tx)?;
        }
        if pending_before == 0
            && count_rows(&tx, "pending_played")? + count_rows(&tx, "pending_tags")? > 0
        {
            set_meta(
                &tx,
                "flush_due_at",
                &(now_ms() + NORMAL_FLUSH_DELAY_MS).to_string(),
            )?;
        }
        tx.commit()?;
        Ok(acknowledgements)
    }

    pub fn match_candidates(&self, candidates: &[MatchCandidate]) -> Result<Vec<MatchResult>> {
        let conn = self.lock()?;
        let mut results = Vec::with_capacity(candidates.len());
        for candidate in candidates {
            validate_request_id(&candidate.request_id)?;
            let played = match candidate.kind.as_str() {
                "soundcloud" => matcher::soundcloud_played(&conn, candidate)?,
                "spotify" => matcher::spotify_played(&conn, candidate)?,
                _ => return Err(format!("unsupported music match kind: {}", candidate.kind).into()),
            };
            results.push(MatchResult {
                request_id: candidate.request_id.clone(),
                played,
            });
        }
        Ok(results)
    }

    pub fn status(&self) -> Result<Status> {
        let conn = self.lock()?;
        Ok(Status {
            revision: meta_value(&conn, "revision")?
                .and_then(|value| value.parse().ok())
                .unwrap_or(1),
            played_count: count_rows(&conn, "played")?,
            pending_count: count_rows(&conn, "pending_played")?
                + count_rows(&conn, "pending_tags")?,
            tags: tags_from(&conn)?,
        })
    }

    pub fn tags(&self) -> Result<Vec<String>> {
        let conn = self.lock()?;
        tags_from(&conn)
    }

    pub fn schedule_flush_soon(&self) -> Result<()> {
        let conn = self.lock()?;
        let pending = count_rows(&conn, "pending_played")? + count_rows(&conn, "pending_tags")?;
        if pending == 0 {
            return Ok(());
        }
        let deadline = now_ms() + TAB_CLOSE_FLUSH_DELAY_MS;
        let old = meta_value(&conn, "flush_due_at")?.and_then(|value| value.parse::<i64>().ok());
        let due = old.map_or(deadline, |old| old.min(deadline));
        set_meta(&conn, "flush_due_at", &due.to_string())?;
        Ok(())
    }

    pub fn flush_if_due(&self, force: bool) -> Result<usize> {
        let mut conn = self.lock()?;
        let pending = count_rows(&conn, "pending_played")? + count_rows(&conn, "pending_tags")?;
        if pending == 0 {
            conn.execute("DELETE FROM meta WHERE key = 'flush_due_at'", [])?;
            return Ok(0);
        }
        let due_at = meta_value(&conn, "flush_due_at")?.and_then(|value| value.parse::<i64>().ok());
        if !force
            && pending < FLUSH_THRESHOLD
            && !due_at.is_some_and(|deadline| deadline <= now_ms())
        {
            return Ok(0);
        }

        let tx = conn.transaction()?;
        let mut events = Vec::with_capacity(super::BATCH_SIZE);
        let mut plays = Vec::new();
        {
            let mut statement = tx.prepare(
                "SELECT track_id, day, generation FROM pending_played ORDER BY track_id LIMIT ?1",
            )?;
            let rows = statement.query_map([super::BATCH_SIZE as i64], |row| {
                Ok((
                    row.get::<_, String>(0)?,
                    row.get::<_, i64>(1)?,
                    row.get::<_, i64>(2)?,
                ))
            })?;
            for row in rows {
                plays.push(row?);
            }
        }
        for (track_id, day, _) in &plays {
            events.push(Event::Played {
                id: track_id.clone(),
                day: *day,
            });
        }

        let mut tags = Vec::new();
        {
            let mut statement = tx.prepare(
                "SELECT op_id, tag, blocked, clock, writer FROM pending_tags ORDER BY op_id LIMIT ?1",
            )?;
            let remaining = super::BATCH_SIZE.saturating_sub(events.len()) as i64;
            let rows = statement.query_map([remaining], |row| {
                Ok((
                    row.get::<_, String>(0)?,
                    row.get::<_, String>(1)?,
                    row.get::<_, bool>(2)?,
                    row.get::<_, i64>(3)?,
                    row.get::<_, String>(4)?,
                ))
            })?;
            for row in rows {
                tags.push(row?);
            }
        }
        for (op, tag, blocked, clock, writer) in &tags {
            events.push(Event::Tag {
                op: op.clone(),
                tag: tag.clone(),
                blocked: *blocked,
                clock: *clock,
                writer: writer.clone(),
            });
        }
        if events.is_empty() {
            return Ok(0);
        }

        let _sync_lock = crate::sync_guard::lock_sync_repo_for_path(&self.batches_dir)?;
        let next_sequence = meta_value(&tx, "batch_sequence")?
            .and_then(|value| value.parse::<u64>().ok())
            .unwrap_or(0);
        let (sequence, path) = self.next_batch_path(next_sequence)?;
        write_batch(&path, &events)?;
        set_meta(&tx, "batch_sequence", &sequence.to_string())?;

        for (track_id, _, generation) in &plays {
            tx.execute(
                "DELETE FROM pending_played WHERE track_id = ?1 AND generation = ?2",
                params![track_id, generation],
            )?;
        }
        for (op, _, _, _, _) in &tags {
            tx.execute("DELETE FROM pending_tags WHERE op_id = ?1", [op])?;
        }

        let remaining = count_rows(&tx, "pending_played")? + count_rows(&tx, "pending_tags")?;
        if remaining == 0 {
            tx.execute("DELETE FROM meta WHERE key = 'flush_due_at'", [])?;
        } else {
            set_meta(&tx, "flush_due_at", &(now_ms() + 1_000).to_string())?;
        }
        tx.commit()?;
        Ok(events.len())
    }

    fn next_batch_path(&self, last_sequence: u64) -> Result<(u64, PathBuf)> {
        let mut sequence = last_sequence;
        loop {
            sequence = sequence.saturating_add(1);
            let path = self
                .batches_dir
                .join(format!("{}-{sequence:016x}.jsonl", self.writer_id));
            if !path.exists() {
                return Ok((sequence, path));
            }
        }
    }

    fn lock(&self) -> Result<MutexGuard<'_, Connection>> {
        self.conn
            .lock()
            .map_err(|_| "music database mutex was poisoned".into())
    }
}

fn apply_event(tx: &Transaction<'_>, event: Event) -> Result<bool> {
    match event {
        Event::Played { id, day } => {
            validate_track(&id, day)?;
            let id = normalize_track_id(&id);
            let existing = tx
                .query_row("SELECT day FROM played WHERE track_id = ?1", [&id], |row| {
                    row.get::<_, i64>(0)
                })
                .optional()?;
            let changed = match existing {
                Some(current) if current <= day => false,
                Some(_) => {
                    tx.execute(
                        "UPDATE played SET day=?2 WHERE track_id=?1",
                        params![id, day],
                    )?;
                    true
                }
                None => {
                    tx.execute(
                        "INSERT INTO played(track_id, day) VALUES (?1, ?2)",
                        params![id, day],
                    )?;
                    matcher::index_track(tx, &id)?;
                    true
                }
            };
            if changed {
                // A replicated earlier date satisfies a later pending copy.
                tx.execute(
                    "DELETE FROM pending_played WHERE track_id = ?1 AND day >= ?2",
                    params![id, day],
                )?;
            }
            Ok(changed)
        }
        Event::Tag {
            op,
            tag,
            blocked,
            clock,
            writer,
        } => {
            if op.is_empty() || op.len() > 256 || writer.is_empty() || writer.len() > 128 {
                return Err("invalid tag event identity".into());
            }
            let tag = normalize_tag(&tag)?;
            let already_seen = tx
                .query_row("SELECT 1 FROM tag_ops WHERE op_id=?1", [&op], |_| Ok(()))
                .optional()?
                .is_some();
            if already_seen {
                return Ok(false);
            }
            tx.execute("INSERT INTO tag_ops(op_id) VALUES (?1)", [&op])?;
            let last_clock = meta_value(tx, "tag_clock")?
                .and_then(|value| value.parse::<i64>().ok())
                .unwrap_or(0);
            if clock > last_clock {
                set_meta(tx, "tag_clock", &clock.to_string())?;
            }
            let current = tx
                .query_row(
                    "SELECT blocked, clock, writer FROM tags WHERE tag=?1",
                    [&tag],
                    |row| {
                        Ok((
                            row.get::<_, bool>(0)?,
                            row.get::<_, i64>(1)?,
                            row.get::<_, String>(2)?,
                        ))
                    },
                )
                .optional()?;
            let wins = current.as_ref().is_none_or(|(_, old_clock, old_writer)| {
                (clock, writer.as_str()) > (*old_clock, old_writer.as_str())
            });
            let state_changed = current
                .as_ref()
                .is_none_or(|(old_blocked, _, _)| *old_blocked != blocked);
            if wins {
                tx.execute(
                    "INSERT INTO tags(tag, blocked, clock, writer) VALUES (?1, ?2, ?3, ?4)
                     ON CONFLICT(tag) DO UPDATE SET blocked=excluded.blocked, clock=excluded.clock, writer=excluded.writer",
                    params![tag, blocked, clock, writer],
                )?;
            }
            Ok(wins && state_changed)
        }
    }
}

fn upsert_pending_play(tx: &Transaction<'_>, track_id: &str, day: i64) -> Result<()> {
    tx.execute(
        "INSERT INTO pending_played(track_id, day, generation) VALUES (?1, ?2, 1)
         ON CONFLICT(track_id) DO UPDATE SET
           day=MIN(pending_played.day, excluded.day),
           generation=pending_played.generation + 1",
        params![track_id, day],
    )?;
    Ok(())
}

fn write_batch(path: &Path, events: &[Event]) -> Result<()> {
    let file_name = path
        .file_name()
        .and_then(|name| name.to_str())
        .ok_or("invalid music batch filename")?;
    let temporary = path.with_file_name(format!(".{file_name}.tmp"));
    let _ = fs::remove_file(&temporary);
    let file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&temporary)?;
    let mut writer = BufWriter::new(file);
    for event in events {
        serde_json::to_writer(&mut writer, event)?;
        writer.write_all(b"\n")?;
    }
    writer.flush()?;
    writer.get_ref().sync_all()?;
    drop(writer);
    fs::rename(&temporary, path)?;
    File::open(path.parent().ok_or("music batch has no parent directory")?)?.sync_all()?;
    Ok(())
}

fn validate_request_id(request_id: &str) -> Result<()> {
    if request_id.is_empty() || request_id.len() > 128 {
        return Err("invalid music request identifier".into());
    }
    Ok(())
}

pub(super) fn validate_track(track_id: &str, day: i64) -> Result<()> {
    if track_id.is_empty() || track_id.len() > MAX_TRACK_ID_BYTES {
        return Err("invalid music track identifier length".into());
    }
    if !(track_id.starts_with('/') || track_id.starts_with("spotify:")) {
        return Err("music track identifier must be a SoundCloud path or Spotify key".into());
    }
    if day <= 0 || day > 100_000 {
        return Err("music listening day is outside the supported range".into());
    }
    Ok(())
}

fn normalize_track_id(track_id: &str) -> String {
    if track_id.starts_with("spotify:") {
        track_id.to_string()
    } else {
        track_id.split('?').next().unwrap_or_default().to_string()
    }
}

pub(super) fn normalize_tag(tag: &str) -> Result<String> {
    let normalized = tag.trim().to_lowercase();
    if normalized.is_empty() || normalized.len() > MAX_TAG_BYTES {
        return Err("invalid music tag".into());
    }
    Ok(normalized)
}

fn tags_from(conn: &Connection) -> Result<Vec<String>> {
    let mut statement = conn.prepare("SELECT tag FROM tags WHERE blocked=1 ORDER BY tag")?;
    let tags = statement
        .query_map([], |row| row.get(0))?
        .collect::<std::result::Result<Vec<String>, _>>()?;
    Ok(tags)
}

fn count_rows(conn: &Connection, table: &str) -> Result<i64> {
    // The table name comes only from the fixed call sites above.
    let count = conn.query_row(&format!("SELECT COUNT(*) FROM {table}"), [], |row| {
        row.get(0)
    })?;
    Ok(count)
}

fn meta_value(conn: &Connection, key: &str) -> Result<Option<String>> {
    Ok(conn
        .query_row("SELECT value FROM meta WHERE key=?1", [key], |row| {
            row.get(0)
        })
        .optional()?)
}

fn set_meta(conn: &Connection, key: &str, value: &str) -> Result<()> {
    conn.execute(
        "INSERT INTO meta(key, value) VALUES (?1, ?2)
         ON CONFLICT(key) DO UPDATE SET value=excluded.value",
        params![key, value],
    )?;
    Ok(())
}

fn increment_revision(conn: &Connection) -> Result<()> {
    let revision = meta_value(conn, "revision")?
        .and_then(|value| value.parse::<i64>().ok())
        .unwrap_or(1)
        + 1;
    set_meta(conn, "revision", &revision.to_string())
}

fn next_tag_clock(conn: &Connection, requested: i64) -> Result<i64> {
    let previous = meta_value(conn, "tag_clock")?
        .and_then(|value| value.parse::<i64>().ok())
        .unwrap_or(0);
    let clock = requested.max(previous.saturating_add(1)).max(1);
    set_meta(conn, "tag_clock", &clock.to_string())?;
    Ok(clock)
}

fn now_ms() -> i64 {
    rust_common::time::now_epoch_ms() as i64
}

fn random_id() -> Result<String> {
    let mut bytes = [0_u8; 16];
    use std::io::Read;
    File::open("/dev/urandom")?.read_exact(&mut bytes)?;
    Ok(bytes.iter().map(|byte| format!("{byte:02x}")).collect())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::music::{MatchCandidate, PlayRecord, TagChange};
    use serde_json::{json, Value};
    use std::os::unix::fs::PermissionsExt;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-music-store-{}-{}",
                std::process::id(),
                NEXT_DIR.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn paths(dir: &TestDir) -> (PathBuf, PathBuf) {
        (dir.0.join("state"), dir.0.join("batches"))
    }

    fn batch_files(batches: &Path) -> Vec<PathBuf> {
        let mut files = fs::read_dir(batches)
            .unwrap()
            .filter_map(std::result::Result::ok)
            .map(|entry| entry.path())
            .filter(|path| path.extension().is_some_and(|ext| ext == "jsonl"))
            .collect::<Vec<_>>();
        files.sort();
        files
    }

    fn read_events(path: &Path) -> Vec<Value> {
        fs::read_to_string(path)
            .unwrap()
            .lines()
            .map(|line| serde_json::from_str(line).unwrap())
            .collect()
    }

    #[test]
    fn ingests_batches_in_order_and_rejects_bad_or_tampered_batches() {
        let dir = TestDir::new();
        let (state_dir, batches_dir) = paths(&dir);
        fs::create_dir_all(&batches_dir).unwrap();
        fs::write(
            batches_dir.join("a.jsonl"),
            concat!(
                r#"{"type":"played","id":"/artist/track?utm_source=mail","day":20000}"#,
                "\n\n",
                r#"{"type":"tag","op":"seed:x:0","tag":"  Chill ","blocked":true,"clock":5,"writer":"import"}"#,
                "\n",
                r#"{"type":"tag","op":"seed:x:0","tag":"chill","blocked":false,"clock":99,"writer":"import"}"#,
                "\n",
            ),
        )
        .unwrap();
        fs::write(
            batches_dir.join("b.jsonl"),
            concat!(
                r#"{"type":"tag","op":"seed:y:0","tag":"CHILL","blocked":false,"clock":5,"writer":"writer-b"}"#,
                "\n",
                r#"{"type":"tag","op":"seed:y:1","tag":"Focus","blocked":true,"clock":4,"writer":"writer-b"}"#,
                "\n",
            ),
        )
        .unwrap();

        let store = Store::open(state_dir.clone(), batches_dir.clone()).unwrap();
        let status = store.status().unwrap();
        assert_eq!(status.revision, 3);
        assert_eq!(status.played_count, 1);
        assert_eq!(status.pending_count, 0);
        assert_eq!(status.tags, vec!["focus".to_owned()]);
        assert_eq!(store.ingest_available().unwrap(), 0);
        drop(store);

        let store = Store::open(state_dir, batches_dir.clone()).unwrap();
        assert_eq!(store.ingest_available().unwrap(), 0);
        let status = store.status().unwrap();
        assert_eq!(status.revision, 3);
        assert_eq!(status.played_count, 1);
        assert_eq!(status.tags, vec!["focus".to_owned()]);

        fs::write(
            batches_dir.join("c.jsonl"),
            "{\"type\":\"played\",\"id\":\"/x/y\",\"day\":20001}\nnot json\n",
        )
        .unwrap();
        let err = store.ingest_available().unwrap_err().to_string();
        assert!(err.contains("c.jsonl:2: invalid music event"), "{err}");
        let status = store.status().unwrap();
        assert_eq!(status.played_count, 1);
        assert_eq!(status.revision, 3);

        fs::write(
            batches_dir.join("c.jsonl"),
            "{\"type\":\"played\",\"id\":\"/x/y\",\"day\":20001}\n",
        )
        .unwrap();
        assert_eq!(store.ingest_available().unwrap(), 1);
        let status = store.status().unwrap();
        assert_eq!(status.played_count, 2);
        assert_eq!(status.revision, 4);

        let mut tampered = fs::read_to_string(batches_dir.join("a.jsonl")).unwrap();
        tampered.push('\n');
        fs::write(batches_dir.join("a.jsonl"), tampered).unwrap();
        let err = store.ingest_available().unwrap_err().to_string();
        assert!(err.contains("changed size after import"), "{err}");
        let status = store.status().unwrap();
        assert_eq!(status.played_count, 2);
        assert_eq!(status.revision, 4);
    }

    #[test]
    fn records_earliest_day_flushes_batch_with_restrictive_permissions() {
        let dir = TestDir::new();
        let (state_dir, batches_dir) = paths(&dir);
        let store = Store::open(state_dir.clone(), batches_dir.clone()).unwrap();
        assert_eq!(
            fs::metadata(&state_dir).unwrap().permissions().mode() & 0o777,
            0o700
        );
        assert_eq!(
            fs::metadata(state_dir.join("history.sqlite3"))
                .unwrap()
                .permissions()
                .mode()
                & 0o777,
            0o600
        );

        let ack = store
            .record_plays(&[PlayRecord {
                request_id: "r1".to_owned(),
                track_id: "/artist/track?utm=1".to_owned(),
                day: 20_000,
            }])
            .unwrap();
        assert_eq!(ack, vec!["r1".to_owned()]);
        let status = store.status().unwrap();
        assert_eq!(
            (status.revision, status.played_count, status.pending_count),
            (2, 1, 1)
        );

        let ack = store
            .record_plays(&[PlayRecord {
                request_id: "r2".to_owned(),
                track_id: "/artist/track".to_owned(),
                day: 19_999,
            }])
            .unwrap();
        assert_eq!(ack, vec!["r2".to_owned()]);
        let status = store.status().unwrap();
        assert_eq!(
            (status.revision, status.played_count, status.pending_count),
            (3, 1, 1)
        );

        let ack = store
            .record_plays(&[PlayRecord {
                request_id: "r3".to_owned(),
                track_id: "/artist/track".to_owned(),
                day: 20_010,
            }])
            .unwrap();
        assert_eq!(ack, vec!["r3".to_owned()]);
        let status = store.status().unwrap();
        assert_eq!(
            (status.revision, status.played_count, status.pending_count),
            (3, 1, 1)
        );

        assert_eq!(store.flush_if_due(false).unwrap(), 0);
        store.schedule_flush_soon().unwrap();
        assert_eq!(store.flush_if_due(false).unwrap(), 0);
        assert_eq!(store.flush_if_due(true).unwrap(), 1);
        assert_eq!(store.flush_if_due(true).unwrap(), 0);

        let status = store.status().unwrap();
        assert_eq!(
            (status.revision, status.played_count, status.pending_count),
            (3, 1, 0)
        );
        let files = batch_files(&batches_dir);
        assert_eq!(files.len(), 1);
        let name = files[0].file_name().unwrap().to_str().unwrap();
        assert!(name.ends_with("-0000000000000001.jsonl"), "{name}");
        let events = read_events(&files[0]);
        assert_eq!(events.len(), 1);
        assert_eq!(events[0]["type"], json!("played"));
        assert_eq!(events[0]["id"], json!("/artist/track"));
        assert_eq!(events[0]["day"], json!(19_999));
        drop(store);

        let reopened = Store::open(state_dir, batches_dir.clone()).unwrap();
        let status = reopened.status().unwrap();
        assert_eq!(
            (status.revision, status.played_count, status.pending_count),
            (3, 1, 0)
        );
        assert_eq!(reopened.ingest_available().unwrap(), 0);
        assert_eq!(batch_files(&batches_dir).len(), 1);
    }

    #[test]
    fn tags_resolve_by_clock_writer_and_retry_idempotently() {
        let dir = TestDir::new();
        let (state_dir, batches_dir) = paths(&dir);
        let store = Store::open(state_dir, batches_dir.clone()).unwrap();
        let change = |request_id: &str, tag: &str, blocked: bool, clock: i64| TagChange {
            request_id: request_id.to_owned(),
            tag: tag.to_owned(),
            blocked,
            clock,
        };

        assert_eq!(
            store
                .set_tags(&[change("op1", " Chill ", true, 10)])
                .unwrap(),
            vec!["op1".to_owned()]
        );
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (2, 1));
        assert_eq!(status.tags, vec!["chill".to_owned()]);

        assert_eq!(
            store
                .set_tags(&[change("op1", "chill", false, 20)])
                .unwrap(),
            vec!["op1".to_owned()]
        );
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (2, 1));
        assert_eq!(status.tags, vec!["chill".to_owned()]);

        assert_eq!(
            store
                .set_tags(&[change("op2", "CHILL", false, 5)])
                .unwrap(),
            vec!["op2".to_owned()]
        );
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (3, 2));
        assert!(status.tags.is_empty());

        assert_eq!(
            store
                .set_tags(&[change("op3", "chill", true, 12)])
                .unwrap(),
            vec!["op3".to_owned()]
        );
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (4, 3));
        assert_eq!(status.tags, vec!["chill".to_owned()]);

        assert_eq!(
            store
                .set_tags(&[change("op4", " Focus ", true, 1)])
                .unwrap(),
            vec!["op4".to_owned()]
        );
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (5, 4));
        assert_eq!(
            status.tags,
            vec!["chill".to_owned(), "focus".to_owned()]
        );

        assert_eq!(store.flush_if_due(true).unwrap(), 4);
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (5, 0));
        assert_eq!(
            status.tags,
            vec!["chill".to_owned(), "focus".to_owned()]
        );
        let files = batch_files(&batches_dir);
        assert_eq!(files.len(), 1);
        let events = read_events(&files[0]);
        assert_eq!(events.len(), 4);
        let expected = [
            ("op1", "chill", true, 10_i64),
            ("op2", "chill", false, 11),
            ("op3", "chill", true, 12),
            ("op4", "focus", true, 13),
        ];
        for (event, (op, tag, blocked, clock)) in events.iter().zip(expected) {
            assert_eq!(event["type"], json!("tag"));
            assert_eq!(event["op"], json!(op));
            assert_eq!(event["tag"], json!(tag));
            assert_eq!(event["blocked"], json!(blocked));
            assert_eq!(event["clock"], json!(clock));
            assert_eq!(event["writer"], json!(store.writer_id.as_str()));
        }

        let err = store
            .set_tags(&[
                change("rollback-ok", "Jazz", true, 20),
                change("bad", "   ", true, 21),
            ])
            .unwrap_err()
            .to_string();
        assert!(err.contains("invalid music tag"), "{err}");
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (5, 0));
        assert_eq!(
            status.tags,
            vec!["chill".to_owned(), "focus".to_owned()]
        );

        assert_eq!(
            store
                .set_tags(&[change("rollback-ok", "Jazz", true, 20)])
                .unwrap(),
            vec!["rollback-ok".to_owned()]
        );
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (6, 1));
        assert_eq!(
            status.tags,
            vec![
                "chill".to_owned(),
                "focus".to_owned(),
                "jazz".to_owned()
            ]
        );

        let err = store
            .set_tags(&[change("", "rock", true, 30)])
            .unwrap_err()
            .to_string();
        assert!(err.contains("invalid music request identifier"), "{err}");
    }

    #[test]
    fn matches_spotify_and_soundcloud_history_across_formats() {
        let dir = TestDir::new();
        let (state_dir, batches_dir) = paths(&dir);
        let store = Store::open(state_dir, batches_dir).unwrap();
        store
            .record_plays(&[
                PlayRecord {
                    request_id: "p1".to_owned(),
                    track_id: "spotify:blue monday::new order".to_owned(),
                    day: 20_000,
                },
                PlayRecord {
                    request_id: "p2".to_owned(),
                    track_id: "spotify:cool song::some artist".to_owned(),
                    day: 20_000,
                },
                PlayRecord {
                    request_id: "p3".to_owned(),
                    track_id: "/someuser/blue-monday?utm_source=x".to_owned(),
                    day: 20_001,
                },
            ])
            .unwrap();
        let spotify =
            |request_id: &str, title: Option<&str>, artist: Option<&str>| MatchCandidate {
                request_id: request_id.to_owned(),
                kind: "spotify".to_owned(),
                track_id: None,
                title: title.map(str::to_owned),
                artist: artist.map(str::to_owned),
                user: None,
            };
        let soundcloud = |request_id: &str,
                          track_id: Option<&str>,
                          title: Option<&str>,
                          user: Option<&str>| MatchCandidate {
            request_id: request_id.to_owned(),
            kind: "soundcloud".to_owned(),
            track_id: track_id.map(str::to_owned),
            title: title.map(str::to_owned),
            artist: None,
            user: user.map(str::to_owned),
        };
        let candidates = vec![
            spotify("s1", Some("  Blue Monday "), Some("NEW ORDER")),
            spotify("s2", Some("Blue-Monday!"), Some("New Order, Daft Punk")),
            spotify("s3", Some("Blue Monday"), Some("someuser")),
            spotify("s4", Some("Blue Monday"), Some("Daft Punk")),
            spotify("s5", Some("Unplayed Song"), Some("Nobody")),
            spotify("s6", Some("   "), Some("New Order")),
            soundcloud("sc1", Some("/someuser/blue-monday?si=abc"), None, None),
            soundcloud(
                "sc2",
                Some("/other/blue-monday-remix"),
                Some("Blue Monday official video"),
                Some("New Order"),
            ),
            soundcloud(
                "sc3",
                Some("/other/blue-monday-remix"),
                Some("Blue Monday"),
                Some("Daft Punk"),
            ),
            soundcloud(
                "sc4",
                Some("/x/prefix-cool-song"),
                None,
                Some("Some Artist"),
            ),
            soundcloud(
                "sc5",
                Some("/x/unknown-thing"),
                Some("Some Other Song"),
                Some("Nobody"),
            ),
        ];
        let results = store.match_candidates(&candidates).unwrap();
        let got = results
            .into_iter()
            .map(|result| (result.request_id, result.played))
            .collect::<Vec<_>>();
        let expected = [
            ("s1", true),
            ("s2", true),
            ("s3", true),
            ("s4", false),
            ("s5", false),
            ("s6", false),
            ("sc1", true),
            ("sc2", true),
            ("sc3", false),
            ("sc4", true),
            ("sc5", false),
        ];
        assert_eq!(
            got,
            expected
                .iter()
                .map(|(id, played)| ((*id).to_owned(), *played))
                .collect::<Vec<_>>()
        );

        let err = store
            .match_candidates(&[MatchCandidate {
                request_id: "bad-kind".to_owned(),
                kind: "youtube".to_owned(),
                track_id: Some("/a/b".to_owned()),
                title: None,
                artist: None,
                user: None,
            }])
            .unwrap_err()
            .to_string();
        assert!(
            err.contains("unsupported music match kind: youtube"),
            "{err}"
        );

        let err = store
            .match_candidates(&[soundcloud("sc6", None, Some("Blue Monday"), None)])
            .unwrap_err()
            .to_string();
        assert!(err.contains("missing its track identifier"), "{err}");

        let err = store
            .match_candidates(&[spotify("", Some("Blue Monday"), Some("New Order"))])
            .unwrap_err()
            .to_string();
        assert!(
            err.contains("invalid music request identifier"),
            "{err}"
        );
    }

    #[test]
    fn handle_request_enforces_limits_and_rolls_back_invalid_batches() {
        let dir = TestDir::new();
        let (state_dir, batches_dir) = paths(&dir);
        let store = Store::open(state_dir, batches_dir).unwrap();
        let valid_play = json!({
            "request_id": "req-1",
            "track_id": "/artist/track",
            "day": 20_000
        });

        let err = store
            .handle_request(
                "records",
                json!({"version": 2, "records": [valid_play.clone()]}),
            )
            .unwrap_err()
            .to_string();
        assert!(err.contains("invalid music record batch"), "{err}");

        for action in ["records", "tags_set", "match"] {
            let err = store
                .handle_request(action, json!({"version": 1, "records": []}))
                .unwrap_err()
                .to_string();
            assert!(err.contains("invalid music"), "{action}: {err}");
        }

        let records = (0..501)
            .map(|index| {
                json!({
                    "request_id": format!("r{index}"),
                    "track_id": "/a/b",
                    "day": 20_000
                })
            })
            .collect::<Vec<_>>();
        assert!(store
            .handle_request("records", json!({"version": 1, "records": records}))
            .is_err());

        let tags = (0..201)
            .map(|index| {
                json!({
                    "request_id": format!("t{index}"),
                    "tag": "x",
                    "blocked": true,
                    "clock": 1
                })
            })
            .collect::<Vec<_>>();
        let err = store
            .handle_request("tags_set", json!({"version": 1, "records": tags}))
            .unwrap_err()
            .to_string();
        assert!(err.contains("invalid music tag batch"), "{err}");

        let matches = (0..301)
            .map(|index| {
                json!({
                    "request_id": format!("m{index}"),
                    "kind": "spotify",
                    "title": "x",
                    "artist": "y"
                })
            })
            .collect::<Vec<_>>();
        let err = store
            .handle_request("match", json!({"version": 1, "records": matches}))
            .unwrap_err()
            .to_string();
        assert!(err.contains("invalid music match batch"), "{err}");

        let err = store
            .handle_request(
                "records",
                json!({
                    "version": 1,
                    "records": [
                        valid_play,
                        {"request_id": "req-2", "track_id": "https://bad", "day": 20_000}
                    ]
                }),
            )
            .unwrap_err()
            .to_string();
        assert!(
            err.contains("must be a SoundCloud path or Spotify key"),
            "{err}"
        );
        let status = store.status().unwrap();
        assert_eq!(
            (status.revision, status.played_count, status.pending_count),
            (1, 0, 0)
        );

        let err = store
            .handle_request(
                "records",
                json!({"version": 1, "records": [{"request_id": "", "track_id": "/a/b", "day": 20_000}]}),
            )
            .unwrap_err()
            .to_string();
        assert!(err.contains("invalid music request identifier"), "{err}");

        let err = store
            .handle_request(
                "records",
                json!({"version": 1, "records": [{"request_id": "req-3", "track_id": "/a/b", "day": 0}]}),
            )
            .unwrap_err()
            .to_string();
        assert!(err.contains("outside the supported range"), "{err}");

        let err = store
            .handle_request(
                "tags_set",
                json!({
                    "version": 1,
                    "records": [
                        {"request_id": "tag-ok", "tag": "Jazz", "blocked": true, "clock": 1},
                        {"request_id": "tag-bad", "tag": " ", "blocked": true, "clock": 2}
                    ]
                }),
            )
            .unwrap_err()
            .to_string();
        assert!(err.contains("invalid music tag"), "{err}");
        let status = store.status().unwrap();
        assert_eq!((status.revision, status.pending_count), (1, 0));
        assert!(status.tags.is_empty());

        let retried = store
            .handle_request(
                "tags_set",
                json!({
                    "version": 1,
                    "records": [
                        {"request_id": "tag-ok", "tag": "Jazz", "blocked": true, "clock": 1}
                    ]
                }),
            )
            .unwrap();
        assert_eq!(retried["acks"], json!(["tag-ok"]));

        let err = store
            .handle_request("unknown", json!({}))
            .unwrap_err()
            .to_string();
        assert!(err.contains("unsupported music request"), "{err}");
    }

    #[test]
    fn handle_request_dispatches_music_actions_and_sync_now_publishes_batch() {
        let dir = TestDir::new();
        let (state_dir, batches_dir) = paths(&dir);
        let store = Store::open(state_dir, batches_dir.clone()).unwrap();

        let recorded = store
            .handle_request(
                "records",
                json!({
                    "version": 1,
                    "records": [
                        {
                            "request_id": "req-1",
                            "track_id": "spotify:blue monday::new order",
                            "day": 20_000
                        }
                    ]
                }),
            )
            .unwrap();
        assert_eq!(recorded["success"], json!(true));
        assert_eq!(recorded["version"], json!(1));
        assert_eq!(recorded["acks"], json!(["req-1"]));
        assert_eq!(recorded["revision"], json!(2));

        let status = store.handle_request("status", json!({})).unwrap();
        assert_eq!(status["status"]["played_count"], json!(1));
        assert_eq!(status["status"]["pending_count"], json!(1));

        let tags = store
            .handle_request(
                "tags_set",
                json!({
                    "version": 1,
                    "records": [
                        {"request_id": "tag-1", "tag": "Chill", "blocked": true, "clock": 1}
                    ]
                }),
            )
            .unwrap();
        assert_eq!(tags["acks"], json!(["tag-1"]));
        let tags = store.handle_request("tags", json!({})).unwrap();
        assert_eq!(tags["tags"], json!(["chill"]));

        let matched = store
            .handle_request(
                "match",
                json!({
                    "version": 1,
                    "records": [
                        {
                            "request_id": "match-1",
                            "kind": "spotify",
                            "title": "Blue Monday",
                            "artist": "New Order"
                        }
                    ]
                }),
            )
            .unwrap();
        assert_eq!(matched["results"][0]["played"], json!(true));

        let flushed = store.handle_request("sync_now", json!({})).unwrap();
        assert_eq!(flushed["published_records"], json!(2));
        assert_eq!(flushed["status"]["pending_count"], json!(0));
        let files = batch_files(&batches_dir);
        assert_eq!(files.len(), 1);
        let events = read_events(&files[0]);
        assert_eq!(events.len(), 2);
        assert_eq!(events[0]["type"], json!("played"));
        assert_eq!(events[1]["type"], json!("tag"));

        let soon = store.handle_request("flush_soon", json!({})).unwrap();
        assert_eq!(soon["success"], json!(true));
        let flushed = store.handle_request("sync_now", json!({})).unwrap();
        assert_eq!(flushed["published_records"], json!(0));
    }
}
