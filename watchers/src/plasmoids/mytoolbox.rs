//! Event-driven adapter for the existing MyToolbox status files.

use crate::plasmoids::export::{Publisher, Status};
use inotify::{Inotify, WatchMask};
use serde_json::{json, Value};
use std::fs::{self, OpenOptions};
use std::io::{self, Read};
use std::os::fd::AsRawFd;
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const MAIN_FILE: &str = "mytoolbox-status.json";
const SERVICES_FILE: &str = "mytoolbox-services-status.json";
const UPSTREAM_STALE_AFTER: Duration = Duration::from_secs(60);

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
            WatchMask::MODIFY
                | WatchMask::CLOSE_WRITE
                | WatchMask::ATTRIB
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
        if !upstream_stale && last_upstream_event.elapsed() >= UPSTREAM_STALE_AFTER {
            upstream_stale = true;
            publish_stale_error(publisher, &mut last_error);
        }
        let timeout = if upstream_stale {
            -1
        } else {
            let remaining = UPSTREAM_STALE_AFTER
                .saturating_sub(last_upstream_event.elapsed())
                .as_millis();
            remaining.min(i32::MAX as u128) as i32
        };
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
            upstream_stale = true;
            publish_stale_error(publisher, &mut last_error);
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
            record_refresh(publisher, &directory, &mut last_error);
        }
    }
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
    let error = "MyToolbox status files have not changed for 60 seconds";
    let message = publisher.fail("mytoolbox", error).err().map_or_else(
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
    match read_combined(directory, now_ms()) {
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

fn read_combined(directory: &Path, now_ms: u64) -> Result<Value, String> {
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
    normalize(main, services, now_ms)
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

fn normalize(main: Value, services: Value, now_ms: u64) -> Result<Value, String> {
    if !main.is_object() {
        return Err("MyToolbox status must be a JSON object".into());
    }
    if !services.is_object() {
        return Err("MyToolbox services status must be a JSON object".into());
    }
    for key in [
        "remote_errors",
        "blocked",
        "remotes",
        "links",
        "twitch_streams",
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

    let remote_errors = sorted_strings(&main, "remote_errors");
    let blocked = sorted_strings(&main, "blocked");
    let remotes = normalize_remotes(&main);
    // Share links and each remote's file history stay opaque here: the plasmoid
    // renders their fields directly, and the producer already ordered them.
    let links = main
        .get("links")
        .and_then(Value::as_array)
        .cloned()
        .unwrap_or_default();
    // Live Twitch channels carry the login, stream title and avatar URL the
    // plasmoid renders; the producer already ordered them.
    let twitch_streams = main
        .get("twitch_streams")
        .and_then(Value::as_array)
        .cloned()
        .unwrap_or_default();
    let dotfiles_error = main
        .get("dotfiles_error")
        .and_then(Value::as_str)
        .unwrap_or_default()
        .to_string();
    let dotfiles_status = main
        .get("dotfiles_status")
        .and_then(Value::as_str)
        .unwrap_or_default()
        .to_string();
    let dotfiles_last_sync = main
        .get("dotfiles_last_sync")
        .and_then(Value::as_str)
        .unwrap_or_default()
        .to_string();
    let dotfiles_paused = main
        .get("dotfiles_paused")
        .and_then(Value::as_bool)
        .unwrap_or(false);
    let servers = l4d2_servers(&main);
    let enabled = main.get("l4d2").is_some_and(Value::is_array);
    let last_check = main
        .get("l4d2_last_check")
        .and_then(Value::as_str)
        .map(str::trim)
        .filter(|value| !value.is_empty())
        .and_then(|value| timestamp_to_ms(value, now_ms));
    let failed_services = services
        .get("failed_services")
        .and_then(Value::as_array)
        .cloned()
        .unwrap_or_default();
    Ok(json!({
        "remote_errors": remote_errors,
        "dotfiles_error": dotfiles_error,
        "dotfiles_status": dotfiles_status,
        "dotfiles_last_sync": dotfiles_last_sync,
        "dotfiles_paused": dotfiles_paused,
        "blocked": blocked,
        "remotes": remotes,
        "links": links,
        "twitch_streams": twitch_streams,
        "l4d2_enabled": enabled,
        "l4d2_last_check_ms": last_check,
        "l4d2_servers": servers,
        "failed_services": failed_services,
    }))
}

fn normalize_remotes(main: &Value) -> Vec<Value> {
    let mut remotes = main
        .get("remotes")
        .and_then(Value::as_array)
        .into_iter()
        .flatten()
        .cloned()
        .collect::<Vec<_>>();
    remotes.sort_by(|a, b| {
        let name_a = a.get("name").and_then(Value::as_str).unwrap_or_default();
        let name_b = b.get("name").and_then(Value::as_str).unwrap_or_default();
        name_a.cmp(name_b)
    });
    remotes
}

fn sorted_strings(value: &Value, key: &str) -> Vec<String> {
    let mut items = value
        .get(key)
        .and_then(Value::as_array)
        .into_iter()
        .flatten()
        .map(|value| match value {
            Value::String(value) => value.clone(),
            other => other.to_string(),
        })
        .collect::<Vec<_>>();
    items.sort();
    items
}

fn l4d2_servers(value: &Value) -> Vec<Value> {
    value
        .get("l4d2")
        .and_then(Value::as_array)
        .into_iter()
        .flatten()
        .cloned()
        .collect()
}

fn timestamp_to_ms(value: &str, now_ms: u64) -> Option<u64> {
    if let Some((hour, minute)) = parse_hhmm(value) {
        return most_recent_local_time(hour, minute, now_ms);
    }
    parse_rfc3339(value).map(|seconds| seconds.saturating_mul(1000))
}

fn parse_hhmm(value: &str) -> Option<(u32, u32)> {
    let (hour, minute) = value.split_once(':')?;
    if hour.len() != 2 || minute.len() != 2 {
        return None;
    }
    let hour = hour.parse::<u32>().ok()?;
    let minute = minute.parse::<u32>().ok()?;
    (hour < 24 && minute < 60).then_some((hour, minute))
}

fn most_recent_local_time(hour: u32, minute: u32, now_ms: u64) -> Option<u64> {
    let now_seconds = (now_ms / 1000) as libc::time_t;
    let mut local = unsafe { std::mem::zeroed::<libc::tm>() };
    if unsafe { libc::localtime_r(&now_seconds, &mut local) }.is_null() {
        return None;
    }
    local.tm_hour = hour as i32;
    local.tm_min = minute as i32;
    local.tm_sec = 0;
    local.tm_isdst = -1;
    let candidate = unsafe { libc::mktime(&mut local) };
    if candidate < 0 {
        return None;
    }
    let mut candidate = candidate as u64;
    if candidate.saturating_mul(1000) > now_ms {
        // The upstream HH:mm value has no date, so resolve it to the most recent local
        // occurrence. Move to the previous calendar day to handle daylight-saving changes.
        local.tm_mday -= 1;
        local.tm_isdst = -1;
        let previous = unsafe { libc::mktime(&mut local) };
        if previous < 0 {
            return None;
        }
        candidate = previous as u64;
    }
    Some(candidate.saturating_mul(1000))
}

fn parse_rfc3339(value: &str) -> Option<u64> {
    let (date, time_and_zone) = value.split_once('T').or_else(|| value.split_once(' '))?;
    let mut date = date.split('-');
    let year = date.next()?.parse::<i64>().ok()?;
    let month = date.next()?.parse::<u32>().ok()?;
    let day = date.next()?.parse::<u32>().ok()?;
    let zone_at = time_and_zone
        .char_indices()
        .find_map(|(index, ch)| (ch == 'Z' || ch == '+' || ch == '-').then_some(index))
        .unwrap_or(time_and_zone.len());
    let time = &time_and_zone[..zone_at];
    let mut fields = time.split(':');
    let hour = fields.next()?.parse::<u32>().ok()?;
    let minute = fields.next()?.parse::<u32>().ok()?;
    let seconds = fields.next()?.split('.').next()?.parse::<u32>().ok()?;
    if hour > 23 || minute > 59 || seconds > 59 {
        return None;
    }
    let mut epoch = days_from_civil(year, month, day)?
        .checked_mul(86_400)?
        .checked_add((hour * 3600 + minute * 60 + seconds) as i64)?;
    let zone = &time_and_zone[zone_at..];
    epoch = epoch.checked_sub(parse_timezone_offset(zone)?)?;
    u64::try_from(epoch).ok()
}

fn parse_timezone_offset(zone: &str) -> Option<i64> {
    if zone.is_empty() || zone == "Z" || zone == "z" {
        return Some(0);
    }
    let sign = match zone.as_bytes().first()? {
        b'+' => 1_i64,
        b'-' => -1_i64,
        _ => return None,
    };
    let offset = &zone[1..];
    let (hours, minutes) = if let Some((hours, minutes)) = offset.split_once(':') {
        if hours.len() != 2 || minutes.len() != 2 {
            return None;
        }
        (hours, minutes)
    } else {
        if offset.len() != 4 {
            return None;
        }
        (&offset[..2], &offset[2..])
    };
    let hours = hours.parse::<i64>().ok()?;
    let minutes = minutes.parse::<i64>().ok()?;
    if hours > 23 || minutes > 59 {
        return None;
    }
    sign.checked_mul(
        hours
            .checked_mul(3600)?
            .checked_add(minutes.checked_mul(60)?)?,
    )
}

fn days_from_civil(year: i64, month: u32, day: u32) -> Option<i64> {
    if !(1..=12).contains(&month) {
        return None;
    }
    let leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    let days_in_month = match month {
        2 if leap => 29,
        2 => 28,
        4 | 6 | 9 | 11 => 30,
        _ => 31,
    };
    if !(1..=days_in_month).contains(&day) {
        return None;
    }
    let year = year - i64::from(month <= 2);
    let era = year.div_euclid(400);
    let year_of_era = year - era * 400;
    let month = month as i64;
    let day_of_year = (153 * (month + if month > 2 { -3 } else { 9 }) + 2) / 5 + day as i64 - 1;
    let day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    Some(era * 146_097 + day_of_era - 719_468)
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis()
        .min(u64::MAX as u128) as u64
}

#[cfg(test)]
mod tests {
    use super::{normalize, parse_timezone_offset, read_combined, timestamp_to_ms, MAIN_FILE};
    use serde_json::json;

    #[test]
    fn normalizes_remote_errors_services_and_l4d2_fields() {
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
                "twitch_streams":[{"login":"streamer","name":"Streamer","title":"Live","avatar_url":"https://cdn/avatar.png"}]
            }),
            json!({"failed_services":[{"name":"Watchers","since":1}]}),
            1_798_000_000_000,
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
        assert_eq!(data["dotfiles_status"], "Dirty");
        assert_eq!(data["dotfiles_last_sync"], "2026-12-08T09:00:00Z");
        assert_eq!(data["dotfiles_paused"], true);
        assert!(data.get("timestamp").is_none());
        assert_eq!(data["l4d2_enabled"], true);
        assert_eq!(
            data["l4d2_servers"],
            json!([
                {"name":"Custom Server","map":"uf1_rooftops","players":9,"highlight":true},
                {"name":"Alpha Server","map":"Dead Center (Hotel)","players":17,"highlight":false}
            ])
        );
        assert_eq!(data["failed_services"][0]["name"], "Watchers");
    }

    #[test]
    fn parses_complete_times_and_hhmm_fallback() {
        assert_eq!(
            timestamp_to_ms("2026-12-08T09:30:00Z", 0),
            Some(1_796_722_200_000)
        );
        assert_eq!(timestamp_to_ms("invalid", 0), None);
        assert!(timestamp_to_ms("00:22", 1_798_000_000_000).is_some());
    }

    #[test]
    fn validates_timezone_offsets_without_panicking_on_malformed_values() {
        assert_eq!(parse_timezone_offset("+01:30"), Some(5_400));
        assert_eq!(parse_timezone_offset("-0230"), Some(-9_000));
        assert_eq!(parse_timezone_offset("+1"), None);
        assert_eq!(parse_timezone_offset("+25:00"), None);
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

        let error = read_combined(&directory, 0).unwrap_err();
        assert!(error.contains("could not read"));
        std::fs::remove_dir_all(directory).unwrap();
    }

    #[test]
    fn rejects_structurally_invalid_upstream_status() {
        let error = normalize(
            json!({"timestamp":"2026-12-08T10:00:00Z", "remote_errors":"offline"}),
            json!({"failed_services": []}),
            0,
        )
        .unwrap_err();
        assert!(error.contains("remote_errors"));

        let error = normalize(
            json!({"links": {"target": "a.mkv"}}),
            json!({"failed_services": []}),
            0,
        )
        .unwrap_err();
        assert!(error.contains("links"));

        let error = normalize(
            json!({"twitch_streams": {"login": "streamer"}}),
            json!({"failed_services": []}),
            0,
        )
        .unwrap_err();
        assert!(error.contains("twitch_streams"));

        let error = normalize(
            json!({"dotfiles_status": 3}),
            json!({"failed_services": []}),
            0,
        )
        .unwrap_err();
        assert!(error.contains("dotfiles_status"));
    }
}
