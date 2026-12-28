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
                    let raw_tags = map.next_value::<Vec<String>>()?;
                    let mut tags = Vec::with_capacity(raw_tags.len());
                    for raw_tag in raw_tags {
                        if raw_tag.trim().is_empty() {
                            continue;
                        }
                        tags.push(
                            super::store::normalize_tag(&raw_tag).map_err(M::Error::custom)?,
                        );
                    }
                    self.0.tags = tags;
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
            super::store::validate_track(&id, day).map_err(M::Error::custom)?;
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
        rust_common::time::local_day_from_millis(number as i64)
    } else {
        Some(number.floor() as i64)
    }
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

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{json, Value};
    use std::collections::BTreeSet;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-music-import-{}-{}",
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

    fn batch_names(batches: &Path) -> Vec<String> {
        let mut names = fs::read_dir(batches)
            .unwrap()
            .filter_map(std::result::Result::ok)
            .map(|entry| entry.file_name().to_string_lossy().into_owned())
            .filter(|name| name.ends_with(".jsonl"))
            .collect::<Vec<_>>();
        names.sort();
        names
    }

    fn read_events(path: &Path) -> Vec<Value> {
        fs::read_to_string(path)
            .unwrap()
            .lines()
            .map(|line| serde_json::from_str(line).unwrap())
            .collect()
    }

    #[test]
    fn imports_legacy_plays_and_dedupes_tags() {
        let dir = TestDir::new();
        let source = dir.0.join("backup.json");
        let batches = dir.0.join("batches");
        fs::write(
            &source,
            serde_json::to_vec(&json!({
                "exported_at": "2024-01-01",
                "played": {
                    "/artist/track?utm_source=mail": 20_000,
                    "/other/song": 20_001.9,
                    "spotify:Blue Monday::New Order": 20_002
                },
                "tags": [" Chill ", "chill", "", "  ", "Focus"],
                "nested": {"ignored": true}
            }))
            .unwrap(),
        )
        .unwrap();

        let summary = import_v1(&source, &batches).unwrap();
        assert_eq!((summary.plays, summary.tags, summary.batches), (3, 2, 1));
        let fingerprint = fingerprint_file(&source).unwrap();
        let files = batch_names(&batches);
        assert_eq!(files, vec![format!("seed-{fingerprint}-000001.jsonl")]);
        let events = read_events(&batches.join(&files[0]));
        assert_eq!(events.len(), 5);

        let plays = events
            .iter()
            .filter(|event| event["type"] == json!("played"))
            .map(|event| {
                (
                    event["id"].as_str().unwrap().to_owned(),
                    event["day"].as_i64().unwrap(),
                )
            })
            .collect::<BTreeSet<_>>();
        assert_eq!(
            plays,
            BTreeSet::from([
                ("/artist/track".to_owned(), 20_000_i64),
                ("/other/song".to_owned(), 20_001_i64),
                ("spotify:Blue Monday::New Order".to_owned(), 20_002_i64),
            ])
        );
        let tags = events
            .iter()
            .filter(|event| event["type"] == json!("tag"))
            .map(|event| {
                (
                    event["op"].as_str().unwrap().to_owned(),
                    event["tag"].as_str().unwrap().to_owned(),
                    event["blocked"].as_bool().unwrap(),
                    event["clock"].as_i64().unwrap(),
                    event["writer"].as_str().unwrap().to_owned(),
                )
            })
            .collect::<Vec<_>>();
        assert_eq!(
            tags,
            vec![
                (
                    format!("seed:{fingerprint}:0"),
                    "chill".to_owned(),
                    true,
                    1,
                    "import".to_owned(),
                ),
                (
                    format!("seed:{fingerprint}:1"),
                    "focus".to_owned(),
                    true,
                    1,
                    "import".to_owned(),
                ),
            ]
        );
        assert!(!batches.join(format!(".music-import-{fingerprint}.tmp")).exists());
    }

    #[test]
    fn reimporting_same_source_is_idempotent_and_changed_source_adds_new_seed_batch() {
        let dir = TestDir::new();
        let source = dir.0.join("backup.json");
        let batches = dir.0.join("batches");
        fs::write(&source, br#"{"played":{"/a/b":20000}}"#).unwrap();

        let first = import_v1(&source, &batches).unwrap();
        assert_eq!((first.plays, first.tags, first.batches), (1, 0, 1));
        let first_fingerprint = fingerprint_file(&source).unwrap();
        let first_file = batches.join(format!("seed-{first_fingerprint}-000001.jsonl"));
        let first_bytes = fs::read(&first_file).unwrap();

        let again = import_v1(&source, &batches).unwrap();
        assert_eq!((again.plays, again.tags, again.batches), (1, 0, 1));
        assert_eq!(fs::read(&first_file).unwrap(), first_bytes);
        assert_eq!(
            batch_names(&batches),
            vec![format!("seed-{first_fingerprint}-000001.jsonl")]
        );
        assert!(!batches
            .join(format!(".music-import-{first_fingerprint}.tmp"))
            .exists());

        fs::write(&source, br#"{"played":{"/a/b":20001}}"#).unwrap();
        let second_fingerprint = fingerprint_file(&source).unwrap();
        assert_ne!(first_fingerprint, second_fingerprint);
        let third = import_v1(&source, &batches).unwrap();
        assert_eq!((third.plays, third.tags, third.batches), (1, 0, 1));
        let mut expected = vec![
            format!("seed-{first_fingerprint}-000001.jsonl"),
            format!("seed-{second_fingerprint}-000001.jsonl"),
        ];
        expected.sort();
        assert_eq!(batch_names(&batches), expected);
    }

    #[test]
    fn invalid_sources_do_not_publish_batches_or_leave_staging_dirs() {
        let dir = TestDir::new();
        let batches = dir.0.join("batches");
        let cases: Vec<(String, &str)> = vec![
            (
                r#"{"tags":["chill"]}"#.to_string(),
                "no top-level `played` object",
            ),
            (
                r#"{"played":{},"played":{}}"#.to_string(),
                "duplicate top-level `played` key",
            ),
            (
                r#"{"played":{"/a/b":"yesterday"}}"#.to_string(),
                "invalid listening date",
            ),
            (
                r#"{"played":{"/a/b":0}}"#.to_string(),
                "invalid listening date",
            ),
            (
                r#"{"played":{"/a/b":true}}"#.to_string(),
                "invalid listening date",
            ),
            (
                r#"{"played":{"?utm=x":20000}}"#.to_string(),
                "empty track identifier after normalization",
            ),
            (
                r#"{"played":{"/a/b":100001}}"#.to_string(),
                "outside the supported range",
            ),
            (
                r#"{"played":{"not-a-track":20000}}"#.to_string(),
                "must be a SoundCloud path or Spotify key",
            ),
            (
                r#"{"played":{"/a/b":20000},"tags":"not-a-list"}"#.to_string(),
                "invalid type",
            ),
            (
                format!(
                    r#"{{"played":{{"/a/b":20000}},"tags":["{}"]}}"#,
                    "x".repeat(129)
                ),
                "invalid music tag",
            ),
            (
                format!(r#"{{"played":{{"/{}":20000}}}}"#, "x".repeat(1_024)),
                "invalid music track identifier length",
            ),
        ];
        for (index, (body, needle)) in cases.iter().enumerate() {
            let source = dir.0.join(format!("bad-{index}.json"));
            fs::write(&source, body).unwrap();
            let err = import_v1(&source, &batches).unwrap_err().to_string();
            assert!(err.contains(needle), "case {index}: {err}");
            assert!(
                fs::read_dir(&batches).unwrap().next().is_none(),
                "case {index} left files in {}: {:?}",
                batches.display(),
                fs::read_dir(&batches)
                    .unwrap()
                    .filter_map(std::result::Result::ok)
                    .map(|entry| entry.file_name())
                    .collect::<Vec<_>>()
            );
        }
    }

    #[test]
    fn invalid_import_cannot_poison_store_open() {
        let dir = TestDir::new();
        let state = dir.0.join("state");
        let batches = dir.0.join("batches");
        for (index, body) in [
            r#"{"played":{"/a/b":100001}}"#.to_string(),
            r#"{"played":{"not-a-track":20000}}"#.to_string(),
            format!(
                r#"{{"played":{{"/a/b":20000}},"tags":["{}"]}}"#,
                "x".repeat(129)
            ),
        ]
        .into_iter()
        .enumerate()
        {
            let source = dir.0.join(format!("poison-{index}.json"));
            fs::write(&source, body).unwrap();
            assert!(import_v1(&source, &batches).is_err());
            let store = crate::music::Store::open(state.clone(), batches.clone()).unwrap();
            assert_eq!(store.ingest_available().unwrap(), 0);
            assert!(batch_names(&batches).is_empty());
        }
    }

    #[test]
    fn failed_import_after_staged_batch_cleans_up_without_publishing() {
        let dir = TestDir::new();
        let source = dir.0.join("partial.json");
        let batches = dir.0.join("batches");
        let mut body = String::from("{\"played\":{");
        for index in 0..BATCH_SIZE {
            if index > 0 {
                body.push(',');
            }
            body.push_str(&format!("\"/u/t{index:04}\":20000"));
        }
        body.push_str(",\"/u/never\":\"bad\"}}");
        fs::write(&source, body).unwrap();

        let err = import_v1(&source, &batches).unwrap_err().to_string();
        assert!(err.contains("invalid listening date"), "{err}");
        assert!(batch_names(&batches).is_empty());
        assert!(
            fs::read_dir(&batches).unwrap().next().is_none(),
            "failed import left files behind"
        );
    }

    #[test]
    fn splits_large_imports_into_ordered_batches() {
        let dir = TestDir::new();
        let source = dir.0.join("large.json");
        let batches = dir.0.join("batches");
        let count = BATCH_SIZE + 1;
        let mut body = String::from("{\"played\":{");
        for index in 0..count {
            if index > 0 {
                body.push(',');
            }
            body.push_str(&format!(
                "\"/u/t{index:04}\":{}",
                20_000 + index as i64
            ));
        }
        body.push_str("}}");
        fs::write(&source, body).unwrap();

        let summary = import_v1(&source, &batches).unwrap();
        assert_eq!(
            (summary.plays, summary.tags, summary.batches),
            (count as u64, 0, 2)
        );
        let fingerprint = fingerprint_file(&source).unwrap();
        let files = batch_names(&batches);
        assert_eq!(
            files,
            vec![
                format!("seed-{fingerprint}-000001.jsonl"),
                format!("seed-{fingerprint}-000002.jsonl"),
            ]
        );
        let first = read_events(&batches.join(&files[0]));
        let second = read_events(&batches.join(&files[1]));
        assert_eq!(first.len(), BATCH_SIZE);
        assert_eq!(second.len(), 1);
        assert_eq!(first[0]["type"], json!("played"));
        assert_eq!(
            second[0]["id"],
            json!(format!("/u/t{:04}", BATCH_SIZE))
        );
        assert_eq!(second[0]["day"], json!(20_000 + BATCH_SIZE as i64));
    }

    #[test]
    fn legacy_day_and_fingerprint_helpers() {
        assert_eq!(legacy_day(&json!(20_000)), Some(20_000));
        assert_eq!(legacy_day(&json!(20_000.9)), Some(20_000));
        assert_eq!(legacy_day(&json!(0)), None);
        assert_eq!(legacy_day(&json!(-0.5)), None);
        assert_eq!(legacy_day(&json!("20000")), None);
        assert_eq!(legacy_day(&json!(null)), None);
        assert_eq!(legacy_day(&json!(true)), None);
        assert_eq!(legacy_day(&json!(1e300)), None);

        let day = legacy_day(&json!(1_700_000_000_000_i64)).unwrap();
        assert!((19_000..=20_000).contains(&day), "unexpected day {day}");
        let threshold_day = legacy_day(&json!(100_000_000_000_i64)).unwrap();
        assert!(
            threshold_day < 10_000,
            "expected millis conversion, got {threshold_day}"
        );

        assert_eq!(normalize_track_id("/a/b?utm=1"), "/a/b");
        assert_eq!(
            normalize_track_id("spotify:title?with?question::artist"),
            "spotify:title?with?question::artist"
        );

        let dir = TestDir::new();
        let source = dir.0.join("source.json");
        fs::write(&source, b"abc").unwrap();
        let first = fingerprint_file(&source).unwrap();
        assert_eq!(fingerprint_file(&source).unwrap(), first);
        assert_eq!(first.len(), 16);
        assert!(first.chars().all(|ch| ch.is_ascii_hexdigit()));
        fs::write(&source, b"abd").unwrap();
        assert_ne!(fingerprint_file(&source).unwrap(), first);
    }
}
