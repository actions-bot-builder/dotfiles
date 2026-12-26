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
use std::time::{SystemTime, UNIX_EPOCH};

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

fn validate_track(track_id: &str, day: i64) -> Result<()> {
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

fn normalize_tag(tag: &str) -> Result<String> {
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
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as i64
}

fn random_id() -> Result<String> {
    let mut bytes = [0_u8; 16];
    use std::io::Read;
    File::open("/dev/urandom")?.read_exact(&mut bytes)?;
    Ok(bytes.iter().map(|byte| format!("{byte:02x}")).collect())
}
