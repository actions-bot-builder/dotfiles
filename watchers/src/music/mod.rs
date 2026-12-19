mod import;
mod matcher;
mod recorder;
mod store;

use std::env;
use std::error::Error;
use std::path::{Path, PathBuf};
use std::sync::Arc;

type Result<T> = std::result::Result<T, Box<dyn Error + Send + Sync>>;

pub use store::Store;

pub(crate) const BATCH_SIZE: usize = 1_000;

#[derive(Debug, serde::Serialize, serde::Deserialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub(crate) enum Event {
    Played {
        id: String,
        day: i64,
    },
    Tag {
        op: String,
        tag: String,
        blocked: bool,
        clock: i64,
        writer: String,
    },
}

#[derive(Debug, serde::Deserialize)]
pub(crate) struct PlayRecord {
    pub request_id: String,
    pub track_id: String,
    pub day: i64,
}

#[derive(Debug, serde::Deserialize)]
pub(crate) struct TagChange {
    pub request_id: String,
    pub tag: String,
    pub blocked: bool,
    pub clock: i64,
}

#[derive(Debug, serde::Deserialize)]
pub(crate) struct MatchCandidate {
    pub request_id: String,
    pub kind: String,
    pub track_id: Option<String>,
    pub title: Option<String>,
    pub artist: Option<String>,
    pub user: Option<String>,
}

#[derive(serde::Deserialize)]
struct VersionedRecords<T> {
    version: u8,
    records: Vec<T>,
}

pub(crate) fn batches_dir(home: &Path) -> PathBuf {
    if let Some(path) = env::var_os("WATCHERS_MUSIC_BATCH_DIR").filter(|path| !path.is_empty()) {
        return PathBuf::from(path);
    }
    if let Some(sync_root) = env::var_os("DOTFILES_SYNC_REPO").filter(|path| !path.is_empty()) {
        return PathBuf::from(sync_root).join("music-db/v1/batches");
    }
    env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| home.join(".local/share"))
        .join("watchers/music-db/batches")
}

fn state_dir(home: &Path) -> PathBuf {
    env::var_os("XDG_STATE_HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| home.join(".local/state"))
        .join("watchers/music-db")
}

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        Some("import-v1") if args.len() == 2 => {
            let Some(home) = env::var_os("HOME") else {
                eprintln!("watchers music: HOME is missing");
                return 1;
            };
            let output = batches_dir(Path::new(&home));
            let _lock = match crate::sync_guard::lock_sync_repo_for_path(&output) {
                Ok(lock) => lock,
                Err(err) => {
                    eprintln!("watchers music: {err}");
                    return 1;
                }
            };
            match import::import_v1(Path::new(&args[1]), &output) {
                Ok(summary) => {
                    println!(
                        "Imported {} plays and {} tags into {} batches under {}",
                        summary.plays,
                        summary.tags,
                        summary.batches,
                        output.display()
                    );
                    0
                }
                Err(err) => {
                    eprintln!("watchers music: import failed: {err}");
                    1
                }
            }
        }
        Some("status") if args.len() == 1 => {
            let Some(home) = env::var_os("HOME") else {
                eprintln!("watchers music: HOME is missing");
                return 1;
            };
            match Store::open(state_dir(Path::new(&home)), batches_dir(Path::new(&home)))
                .and_then(|store| store.status())
            {
                Ok(status) => {
                    println!(
                        "Music history: {} tracks, {} pending, revision {}",
                        status.played_count, status.pending_count, status.revision
                    );
                    println!("Blacklisted tags: {}", status.tags.join(", "));
                    0
                }
                Err(err) => {
                    eprintln!("watchers music: {err}");
                    1
                }
            }
        }
        _ => {
            eprintln!("Usage: watchers music import-v1 <backup.json> | status");
            2
        }
    }
}

pub(crate) fn state_dir_for_home(home: &Path) -> PathBuf {
    state_dir(home)
}

/// Records plays from the MPRIS player, so history does not depend on the
/// Spicetify extension being loaded in a client.
pub(crate) fn spawn_recorder(store: Arc<Store>) {
    recorder::spawn(store);
}

impl Store {
    pub(crate) fn handle_request(
        &self,
        action: &str,
        payload: serde_json::Value,
    ) -> Result<serde_json::Value> {
        self.ingest_available()?;
        match action {
            "status" => Ok(serde_json::json!({
                "success": true,
                "version": 1,
                "status": self.status()?
            })),
            "tags" => Ok(serde_json::json!({
                "success": true,
                "version": 1,
                "tags": self.tags()?
            })),
            "records" => {
                let request: VersionedRecords<PlayRecord> = serde_json::from_value(payload)?;
                if request.version != 1 || request.records.is_empty() || request.records.len() > 500
                {
                    return Err("unsupported version or invalid music record batch".into());
                }
                let acks = self.record_plays(&request.records)?;
                let status = self.status()?;
                let _ = self.flush_if_due(false)?;
                Ok(serde_json::json!({
                    "success": true,
                    "version": 1,
                    "acks": acks,
                    "revision": status.revision
                }))
            }
            "tags_set" => {
                let request: VersionedRecords<TagChange> = serde_json::from_value(payload)?;
                if request.version != 1 || request.records.is_empty() || request.records.len() > 200
                {
                    return Err("unsupported version or invalid music tag batch".into());
                }
                let acks = self.set_tags(&request.records)?;
                Ok(serde_json::json!({
                    "success": true,
                    "version": 1,
                    "acks": acks
                }))
            }
            "match" => {
                let request: VersionedRecords<MatchCandidate> = serde_json::from_value(payload)?;
                if request.version != 1 || request.records.is_empty() || request.records.len() > 300
                {
                    return Err("unsupported version or invalid music match batch".into());
                }
                let results = self.match_candidates(&request.records)?;
                let status = self.status()?;
                Ok(serde_json::json!({
                    "success": true,
                    "version": 1,
                    "revision": status.revision,
                    "results": results
                }))
            }
            "flush_soon" => {
                self.schedule_flush_soon()?;
                Ok(serde_json::json!({"success": true, "version": 1}))
            }
            "sync_now" => {
                let published_records = self.flush_if_due(true)?;
                let status = self.status()?;
                Ok(serde_json::json!({
                    "success": true,
                    "version": 1,
                    "published_records": published_records,
                    "status": status
                }))
            }
            _ => Err(format!("unsupported music request: {action}").into()),
        }
    }
}
