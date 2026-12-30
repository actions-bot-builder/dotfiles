//! Event-driven adapter for the existing MyToolbox status files.

use crate::plasmoids::export::{Publisher, Status};
use inotify::{Inotify, WatchMask};
use serde_json::{json, Map, Value};
use std::fs::{self, OpenOptions};
use std::io::{self, Read};
use std::os::fd::AsRawFd;
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime};

const MAIN_FILE: &str = "mytoolbox-status.json";
const SERVICES_FILE: &str = "mytoolbox-services-status.json";
const UPSTREAM_HEARTBEAT_INTERVAL: Duration = Duration::from_secs(60);
const UPSTREAM_STALE_AFTER: Duration = UPSTREAM_HEARTBEAT_INTERVAL.saturating_mul(2);
// Directory inotify does not report mtime-only changes to child files.
const UPSTREAM_CHECK_INTERVAL: Duration = Duration::from_secs(15);

pub fn run(publisher: Publisher) -> ! {
    loop {
        if let Err(err) = run_once(&publisher) {
            if let Err(publish_err) = publisher.fail("mytoolbox", &err) {
                eprintln!("watchers mytoolbox: {err}; could not publish error: {publish_err}");
            } else {
                eprintln!("watchers mytoolbox: {err}");
            }
            std::thread::sleep(std::time::Duration::from_secs(2));
        }
    }
}

fn run_once(publisher: &Publisher) -> Result<(), String> {
    let directory = upstream_directory();
    let mut inotify =
        Inotify::init().map_err(|err| format!("could not initialize inotify: {err}"))?;
    inotify
        .watches()
        .add(
            &directory,
            WatchMask::CLOSE_WRITE
                | WatchMask::CREATE
                | WatchMask::DELETE
                | WatchMask::MOVED_TO
                | WatchMask::MOVED_FROM
                | WatchMask::DELETE_SELF
                | WatchMask::MOVE_SELF
                | WatchMask::ONLYDIR,
        )
        .map_err(|err| format!("could not watch {}: {err}", directory.display()))?;

    let mut last_error = String::new();
    record_refresh(publisher, &directory, &mut last_error);
    let mut last_upstream_event = last_upstream_event(&directory, MAIN_FILE);
    let mut upstream_stale = false;
    let mut buffer = [0_u8; 8192];
    loop {
        if refresh_last_upstream_event(&directory, &mut last_upstream_event) {
            upstream_stale = false;
            record_refresh(publisher, &directory, &mut last_error);
        }
        if !upstream_stale && upstream_is_stale(last_upstream_event) {
            upstream_stale = true;
            publish_stale_error(publisher, &mut last_error);
        }
        let timeout = if upstream_stale {
            UPSTREAM_CHECK_INTERVAL
        } else {
            UPSTREAM_STALE_AFTER
                .saturating_sub(last_upstream_event.elapsed())
                .min(UPSTREAM_CHECK_INTERVAL)
        };
        let timeout = timeout.as_millis().clamp(1, i32::MAX as u128) as i32;
        let mut descriptor = libc::pollfd {
            fd: inotify.as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        };
        let ready = unsafe { libc::poll(&mut descriptor, 1, timeout) };
        if ready < 0 {
            let error = io::Error::last_os_error();
            if error.kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(format!("could not wait for MyToolbox file events: {error}"));
        }
        if ready == 0 {
            continue;
        }
        if descriptor.revents & (libc::POLLERR | libc::POLLNVAL) != 0 {
            return Err("MyToolbox inotify descriptor became invalid".into());
        }
        let events = inotify
            .read_events_blocking(&mut buffer)
            .map_err(|err| format!("could not read MyToolbox file events: {err}"))?;
        let mut changed = false;
        let mut main_changed = false;
        for event in events {
            if event.mask.intersects(
                inotify::EventMask::DELETE_SELF
                    | inotify::EventMask::MOVE_SELF
                    | inotify::EventMask::IGNORED,
            ) {
                return Err(format!(
                    "MyToolbox status directory moved or disappeared: {}",
                    directory.display()
                ));
            }
            if let Some(name) = event.name {
                if name == MAIN_FILE {
                    changed = true;
                    main_changed = true;
                } else if name == SERVICES_FILE {
                    changed = true;
                }
            }
        }
        if changed {
            // Atomic rename produces MOVED_TO on the parent. Delay only long enough to coalesce
            // a producer's paired writes; no child process or timer is involved.
            std::thread::sleep(std::time::Duration::from_millis(30));
            if main_changed {
                last_upstream_event = Instant::now();
                upstream_stale = false;
            }
            refresh_after_file_change(publisher, &directory, &mut last_error, upstream_stale);
        }
    }
}

fn refresh_after_file_change(
    publisher: &Publisher,
    directory: &Path,
    last_error: &mut String,
    upstream_stale: bool,
) {
    if upstream_stale {
        publish_stale_error(publisher, last_error);
    } else {
        record_refresh(publisher, directory, last_error);
    }
}

fn refresh_last_upstream_event(directory: &Path, last_event: &mut Instant) -> bool {
    let observed = last_upstream_event(directory, MAIN_FILE);
    if observed <= *last_event {
        return false;
    }
    *last_event = observed;
    true
}

fn upstream_is_stale(last_event: Instant) -> bool {
    last_event.elapsed() >= UPSTREAM_STALE_AFTER
}

fn last_upstream_event(directory: &Path, file_name: &str) -> Instant {
    let modified = fs::symlink_metadata(directory.join(file_name))
        .and_then(|metadata| metadata.modified())
        .unwrap_or_else(|_| SystemTime::now());
    let age = SystemTime::now()
        .duration_since(modified)
        .unwrap_or_default();
    Instant::now().checked_sub(age).unwrap_or_else(Instant::now)
}

fn record_refresh(publisher: &Publisher, directory: &Path, last_error: &mut String) {
    match refresh(publisher, directory) {
        Ok(()) => last_error.clear(),
        Err(error) if error != *last_error => {
            eprintln!("watchers mytoolbox: {error}");
            *last_error = error;
        }
        Err(_) => {}
    }
}

fn publish_stale_error(publisher: &Publisher, last_error: &mut String) {
    let error = format!(
        "MyToolbox status files have not changed for {} seconds",
        UPSTREAM_STALE_AFTER.as_secs()
    );
    let message = publisher.fail("mytoolbox", &error).err().map_or_else(
        || error.to_string(),
        |publish_error| format!("{error}; could not publish error: {publish_error}"),
    );
    if message != *last_error {
        eprintln!("watchers mytoolbox: {message}");
        *last_error = message;
    }
}

fn upstream_directory() -> PathBuf {
    if Path::new("/dev/shm").is_dir() {
        PathBuf::from("/dev/shm")
    } else {
        std::env::temp_dir()
    }
}

fn refresh(publisher: &Publisher, directory: &Path) -> Result<(), String> {
    match read_combined(directory) {
        Ok(data) => publisher
            .publish("mytoolbox", Status::Ok, None, data)
            .map(|_| ())
            .map_err(|error| format!("could not publish status: {error}")),
        Err(error) => match publisher.fail("mytoolbox", &error) {
            Ok(_) => Err(error),
            Err(publish_error) => Err(format!("{error}; could not publish error: {publish_error}")),
        },
    }
}

fn read_combined(directory: &Path) -> Result<Value, String> {
    let main_path = directory.join(MAIN_FILE);
    let text = read_owned_status_file(&main_path)
        .map_err(|err| format!("could not read {}: {err}", main_path.display()))?;
    let main: Value = serde_json::from_str(&text)
        .map_err(|err| format!("invalid {}: {err}", main_path.display()))?;
    let services_path = directory.join(SERVICES_FILE);
    let services = match read_owned_status_file(&services_path) {
        Ok(text) => serde_json::from_str::<Value>(&text)
            .map_err(|err| format!("invalid {}: {err}", services_path.display()))?,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => json!({"failed_services": []}),
        Err(err) => return Err(format!("could not read {}: {err}", services_path.display())),
    };
    normalize(main, services)
}

fn read_owned_status_file(path: &Path) -> io::Result<String> {
    let mut file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open(path)?;
    let metadata = file.metadata()?;
    if !metadata.is_file() || metadata.uid() != unsafe { libc::getuid() } {
        return Err(io::Error::new(
            io::ErrorKind::PermissionDenied,
            "status file is not a regular file owned by the current user",
        ));
    }
    let mut text = String::new();
    file.read_to_string(&mut text)?;
    Ok(text)
}

fn normalize(main: Value, services: Value) -> Result<Value, String> {
    let mut main = match main {
        Value::Object(fields) => fields,
        _ => return Err("MyToolbox status must be a JSON object".into()),
    };
    let mut services = match services {
        Value::Object(fields) => fields,
        _ => return Err("MyToolbox services status must be a JSON object".into()),
    };
    for key in [
        "remote_errors",
        "blocked",
        "remotes",
        "links",
        "twitch_streams",
        "rss_news",
    ] {
        if main.get(key).is_some_and(|value| !value.is_array()) {
            return Err(format!("MyToolbox field '{key}' must be an array"));
        }
    }
    for key in ["dotfiles_error", "dotfiles_status", "dotfiles_last_sync"] {
        if main.get(key).is_some_and(|value| !value.is_string()) {
            return Err(format!("MyToolbox field '{key}' must be a string"));
        }
    }
    if services
        .get("failed_services")
        .is_some_and(|value| !value.is_array())
    {
        return Err("MyToolbox field 'failed_services' must be an array".into());
    }

    let remote_errors = sorted_strings(&mut main, "remote_errors");
    let blocked = sorted_strings(&mut main, "blocked");
    let remotes = normalize_remotes(&mut main);
    // Share links, each remote's file history, live Twitch channels, and
    // plugin-owned fields stay opaque here: the producer owns their shape and
    // order, and the plasmoid renders them directly. Move the parsed values
    // instead of cloning them so the adapter keeps only one copy in memory.
    let links = take_array(&mut main, "links");
    let twitch_streams = take_array(&mut main, "twitch_streams");
    let rss_news = take_array(&mut main, "rss_news");
    let dotfiles_error = take_string(&mut main, "dotfiles_error");
    let dotfiles_status = take_string(&mut main, "dotfiles_status");
    let dotfiles_last_sync = take_string(&mut main, "dotfiles_last_sync");
    let dotfiles_paused = matches!(main.remove("dotfiles_paused"), Some(Value::Bool(true)));
    let failed_services = take_array(&mut services, "failed_services");
    // The export envelope owns timestamps; drop the legacy producer metadata.
    main.remove("timestamp");

    let mut data = Map::new();
    data.insert("remote_errors".into(), json!(remote_errors));
    data.insert("dotfiles_error".into(), json!(dotfiles_error));
    data.insert("dotfiles_status".into(), json!(dotfiles_status));
    data.insert("dotfiles_last_sync".into(), json!(dotfiles_last_sync));
    data.insert("dotfiles_paused".into(), json!(dotfiles_paused));
    data.insert("blocked".into(), json!(blocked));
    data.insert("remotes".into(), Value::Array(remotes));
    data.insert("links".into(), Value::Array(links));
    data.insert("twitch_streams".into(), Value::Array(twitch_streams));
    data.insert("rss_news".into(), Value::Array(rss_news));
    data.insert("failed_services".into(), Value::Array(failed_services));
    // Preserve every plugin-owned field unchanged; each plugin owns its schema
    // and formatting, and the shared adapter does not interpret it.
    for (key, value) in main {
        data.insert(key, value);
    }
    Ok(Value::Object(data))
}

fn normalize_remotes(fields: &mut Map<String, Value>) -> Vec<Value> {
    let mut remotes = take_array(fields, "remotes");
    remotes.sort_by(|a, b| {
        let name_a = a.get("name").and_then(Value::as_str).unwrap_or_default();
        let name_b = b.get("name").and_then(Value::as_str).unwrap_or_default();
        name_a.cmp(name_b)
    });
    remotes
}

fn sorted_strings(fields: &mut Map<String, Value>, key: &str) -> Vec<String> {
    let mut items = take_array(fields, key)
        .into_iter()
        .map(|value| match value {
            Value::String(value) => value,
            other => other.to_string(),
        })
        .collect::<Vec<_>>();
    items.sort();
    items
}

fn take_array(fields: &mut Map<String, Value>, key: &str) -> Vec<Value> {
    match fields.remove(key) {
        Some(Value::Array(values)) => values,
        _ => Vec::new(),
    }
}

fn take_string(fields: &mut Map<String, Value>, key: &str) -> String {
    match fields.remove(key) {
        Some(Value::String(value)) => value,
        _ => String::new(),
    }
}

#[cfg(test)]
mod tests {
    use super::{
        last_upstream_event, normalize, read_combined, refresh_after_file_change,
        refresh_last_upstream_event, upstream_is_stale, MAIN_FILE, SERVICES_FILE,
        UPSTREAM_HEARTBEAT_INTERVAL, UPSTREAM_STALE_AFTER,
    };
    use crate::plasmoids::export::{Publisher, Status};
    use serde_json::json;
    use std::fs::{self, File};
    use std::path::PathBuf;
    use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

    struct TempDir(PathBuf);

    impl TempDir {
        fn new() -> Self {
            let id = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap()
                .as_nanos();
            let path = std::env::temp_dir().join(format!(
                "watchers-mytoolbox-inotify-{}-{id}",
                std::process::id()
            ));
            fs::create_dir(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn observes_mtime_only_status_refreshes() {
        let directory = TempDir::new();
        let status_path = directory.0.join(MAIN_FILE);
        fs::write(&status_path, "{}").unwrap();
        File::open(&status_path)
            .unwrap()
            .set_modified(SystemTime::now() - UPSTREAM_STALE_AFTER - Duration::from_secs(1))
            .unwrap();
        let mut last_event = last_upstream_event(&directory.0, MAIN_FILE);
        assert!(last_event.elapsed() >= UPSTREAM_STALE_AFTER);

        File::open(&status_path)
            .unwrap()
            .set_modified(SystemTime::now() + Duration::from_secs(2))
            .unwrap();
        assert!(refresh_last_upstream_event(&directory.0, &mut last_event));
        assert!(last_event.elapsed() < UPSTREAM_STALE_AFTER);
    }

    #[test]
    fn tolerates_a_delayed_minute_heartbeat_before_marking_upstream_stale() {
        let after_expected_heartbeat =
            Instant::now() - UPSTREAM_HEARTBEAT_INTERVAL - Duration::from_secs(1);
        assert!(!upstream_is_stale(after_expected_heartbeat));

        let beyond_grace = Instant::now() - UPSTREAM_STALE_AFTER - Duration::from_secs(1);
        assert!(upstream_is_stale(beyond_grace));
    }

    #[test]
    fn services_update_does_not_clear_stale_main_export() {
        let directory = TempDir::new();
        fs::write(directory.0.join(MAIN_FILE), r#"{"remote_errors":[]}"#).unwrap();
        let services_path = directory.0.join(SERVICES_FILE);
        fs::write(&services_path, r#"{"failed_services":[]}"#).unwrap();
        let publisher = Publisher::at(directory.0.join("exports")).unwrap();
        let mut last_error = String::new();

        refresh_after_file_change(&publisher, &directory.0, &mut last_error, true);
        fs::write(
            &services_path,
            r#"{"failed_services":[{"name":"watchers.service"}]}"#,
        )
        .unwrap();
        refresh_after_file_change(&publisher, &directory.0, &mut last_error, true);
        assert_eq!(
            publisher.read("mytoolbox").unwrap().unwrap().status,
            Status::Error
        );

        refresh_after_file_change(&publisher, &directory.0, &mut last_error, false);
        assert_eq!(
            publisher.read("mytoolbox").unwrap().unwrap().status,
            Status::Ok
        );
    }

    #[test]
    fn normalizes_shared_status_and_passes_plugin_fields_through() {
        let data = normalize(
            json!({
                "timestamp":"2026-12-08T10:00:00Z",
                "remote_errors":["z","a"],
                "blocked":["remote-b"],
                "dotfiles_error":"sync failed",
                "dotfiles_status":"Dirty",
                "dotfiles_last_sync":"2026-12-08T09:00:00Z",
                "dotfiles_paused":true,
                "l4d2":[
                    {"name":"Custom Server","map":"uf1_rooftops","players":9,"highlight":true},
                    {"name":"Alpha Server","map":"Dead Center (Hotel)","players":17,"highlight":false}
                ],
                "l4d2_last_check":"2026-12-08T09:30:00Z",
                "remotes":[{"name":"sync","latest_files":[{"path":"a.mkv","status":65}]}],
                "links":[{"target":"a.mkv","remote":"example-remote:sync","url":"https://example.com/a"}],
                "twitch_streams":[{"login":"streamer","name":"Streamer","title":"Live","avatar_url":"https://cdn/avatar.png"}],
                "rss_news":[{"title":"Feed story","url":"https://example.com/story","source":"Example","published":"2026-12-08T09:45:00Z"}]
            }),
            json!({"failed_services":[{"name":"Watchers","since":1}]}),
        )
        .unwrap();
        assert_eq!(data["remote_errors"], json!(["a", "z"]));
        assert_eq!(data["blocked"], json!(["remote-b"]));
        // Per-remote file history and share links pass through untouched: the
        // plasmoid renders their fields directly.
        assert_eq!(data["remotes"][0]["latest_files"][0]["path"], "a.mkv");
        assert_eq!(data["links"][0]["target"], "a.mkv");
        assert_eq!(data["twitch_streams"][0]["login"], "streamer");
        assert_eq!(
            data["twitch_streams"][0]["avatar_url"],
            "https://cdn/avatar.png"
        );
        assert_eq!(data["rss_news"][0]["title"], "Feed story");
        assert_eq!(data["rss_news"][0]["url"], "https://example.com/story");
        assert_eq!(data["dotfiles_status"], "Dirty");
        assert_eq!(data["dotfiles_last_sync"], "2026-12-08T09:00:00Z");
        assert_eq!(data["dotfiles_paused"], true);
        assert!(data.get("timestamp").is_none());
        assert_eq!(
            data["l4d2"],
            json!([
                {"name":"Custom Server","map":"uf1_rooftops","players":9,"highlight":true},
                {"name":"Alpha Server","map":"Dead Center (Hotel)","players":17,"highlight":false}
            ])
        );
        assert_eq!(data["l4d2_last_check"], "2026-12-08T09:30:00Z");
        for key in ["l4d2_enabled", "l4d2_last_check_ms", "l4d2_servers"] {
            assert!(data.get(key).is_none(), "{key} should not be synthesized");
        }
        assert_eq!(data["failed_services"][0]["name"], "Watchers");
    }

    #[test]
    fn omits_plugin_fields_when_the_plugin_is_disabled() {
        let data = normalize(json!({"remote_errors":[]}), json!({"failed_services":[]})).unwrap();
        assert!(data.get("l4d2").is_none());
        assert!(data.get("l4d2_last_check").is_none());
    }

    #[test]
    fn preserves_twitch_streams_and_embed_metadata_in_producer_order() {
        let streams = json!([
            {
                "login": "second_channel",
                "name": "Second Channel",
                "title": "Late night synthwave",
                "category": "Music & DJs",
                "avatar_url": "https://cdn.example/second.png"
            },
            {
                "login": "first_channel",
                "name": "First Channel",
                "title": "Speedrun practice",
                "category": "Games & Demos",
                "avatar_url": "https://cdn.example/first.png"
            }
        ]);
        let data = normalize(
            json!({
                "twitch_streams": streams.clone(),
                "future_plugin_field": {"login": "untouched"}
            }),
            json!({"failed_services": []}),
        )
        .unwrap();

        // Live channels reach the plasmoid unchanged so clicking a row can use
        // the exact login, title, category, and avatar fields the producer sent.
        assert_eq!(data["twitch_streams"], streams);
        assert_eq!(data["twitch_streams"][0]["login"], "second_channel");
        assert_eq!(data["twitch_streams"][1]["category"], "Games & Demos");
        assert_eq!(data["future_plugin_field"]["login"], "untouched");
    }

    #[test]
    fn reads_twitch_streams_from_disk_and_defaults_missing_list_to_empty() {
        let directory = TempDir::new();
        let streams = json!([
            {
                "login": "disk_channel",
                "name": "Disk Channel",
                "title": "Live on disk",
                "category": "Science & Technology",
                "avatar_url": "https://cdn.example/disk.png"
            }
        ]);
        fs::write(
            directory.0.join(MAIN_FILE),
            json!({"twitch_streams": streams.clone()}).to_string(),
        )
        .unwrap();

        let data = read_combined(&directory.0).unwrap();
        assert_eq!(data["twitch_streams"], streams);
        assert_eq!(data["failed_services"], json!([]));

        let empty = normalize(json!({"remote_errors": []}), json!({})).unwrap();
        assert_eq!(empty["twitch_streams"], json!([]));
    }

    #[test]
    fn rejects_symlinked_upstream_status_files() {
        let directory = std::env::temp_dir().join(format!(
            "watchers-mytoolbox-test-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir(&directory).unwrap();
        let target = directory.join("external.json");
        std::fs::write(&target, r#"{"timestamp":"2026-12-08T10:00:00Z"}"#).unwrap();
        std::os::unix::fs::symlink(&target, directory.join(MAIN_FILE)).unwrap();

        let error = read_combined(&directory).unwrap_err();
        assert!(error.contains("could not read"));
        std::fs::remove_dir_all(directory).unwrap();
    }

    #[test]
    fn rejects_structurally_invalid_upstream_status() {
        let error = normalize(
            json!({"timestamp":"2026-12-08T10:00:00Z", "remote_errors":"offline"}),
            json!({"failed_services": []}),
        )
        .unwrap_err();
        assert!(error.contains("remote_errors"));

        let error = normalize(
            json!({"links": {"target": "a.mkv"}}),
            json!({"failed_services": []}),
        )
        .unwrap_err();
        assert!(error.contains("links"));

        let error = normalize(
            json!({"twitch_streams": {"login": "streamer"}}),
            json!({"failed_services": []}),
        )
        .unwrap_err();
        assert!(error.contains("twitch_streams"));

        let error = normalize(
            json!({"rss_news": {"title": "Feed story"}}),
            json!({"failed_services": []}),
        )
        .unwrap_err();
        assert!(error.contains("rss_news"));

        let error = normalize(
            json!({"dotfiles_status": 3}),
            json!({"failed_services": []}),
        )
        .unwrap_err();
        assert!(error.contains("dotfiles_status"));
    }
}
