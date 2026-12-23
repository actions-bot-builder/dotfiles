use super::{Event, BATCH_SIZE};
use serde::de::{DeserializeSeed, Error as DeError, IgnoredAny, MapAccess, Visitor};
use serde::Deserializer;
use serde_json::Value;
use std::error::Error;
use std::fmt;
use std::fs::{self, File, OpenOptions};
use std::io::{self, BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};

type Result<T> = std::result::Result<T, Box<dyn Error + Send + Sync>>;

#[derive(Debug, Default)]
pub(super) struct ImportSummary {
    pub plays: u64,
    pub tags: usize,
    pub batches: u64,
}

pub(super) fn import_v1(source: &Path, batches_dir: &Path) -> Result<ImportSummary> {
    let fingerprint = fingerprint_file(source)?;
    fs::create_dir_all(batches_dir)?;
    let staging_dir = batches_dir.join(format!(".music-import-{fingerprint}.tmp"));
    if staging_dir.exists() {
        fs::remove_dir_all(&staging_dir)?;
    }
    fs::create_dir(&staging_dir)?;
    let _staging_guard = StagingDir(staging_dir.clone());

    let mut sink = ImportSink {
        batches_dir: batches_dir.to_path_buf(),
        staging_dir: staging_dir.clone(),
        fingerprint,
        buffer: Vec::with_capacity(BATCH_SIZE),
        summary: ImportSummary::default(),
        tags: Vec::new(),
    };
    let file = File::open(source)?;
    let mut deserializer = serde_json::Deserializer::from_reader(BufReader::new(file));
    let seen_played = deserializer.deserialize_map(TopLevelVisitor(&mut sink))?;
    deserializer.end()?;
    if !seen_played {
        return Err("backup has no top-level `played` object".into());
    }

    sink.tags.sort();
    sink.tags.dedup();
    sink.summary.tags = sink.tags.len();
    for (index, tag) in std::mem::take(&mut sink.tags).into_iter().enumerate() {
        sink.push(Event::Tag {
            op: format!("seed:{}:{index}", sink.fingerprint),
            tag,
            blocked: true,
            clock: 1,
            writer: "import".to_string(),
        })?;
    }
    sink.flush()?;
    sink.publish()?;
    Ok(sink.summary)
}

struct StagingDir(PathBuf);

impl Drop for StagingDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

struct ImportSink {
    batches_dir: PathBuf,
    staging_dir: PathBuf,
    fingerprint: String,
    buffer: Vec<Event>,
    summary: ImportSummary,
    tags: Vec<String>,
}

impl ImportSink {
    fn push(&mut self, event: Event) -> Result<()> {
        self.buffer.push(event);
        if self.buffer.len() == BATCH_SIZE {
            self.flush()?;
        }
        Ok(())
    }

    fn flush(&mut self) -> Result<()> {
        if self.buffer.is_empty() {
            return Ok(());
        }
        let sequence = self.summary.batches + 1;
        let name = format!("seed-{}-{sequence:06}.jsonl", self.fingerprint);
        let final_path = self.staging_dir.join(name);
        let temporary = self.staging_dir.join(format!(".seed-{sequence:06}.tmp"));
        let _ = fs::remove_file(&temporary);

        let file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temporary)?;
        let mut writer = BufWriter::new(file);
        for event in &self.buffer {
            serde_json::to_writer(&mut writer, event)?;
            writer.write_all(b"\n")?;
        }
        writer.flush()?;
        writer.get_ref().sync_all()?;
        drop(writer);

        // Keep batches staged until the entire source parses successfully.
        fs::rename(&temporary, &final_path)?;
        self.summary.batches += 1;
        self.buffer.clear();
        Ok(())
    }

    fn publish(&self) -> Result<()> {
        for sequence in 1..=self.summary.batches {
            let name = format!("seed-{}-{sequence:06}.jsonl", self.fingerprint);
            fs::rename(self.staging_dir.join(&name), self.batches_dir.join(name))?;
        }
        File::open(&self.batches_dir)?.sync_all()?;
        Ok(())
    }
}

struct TopLevelVisitor<'a>(&'a mut ImportSink);

impl<'de> Visitor<'de> for TopLevelVisitor<'_> {
    type Value = bool;

    fn expecting(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str("a legacy music database object")
    }

    fn visit_map<M>(self, mut map: M) -> std::result::Result<Self::Value, M::Error>
    where
        M: MapAccess<'de>,
    {
        let mut played_seen = false;
        while let Some(key) = map.next_key::<String>()? {
            match key.as_str() {
                "played" => {
                    if played_seen {
                        return Err(M::Error::custom("duplicate top-level `played` key"));
                    }
                    played_seen = true;
                    map.next_value_seed(PlayedSeed(self.0))?;
                }
                "tags" => {
                    let tags = map.next_value::<Vec<String>>()?;
                    self.0.tags = tags
                        .into_iter()
                        .map(|tag| tag.trim().to_lowercase())
                        .filter(|tag| !tag.is_empty())
                        .collect();
                }
                _ => {
                    map.next_value::<IgnoredAny>()?;
                }
            }
        }
        Ok(played_seen)
    }
}

struct PlayedSeed<'a>(&'a mut ImportSink);

impl<'de> DeserializeSeed<'de> for PlayedSeed<'_> {
    type Value = ();

    fn deserialize<D>(self, deserializer: D) -> std::result::Result<Self::Value, D::Error>
    where
        D: Deserializer<'de>,
    {
        deserializer.deserialize_map(PlayedVisitor(self.0))
    }
}

struct PlayedVisitor<'a>(&'a mut ImportSink);

impl<'de> Visitor<'de> for PlayedVisitor<'_> {
    type Value = ();

    fn expecting(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str("a map of track identifiers to numeric dates")
    }

    fn visit_map<M>(self, mut map: M) -> std::result::Result<Self::Value, M::Error>
    where
        M: MapAccess<'de>,
    {
        while let Some(raw_id) = map.next_key::<String>()? {
            let value = map.next_value::<Value>()?;
            let Some(day) = legacy_day(&value) else {
                return Err(M::Error::custom(format!(
                    "invalid listening date for track identifier {raw_id:?}"
                )));
            };
            let id = normalize_track_id(&raw_id);
            if id.is_empty() {
                return Err(M::Error::custom(format!(
                    "empty track identifier after normalization: {raw_id:?}"
                )));
            }
            self.0.summary.plays += 1;
            self.0
                .push(Event::Played { id, day })
                .map_err(M::Error::custom)?;
        }
        Ok(())
    }
}

fn legacy_day(value: &Value) -> Option<i64> {
    let number = value.as_f64()?;
    if !number.is_finite() || number <= 0.0 || number > i64::MAX as f64 {
        return None;
    }
    if number >= 100_000_000_000.0 {
        local_day_from_millis(number as i64)
    } else {
        Some(number.floor() as i64)
    }
}

fn local_day_from_millis(milliseconds: i64) -> Option<i64> {
    let seconds = (milliseconds / 1_000) as libc::time_t;
    let mut local = unsafe { std::mem::zeroed::<libc::tm>() };
    if unsafe { libc::localtime_r(&seconds, &mut local) }.is_null() {
        return None;
    }
    Some(days_from_civil(
        i64::from(local.tm_year) + 1_900,
        i64::from(local.tm_mon) + 1,
        i64::from(local.tm_mday),
    ))
}

fn days_from_civil(year: i64, month: i64, day: i64) -> i64 {
    let adjusted_year = year - i64::from(month <= 2);
    let era = if adjusted_year >= 0 {
        adjusted_year
    } else {
        adjusted_year - 399
    } / 400;
    let year_of_era = adjusted_year - era * 400;
    let adjusted_month = month + if month > 2 { -3 } else { 9 };
    let day_of_year = (153 * adjusted_month + 2) / 5 + day - 1;
    let day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    era * 146_097 + day_of_era - 719_468
}

fn normalize_track_id(raw: &str) -> String {
    if raw.starts_with("spotify:") {
        raw.to_string()
    } else {
        raw.split('?').next().unwrap_or_default().to_string()
    }
}

fn fingerprint_file(path: &Path) -> io::Result<String> {
    // Stable FNV-1a is used only to make an import rerunnable. It is not a
    // security checksum or an integrity check for the music database.
    let mut hash = 0xcbf29ce484222325_u64;
    let mut reader = BufReader::new(File::open(path)?);
    let mut buffer = [0_u8; 64 * 1024];
    loop {
        let read = reader.read(&mut buffer)?;
        if read == 0 {
            break;
        }
        for byte in &buffer[..read] {
            hash ^= u64::from(*byte);
            hash = hash.wrapping_mul(0x100000001b3);
        }
    }
    Ok(format!("{hash:016x}"))
}
