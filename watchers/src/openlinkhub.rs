//! Keep OpenLinkHub on the one good Nightsword profile.
//!
//! OpenLinkHub 0.9.6 has no persisted "selected profile" setting. On startup and on
//! reconnect it loads every <serial>*.json profile and keeps the last one whose
//! 'Active' flag is true while ranging over a Go map. Two active profiles therefore make
//! the selected profile random. Profiles are synchronized between machines, so a
//! "save profile as" on another machine can introduce a second active profile.
//!
//! Instead of changing OpenLinkHub, this watcher keeps the on-disk invariant: only
//! <serial>-defaultnightsoword.json is active. It watches the profile directory with
//! inotify, patches just the 'Active' boolean (preserving the rest of each profile
//! byte-for-byte), and asks a running OpenLinkHub instance to switch when the files
//! changed. The running selection is checked first: forcing a switch rewrites profiles
//! and would otherwise feed the watcher its own events. Between events the thread
//! sleeps in the kernel.

use std::env;
use std::fs::{self, OpenOptions};
use std::io::{self, Read, Write};
use std::net::{Shutdown, SocketAddr, TcpStream};
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Duration;

use inotify::{EventMask, Inotify, WatchMask};
use jsonc_parser::ast::Value;
use jsonc_parser::{parse_to_ast, CollectOptions, ParseOptions};

const SERIAL: &str = "0402F01FAE05DC49670ACCBAF5001BC5";
const PREFERRED_PROFILE: &str = "defaultnightsoword";
const DEFAULT_API: &str = "127.0.0.1:27003";
const EVENT_DEBOUNCE: Duration = Duration::from_millis(250);
const RETRY_DELAY: Duration = Duration::from_secs(5);
const API_TIMEOUT: Duration = Duration::from_secs(2);

static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        None | Some("daemon") => {
            if let Err(code) = crate::sync_guard::require_gate_if_configured("watchers") {
                return code;
            }
            run_daemon()
        }
        Some("once") => {
            if let Err(code) = crate::sync_guard::require_gate_if_configured("watchers") {
                return code;
            }
            match run_once() {
                Ok(()) => 0,
                Err(err) => {
                    eprintln!("watchers openlinkhub: {err}");
                    1
                }
            }
        }
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => {
            eprintln!("watchers openlinkhub: unknown command '{other}'");
            print_usage();
            2
        }
    }
}

fn print_usage() {
    eprintln!(
        "Usage: watchers openlinkhub [command]

Commands:
  daemon (default)  keep only defaultnightsoword active and apply it on changes
  once              normalize the profiles and switch the running device now

The profile directory defaults to the user's Watchers configuration directory. Set
OPENLINKHUB_PROFILE_DIR to override it, or OPENLINKHUB_API to change the API address."
    );
}

pub fn run_daemon() -> ! {
    loop {
        if let Err(err) = watch_loop() {
            eprintln!(
                "watchers openlinkhub: {err}; retrying in {}s",
                RETRY_DELAY.as_secs()
            );
            std::thread::sleep(RETRY_DELAY);
        }
    }
}

fn watch_loop() -> Result<(), String> {
    let dir = profile_dir()?;
    let mut inotify =
        Inotify::init().map_err(|err| format!("could not initialize inotify: {err}"))?;
    inotify
        .watches()
        .add(&dir, watch_mask())
        .map_err(|err| format!("could not watch {}: {err}", dir.display()))?;
    eprintln!("watchers openlinkhub: watching {}", dir.display());

    let mut buffer = [0u8; 4096];
    reconcile(&mut inotify, &mut buffer, &dir, true)?;

    loop {
        let events = inotify
            .read_events_blocking(&mut buffer)
            .map_err(|err| format!("could not read profile events: {err}"))?;
        if events_lost_watch(events) {
            return Err(format!(
                "watch on {} was removed; re-watching",
                dir.display()
            ));
        }

        // A profile save can produce several events. Wait for the writes to settle,
        // then process everything that arrived in the meantime as one change.
        std::thread::sleep(EVENT_DEBOUNCE);
        drain_events(&mut inotify, &mut buffer)?;
        reconcile(&mut inotify, &mut buffer, &dir, false)?;
    }
}

fn watch_mask() -> WatchMask {
    WatchMask::MODIFY
        | WatchMask::CLOSE_WRITE
        | WatchMask::MOVED_TO
        | WatchMask::MOVED_FROM
        | WatchMask::CREATE
        | WatchMask::DELETE
        | WatchMask::DELETE_SELF
        | WatchMask::MOVE_SELF
        | WatchMask::ONLYDIR
}

fn events_lost_watch<'a>(
    events: impl Iterator<Item = inotify::Event<&'a std::ffi::OsStr>>,
) -> bool {
    events.into_iter().any(|event| {
        event
            .mask
            .intersects(EventMask::DELETE_SELF | EventMask::MOVE_SELF | EventMask::IGNORED)
    })
}

fn drain_events(inotify: &mut Inotify, buffer: &mut [u8]) -> Result<bool, String> {
    let mut saw = false;
    loop {
        match inotify.read_events(buffer) {
            Ok(events) => {
                let mut count = 0;
                for event in events {
                    count += 1;
                    if event.mask.intersects(
                        EventMask::DELETE_SELF | EventMask::MOVE_SELF | EventMask::IGNORED,
                    ) {
                        return Err("profile directory watch was removed; re-watching".to_string());
                    }
                }
                if count == 0 {
                    return Ok(saw);
                }
                saw = true;
            }
            Err(err) if err.kind() == io::ErrorKind::WouldBlock => return Ok(saw),
            Err(err) => return Err(format!("could not read profile events: {err}")),
        }
    }
}

fn reconcile(
    inotify: &mut Inotify,
    buffer: &mut [u8],
    dir: &Path,
    force_api: bool,
) -> Result<(), String> {
    reconcile_at(inotify, buffer, dir, api_address()?, force_api)
}

fn reconcile_at(
    inotify: &mut Inotify,
    buffer: &mut [u8],
    dir: &Path,
    addr: SocketAddr,
    force_api: bool,
) -> Result<(), String> {
    let mut force = force_api;
    loop {
        let outcome = normalize_dir(dir, SERIAL, PREFERRED_PROFILE)?;
        log_outcome(&outcome);
        if !outcome.preferred_valid {
            return Ok(());
        }

        if force || !outcome.changed.is_empty() {
            force = false;
            match ensure_profile_at(addr, SERIAL, PREFERRED_PROFILE) {
                Ok(EnsureOutcome::AlreadySelected) => {}
                Ok(EnsureOutcome::Selected) => {
                    eprintln!("watchers openlinkhub: selected {PREFERRED_PROFILE}")
                }
                Ok(EnsureOutcome::DeviceNotConnected) => {}
                Err(err) => {
                    eprintln!("watchers openlinkhub: could not verify the selected profile: {err}")
                }
            }
        }

        // Our own writes, OpenLinkHub's reply to a profile change and a sync push can all
        // produce events while this loop runs. Coalesce them into another pass instead of
        // returning with new work queued.
        if !drain_events(inotify, buffer)? {
            return Ok(());
        }
    }
}

fn log_outcome(outcome: &NormalizeOutcome) {
    for warning in &outcome.warnings {
        eprintln!("watchers openlinkhub: {warning}");
    }
    for path in &outcome.changed {
        eprintln!("watchers openlinkhub: updated Active in {}", path.display());
    }
    if !outcome.preferred_valid && !outcome.preferred_found {
        eprintln!(
            "watchers openlinkhub: {} is missing; leaving profiles unchanged",
            preferred_file_name(SERIAL, PREFERRED_PROFILE)
        );
    } else if !outcome.preferred_valid {
        eprintln!(
            "watchers openlinkhub: {} is not usable; leaving profiles unchanged",
            preferred_file_name(SERIAL, PREFERRED_PROFILE)
        );
    }
}

fn run_once() -> Result<(), String> {
    let dir = profile_dir()?;
    let outcome = normalize_dir(&dir, SERIAL, PREFERRED_PROFILE)?;
    log_outcome(&outcome);
    if !outcome.preferred_valid {
        return Err(format!(
            "{} is missing or invalid in {}",
            preferred_file_name(SERIAL, PREFERRED_PROFILE),
            dir.display()
        ));
    }
    match ensure_profile(SERIAL, PREFERRED_PROFILE)? {
        EnsureOutcome::AlreadySelected | EnsureOutcome::Selected => {
            println!("OpenLinkHub profile {PREFERRED_PROFILE} is active for {SERIAL}")
        }
        EnsureOutcome::DeviceNotConnected => println!(
            "profiles normalized; {SERIAL} is not connected, so {PREFERRED_PROFILE} will be selected on connect"
        ),
    }
    Ok(())
}

fn profile_dir() -> Result<PathBuf, String> {
    if let Some(value) = env::var_os("OPENLINKHUB_PROFILE_DIR") {
        if !value.is_empty() {
            return Ok(PathBuf::from(value));
        }
    }

    if let Some(sync_root) = env::var_os("DOTFILES_SYNC_REPO")
        .filter(|path| !path.is_empty())
        .map(PathBuf::from)
    {
        return Ok(sync_root.join("mouse/openlinkhub/profiles"));
    }
    let config_dir = env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .or_else(|| env::var_os("HOME").map(|home| PathBuf::from(home).join(".config")))
        .ok_or_else(|| "HOME or XDG_CONFIG_HOME is missing".to_string())?;
    Ok(config_dir.join("watchers/openlinkhub/profiles"))
}

fn api_address() -> Result<SocketAddr, String> {
    let value = env::var("OPENLINKHUB_API").unwrap_or_else(|_| DEFAULT_API.to_string());
    value
        .parse()
        .map_err(|err| format!("invalid OPENLINKHUB_API {value:?}: {err}"))
}

fn preferred_file_name(serial: &str, preferred: &str) -> String {
    format!("{serial}-{preferred}.json")
}

#[derive(Debug, Default)]
struct NormalizeOutcome {
    preferred_found: bool,
    preferred_valid: bool,
    changed: Vec<PathBuf>,
    warnings: Vec<String>,
}

fn normalize_dir(dir: &Path, serial: &str, preferred: &str) -> Result<NormalizeOutcome, String> {
    let _lock = crate::sync_guard::lock_sync_repo_for_path(dir)?;
    validate_name("serial", serial)?;
    validate_name("profile name", preferred)?;

    let (files, mut warnings) = profile_files(dir)?;
    let preferred_name = preferred_file_name(serial, preferred);
    let mut outcome = NormalizeOutcome {
        warnings: Vec::new(),
        ..NormalizeOutcome::default()
    };

    if !files.iter().any(|file| file.name == preferred_name) {
        outcome.warnings.append(&mut warnings);
        return Ok(outcome);
    }
    outcome.preferred_found = true;

    // Make sure the preferred profile is active before deactivating anything else. If
    // it is malformed we must leave the directory alone: turning every other profile
    // off would make OpenLinkHub create a fresh default profile on the next start.
    let preferred_path = dir.join(&preferred_name);
    match set_active_in_file(&preferred_path, true) {
        Ok(true) => outcome.changed.push(preferred_path),
        Ok(false) => {}
        Err(err) => {
            outcome
                .warnings
                .push(format!("{}: {err}", preferred_path.display()));
            outcome.warnings.append(&mut warnings);
            return Ok(outcome);
        }
    }
    outcome.preferred_valid = true;

    let prefix = format!("{serial}-");
    for file in files {
        if file.name == preferred_name {
            continue;
        }
        // OpenLinkHub keys profiles by the part before the first dot and requires only
        // the final extension to be .json. Match that view so a synced copy such as
        // <serial>-main.old.json is deactivated too.
        let Some(stem) = profile_stem(&file.name) else {
            continue;
        };
        if stem != serial && !stem.starts_with(&prefix) {
            continue;
        }
        match set_active_in_file(&file.path, false) {
            Ok(true) => outcome.changed.push(file.path),
            Ok(false) => {}
            Err(err) => outcome
                .warnings
                .push(format!("{}: {err}", file.path.display())),
        }
    }

    outcome.warnings.append(&mut warnings);
    Ok(outcome)
}

struct ProfileFile {
    name: String,
    path: PathBuf,
}

fn profile_files(dir: &Path) -> Result<(Vec<ProfileFile>, Vec<String>), String> {
    let entries =
        fs::read_dir(dir).map_err(|err| format!("could not read {}: {err}", dir.display()))?;
    let mut files = Vec::new();
    let mut warnings = Vec::new();

    for entry in entries {
        let entry = match entry {
            Ok(entry) => entry,
            Err(err) => {
                warnings.push(format!(
                    "could not read an entry in {}: {err}",
                    dir.display()
                ));
                continue;
            }
        };
        let file_type = match entry.file_type() {
            Ok(file_type) => file_type,
            Err(err) => {
                warnings.push(format!(
                    "could not inspect {}: {err}",
                    entry.path().display()
                ));
                continue;
            }
        };
        if file_type.is_dir() {
            continue;
        }
        if file_type.is_symlink() {
            warnings.push(format!(
                "{} is a symlink; leaving it unchanged",
                entry.path().display()
            ));
            continue;
        }

        let name = entry.file_name().to_string_lossy().to_string();
        if profile_stem(&name).is_none() {
            continue;
        }
        files.push(ProfileFile {
            name,
            path: entry.path(),
        });
    }

    files.sort_by(|left, right| left.name.cmp(&right.name));
    Ok((files, warnings))
}

/// Profile name as OpenLinkHub reads it: the file name before the first dot.
fn profile_stem(name: &str) -> Option<&str> {
    if !name.ends_with(".json") {
        return None;
    }
    let stem = name.split('.').next()?;
    if stem.is_empty()
        || !stem
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || byte == b'-')
    {
        return None;
    }
    Some(stem)
}

fn validate_name(label: &str, value: &str) -> Result<(), String> {
    if value.is_empty()
        || !value
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || byte == b'-')
    {
        return Err(format!("invalid {label} {value:?}"));
    }
    Ok(())
}

fn set_active_in_file(path: &Path, active: bool) -> Result<bool, String> {
    let text = fs::read_to_string(path).map_err(|err| format!("could not read profile: {err}"))?;
    let Some(updated) = set_active(&text, active)? else {
        return Ok(false);
    };
    write_atomically(path, &updated)?;
    Ok(true)
}

fn set_active(text: &str, active: bool) -> Result<Option<String>, String> {
    let parsed = parse_to_ast(text, &CollectOptions::default(), &strict_json())
        .map_err(|err| format!("invalid profile JSON: {err}"))?;
    let Some(Value::Object(object)) = parsed.value else {
        return Err("profile is not a JSON object".to_string());
    };
    // Go's decoder keeps the last duplicate key, so mirror that behaviour here.
    let Some(property) = object
        .properties
        .iter()
        .rev()
        .find(|property| property.name.as_str() == "Active")
    else {
        return Err("profile has no Active field".to_string());
    };
    let Value::BooleanLit(current) = &property.value else {
        return Err("Active is not a boolean".to_string());
    };
    if current.value == active {
        return Ok(None);
    }

    let range = current.range;
    let mut updated = String::with_capacity(text.len() + 1);
    updated.push_str(&text[..range.start]);
    updated.push_str(if active { "true" } else { "false" });
    updated.push_str(&text[range.end..]);
    Ok(Some(updated))
}

fn strict_json() -> ParseOptions {
    ParseOptions {
        allow_comments: false,
        allow_loose_object_property_names: false,
        allow_trailing_commas: false,
        allow_missing_commas: false,
        allow_single_quoted_strings: false,
        allow_hexadecimal_numbers: false,
        allow_unary_plus_numbers: false,
        allow_bare_decimal_point_numbers: false,
        allow_non_finite_numbers: false,
        allow_extended_string_escapes: false,
    }
}

fn write_atomically(path: &Path, contents: &str) -> Result<(), String> {
    let metadata = fs::metadata(path).map_err(|err| format!("could not stat profile: {err}"))?;
    let parent = path
        .parent()
        .ok_or_else(|| format!("{} has no parent directory", path.display()))?;

    let mut temporary = None;
    for _ in 0..10 {
        let counter = TEMP_COUNTER.fetch_add(1, Ordering::Relaxed);
        let candidate = parent.join(format!(
            ".watchers-openlinkhub-{}-{counter}.tmp",
            std::process::id()
        ));
        match OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(metadata.permissions().mode())
            .open(&candidate)
        {
            Ok(file) => {
                temporary = Some((candidate, file));
                break;
            }
            Err(err) if err.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(err) => {
                return Err(format!(
                    "could not create a temporary profile in {}: {err}",
                    parent.display()
                ))
            }
        }
    }

    let (temporary_path, mut file) = temporary.ok_or_else(|| {
        format!(
            "could not create a unique temporary profile in {}",
            parent.display()
        )
    })?;

    if let Err(err) = file
        .write_all(contents.as_bytes())
        .and_then(|_| file.sync_all())
    {
        drop(file);
        let _ = fs::remove_file(&temporary_path);
        return Err(format!("could not write temporary profile: {err}"));
    }
    drop(file);

    if let Err(err) = fs::set_permissions(&temporary_path, metadata.permissions()) {
        let _ = fs::remove_file(&temporary_path);
        return Err(format!("could not preserve profile permissions: {err}"));
    }
    if let Err(err) = fs::rename(&temporary_path, path) {
        let _ = fs::remove_file(&temporary_path);
        return Err(format!("could not replace profile: {err}"));
    }
    Ok(())
}

#[derive(Debug, PartialEq, Eq)]
enum EnsureOutcome {
    AlreadySelected,
    Selected,
    DeviceNotConnected,
}

fn ensure_profile(serial: &str, profile: &str) -> Result<EnsureOutcome, String> {
    ensure_profile_at(api_address()?, serial, profile)
}

fn ensure_profile_at(
    addr: SocketAddr,
    serial: &str,
    profile: &str,
) -> Result<EnsureOutcome, String> {
    match selection_at(addr, serial, profile)? {
        Selection::Preferred => Ok(EnsureOutcome::AlreadySelected),
        Selection::DeviceNotConnected => Ok(EnsureOutcome::DeviceNotConnected),
        Selection::NoActiveProfile | Selection::OtherProfile => {
            change_profile_at(addr, serial, profile)?;
            Ok(EnsureOutcome::Selected)
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
enum Selection {
    Preferred,
    OtherProfile,
    NoActiveProfile,
    DeviceNotConnected,
}

fn selection_at(addr: SocketAddr, serial: &str, preferred: &str) -> Result<Selection, String> {
    let response = http_get(addr, &format!("/api/devices/{serial}"))?;
    let payload: serde_json::Value = serde_json::from_str(&response)
        .map_err(|err| format!("could not decode OpenLinkHub device response: {err}"))?;
    if payload.get("code").and_then(serde_json::Value::as_i64) != Some(200) {
        return Err("OpenLinkHub did not return a device response".to_string());
    }
    selection_from_payload(&payload, preferred)
}

fn selection_from_payload(
    payload: &serde_json::Value,
    preferred: &str,
) -> Result<Selection, String> {
    let device = payload
        .get("device")
        .ok_or_else(|| "OpenLinkHub device response has no device field".to_string())?;
    if device.is_null() {
        return Ok(Selection::DeviceNotConnected);
    }

    let profiles = match device.get("userProfiles") {
        None => return Ok(Selection::NoActiveProfile),
        Some(profiles) if profiles.is_null() => return Ok(Selection::NoActiveProfile),
        Some(profiles) => profiles
            .as_object()
            .ok_or_else(|| "OpenLinkHub userProfiles is not an object".to_string())?,
    };
    let mut active = profiles
        .iter()
        .filter(|(_, profile)| {
            profile
                .get("Active")
                .and_then(serde_json::Value::as_bool)
                .unwrap_or(false)
        })
        .map(|(name, _)| name);
    let Some(name) = active.next() else {
        return Ok(Selection::NoActiveProfile);
    };
    if name == preferred && active.next().is_none() {
        return Ok(Selection::Preferred);
    }
    Ok(Selection::OtherProfile)
}

fn change_profile_at(addr: SocketAddr, serial: &str, profile: &str) -> Result<(), String> {
    let body = serde_json::json!({
        "deviceId": serial,
        "userProfileName": profile,
    })
    .to_string();
    let response = http_post_json(addr, "/api/userProfile/change", &body)?;
    let payload: serde_json::Value = serde_json::from_str(&response)
        .map_err(|err| format!("could not decode OpenLinkHub response: {err}"))?;
    if payload.get("status").and_then(serde_json::Value::as_i64) != Some(1) {
        let message = payload
            .get("message")
            .and_then(serde_json::Value::as_str)
            .unwrap_or("unknown error");
        return Err(format!("OpenLinkHub did not change the profile: {message}"));
    }
    Ok(())
}

fn http_get(addr: SocketAddr, path: &str) -> Result<String, String> {
    http_request(addr, "GET", path, None)
}

fn http_post_json(addr: SocketAddr, path: &str, body: &str) -> Result<String, String> {
    http_request(addr, "POST", path, Some(body))
}

fn http_request(
    addr: SocketAddr,
    method: &str,
    path: &str,
    body: Option<&str>,
) -> Result<String, String> {
    let mut stream = TcpStream::connect_timeout(&addr, API_TIMEOUT)
        .map_err(|err| format!("could not connect to OpenLinkHub at {addr}: {err}"))?;
    stream
        .set_write_timeout(Some(API_TIMEOUT))
        .map_err(|err| format!("could not configure the OpenLinkHub connection: {err}"))?;
    stream
        .set_read_timeout(Some(API_TIMEOUT))
        .map_err(|err| format!("could not configure the OpenLinkHub connection: {err}"))?;

    let mut request = format!("{method} {path} HTTP/1.1\r\nHost: {addr}\r\n");
    if body.is_some() {
        request.push_str("Content-Type: application/json\r\n");
    }
    if let Some(body) = body {
        request.push_str(&format!("Content-Length: {}\r\n", body.len()));
    }
    request.push_str("Connection: close\r\n\r\n");
    stream
        .write_all(request.as_bytes())
        .map_err(|err| format!("could not send the OpenLinkHub request: {err}"))?;
    if let Some(body) = body {
        stream
            .write_all(body.as_bytes())
            .map_err(|err| format!("could not send the OpenLinkHub request: {err}"))?;
    }
    stream
        .shutdown(Shutdown::Write)
        .map_err(|err| format!("could not finish the OpenLinkHub request: {err}"))?;

    let mut response = Vec::new();
    stream
        .read_to_end(&mut response)
        .map_err(|err| format!("could not read the OpenLinkHub response: {err}"))?;
    let response = String::from_utf8(response)
        .map_err(|_| "OpenLinkHub response was not valid UTF-8".to_string())?;
    decode_http_response(&response)
}

fn decode_http_response(raw: &str) -> Result<String, String> {
    let (head, body) = raw
        .split_once("\r\n\r\n")
        .ok_or_else(|| "malformed HTTP response from OpenLinkHub".to_string())?;
    let status = head
        .lines()
        .next()
        .ok_or_else(|| "missing HTTP status from OpenLinkHub".to_string())?;
    if !status.contains(" 200 ") {
        return Err(format!("OpenLinkHub returned {status}"));
    }

    let chunked = head.lines().skip(1).any(|line| {
        let Some((name, value)) = line.split_once(':') else {
            return false;
        };
        name.eq_ignore_ascii_case("transfer-encoding")
            && value
                .split(',')
                .any(|encoding| encoding.trim().eq_ignore_ascii_case("chunked"))
    });

    if chunked {
        decode_chunked(body.as_bytes())
    } else {
        Ok(body.to_string())
    }
}

fn decode_chunked(raw: &[u8]) -> Result<String, String> {
    let mut position = 0;
    let mut decoded = Vec::new();

    loop {
        let line_end = find_subslice(&raw[position..], b"\r\n")
            .ok_or_else(|| "malformed chunked response from OpenLinkHub".to_string())?;
        let line = &raw[position..position + line_end];
        let size = line
            .split(|byte| *byte == b';')
            .next()
            .and_then(|part| std::str::from_utf8(part).ok())
            .ok_or_else(|| "invalid chunk size from OpenLinkHub".to_string())?;
        let size = usize::from_str_radix(size.trim(), 16)
            .map_err(|err| format!("invalid chunk size from OpenLinkHub: {err}"))?;
        position += line_end + 2;

        if size == 0 {
            break;
        }
        if position + size + 2 > raw.len() {
            return Err("truncated chunked response from OpenLinkHub".to_string());
        }
        decoded.extend_from_slice(&raw[position..position + size]);
        position += size;
        if &raw[position..position + 2] != b"\r\n" {
            return Err("invalid chunk terminator from OpenLinkHub".to_string());
        }
        position += 2;
    }

    String::from_utf8(decoded).map_err(|_| "OpenLinkHub response was not valid UTF-8".to_string())
}

fn find_subslice(haystack: &[u8], needle: &[u8]) -> Option<usize> {
    haystack
        .windows(needle.len())
        .position(|window| window == needle)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::io::{Read, Write};
    use std::net::TcpListener;
    use std::os::unix::fs::{symlink, PermissionsExt};
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::thread;

    static NEXT_ID: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);

    impl TempDir {
        fn new(name: &str) -> Self {
            let path = env::temp_dir().join(format!(
                "watchers-openlinkhub-{name}-{}-{}",
                std::process::id(),
                NEXT_ID.fetch_add(1, Ordering::Relaxed)
            ));
            let _ = fs::remove_dir_all(&path);
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }

        fn write(&self, name: &str, text: &str) -> PathBuf {
            let path = self.0.join(name);
            fs::write(&path, text).unwrap();
            path
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    const TEST_SERIAL: &str = "TESTSERIAL";
    const TEST_PREFERRED: &str = "defaultnightsoword";

    fn profile(active: bool, serial: &str) -> String {
        format!(
            r#"{{
    "Active": {active},
    "Path": "/var/lib/openlinkhub/database/profiles/{serial}-profile.json",
    "Product": "NIGHTSWORD RGB",
    "Serial": "{serial}",
    "BrightnessSlider": 100,
    "KeyAssignmentHash": "hash"
}}
"#
        )
    }

    fn read_active(path: &Path) -> bool {
        let text = fs::read_to_string(path).unwrap();
        let value: serde_json::Value = serde_json::from_str(&text).unwrap();
        value["Active"].as_bool().unwrap()
    }

    fn normalize(dir: &Path) -> NormalizeOutcome {
        normalize_dir(dir, TEST_SERIAL, TEST_PREFERRED).unwrap()
    }

    #[test]
    fn changes_only_the_active_boolean_and_leaves_other_text_alone() {
        let before = r#"{
    "Active": true,
    "Serial": "TESTSERIAL",
    "Nested": {"Active": false}
}
"#;
        let after = set_active(before, false).unwrap().unwrap();
        assert_eq!(
            after,
            before.replace("\"Active\": true", "\"Active\": false")
        );
        assert!(set_active(&after, false).unwrap().is_none());
        assert_eq!(
            set_active(r#"{"Active": true, "Active": false}"#, true)
                .unwrap()
                .unwrap(),
            r#"{"Active": true, "Active": true}"#
        );
        assert!(set_active(r#"{"Serial": "TESTSERIAL"}"#, true).is_err());
        assert!(set_active(r#"{"Active": 1}"#, true).is_err());
    }

    #[test]
    fn normalizes_only_the_matching_serial() {
        let dir = TempDir::new("normalize");
        let preferred = dir.write(
            &preferred_file_name(TEST_SERIAL, TEST_PREFERRED),
            &profile(false, TEST_SERIAL),
        );
        let base = dir.write(&format!("{TEST_SERIAL}.json"), &profile(true, TEST_SERIAL));
        let main = dir.write(
            &format!("{TEST_SERIAL}-main.json"),
            &profile(true, TEST_SERIAL),
        );
        let other_serial = dir.write("OTHERSERIAL-main.json", &profile(true, "OTHERSERIAL"));
        let other_preferred = dir.write(
            &preferred_file_name("OTHERSERIAL", TEST_PREFERRED),
            &profile(false, "OTHERSERIAL"),
        );
        let note = dir.write("notes.json", r#"{"Active": true}"#);

        let outcome = normalize(&dir.0);
        assert!(outcome.preferred_valid);
        assert!(outcome.preferred_found);
        assert_eq!(outcome.changed.len(), 3);
        assert!(outcome.warnings.is_empty(), "{:?}", outcome.warnings);
        assert!(read_active(&preferred));
        assert!(!read_active(&base));
        assert!(!read_active(&main));
        assert!(read_active(&other_serial));
        assert!(!read_active(&other_preferred));
        assert_eq!(fs::read_to_string(&note).unwrap(), r#"{"Active": true}"#);

        let rerun = normalize(&dir.0);
        assert!(rerun.preferred_valid);
        assert!(rerun.changed.is_empty());
    }

    #[test]
    fn deactivates_active_profiles_that_only_differ_after_the_first_dot() {
        let dir = TempDir::new("dotted");
        let preferred = dir.write(
            &preferred_file_name(TEST_SERIAL, TEST_PREFERRED),
            &profile(true, TEST_SERIAL),
        );
        let disguised = dir.write(
            &format!("{TEST_SERIAL}-main.old.json"),
            &profile(true, TEST_SERIAL),
        );
        let duplicate_default = dir.write(
            &format!("{TEST_SERIAL}.json.backup.json"),
            &profile(true, TEST_SERIAL),
        );
        let preferred_copy = dir.write(
            &format!("{TEST_SERIAL}-{TEST_PREFERRED}.old.json"),
            &profile(true, TEST_SERIAL),
        );
        let not_a_profile = dir.write(
            &format!("{TEST_SERIAL}-main.backup"),
            &profile(true, TEST_SERIAL),
        );
        let other_serial = dir.write("OTHER-main.old.json", &profile(true, "OTHER"));

        let outcome = normalize(&dir.0);
        assert_eq!(outcome.changed.len(), 3);
        assert!(read_active(&preferred));
        assert!(!read_active(&disguised));
        assert!(!read_active(&duplicate_default));
        assert!(!read_active(&preferred_copy));
        assert!(read_active(&not_a_profile));
        assert!(read_active(&other_serial));
    }

    #[test]
    fn missing_preferred_profile_changes_nothing() {
        let dir = TempDir::new("missing");
        let base = dir.write(&format!("{TEST_SERIAL}.json"), &profile(true, TEST_SERIAL));
        let main = dir.write(
            &format!("{TEST_SERIAL}-main.json"),
            &profile(true, TEST_SERIAL),
        );

        let outcome = normalize(&dir.0);
        assert!(!outcome.preferred_found);
        assert!(!outcome.preferred_valid);
        assert!(outcome.changed.is_empty());
        assert!(read_active(&base));
        assert!(read_active(&main));
    }

    #[test]
    fn invalid_preferred_profile_does_not_deactivate_the_others() {
        let dir = TempDir::new("invalid-preferred");
        dir.write(
            &preferred_file_name(TEST_SERIAL, TEST_PREFERRED),
            "not json",
        );
        let base = dir.write(&format!("{TEST_SERIAL}.json"), &profile(true, TEST_SERIAL));
        let main = dir.write(
            &format!("{TEST_SERIAL}-main.json"),
            &profile(true, TEST_SERIAL),
        );

        let outcome = normalize(&dir.0);
        assert!(outcome.preferred_found);
        assert!(!outcome.preferred_valid);
        assert!(outcome.changed.is_empty());
        assert!(!outcome.warnings.is_empty());
        assert!(read_active(&base));
        assert!(read_active(&main));
    }

    #[test]
    fn a_sync_reintroducing_an_active_profile_is_fixed_again() {
        let dir = TempDir::new("sync");
        let preferred = dir.write(
            &preferred_file_name(TEST_SERIAL, TEST_PREFERRED),
            &profile(true, TEST_SERIAL),
        );
        let main = dir.write(
            &format!("{TEST_SERIAL}-main.json"),
            &profile(false, TEST_SERIAL),
        );

        assert!(normalize(&dir.0).changed.is_empty());

        // This is what a "save profile as" on another machine pushes through sync.
        fs::write(&main, profile(true, TEST_SERIAL)).unwrap();
        let outcome = normalize(&dir.0);
        assert_eq!(outcome.changed, vec![main.clone()]);
        assert!(read_active(&preferred));
        assert!(!read_active(&main));
        assert!(normalize(&dir.0).changed.is_empty());
    }

    #[test]
    fn preserves_mode_and_leaves_no_temporary_files() {
        let dir = TempDir::new("mode");
        let preferred = dir.write(
            &preferred_file_name(TEST_SERIAL, TEST_PREFERRED),
            &profile(false, TEST_SERIAL),
        );
        fs::set_permissions(&preferred, fs::Permissions::from_mode(0o640)).unwrap();

        normalize(&dir.0);

        assert_eq!(
            fs::metadata(&preferred).unwrap().permissions().mode() & 0o777,
            0o640
        );
        let leftovers: Vec<_> = fs::read_dir(&dir.0)
            .unwrap()
            .map(|entry| entry.unwrap().file_name().to_string_lossy().to_string())
            .filter(|name| name.starts_with(".watchers-openlinkhub-"))
            .collect();
        assert!(leftovers.is_empty(), "{leftovers:?}");
    }

    #[test]
    fn skips_symlinked_profiles_instead_of_replacing_them() {
        let dir = TempDir::new("symlink");
        let preferred = dir.write(
            &preferred_file_name(TEST_SERIAL, TEST_PREFERRED),
            &profile(false, TEST_SERIAL),
        );
        let target = dir.write("target.json", &profile(true, TEST_SERIAL));
        symlink(&target, dir.0.join(format!("{TEST_SERIAL}-main.json"))).unwrap();

        let outcome = normalize(&dir.0);
        assert!(outcome.preferred_valid);
        assert!(read_active(&preferred));
        assert!(read_active(&target));
        assert!(
            outcome
                .warnings
                .iter()
                .any(|warning| warning.contains("symlink")),
            "{:?}",
            outcome.warnings
        );
    }

    fn device_response(active: &[&str]) -> String {
        let profiles = ["default", "defaultnightsoword", "main"]
            .into_iter()
            .map(|name| {
                (
                    name.to_string(),
                    serde_json::json!({"Active": active.contains(&name)}),
                )
            })
            .collect::<serde_json::Map<_, _>>();
        serde_json::json!({
            "code": 200,
            "status": 0,
            "device": {"userProfiles": profiles},
        })
        .to_string()
    }

    fn read_request(stream: &mut TcpStream) -> String {
        let mut request = String::new();
        stream.read_to_string(&mut request).unwrap();
        request
    }

    fn respond_chunked(stream: &mut TcpStream, body: &str) {
        write!(
            stream,
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n\
             {:x}\r\n{body}\r\n0\r\n\r\n",
            body.len()
        )
        .unwrap();
    }

    #[test]
    fn selection_matches_the_active_profile() {
        let preferred = serde_json::from_str(&device_response(&[TEST_PREFERRED])).unwrap();
        assert_eq!(
            selection_from_payload(&preferred, TEST_PREFERRED).unwrap(),
            Selection::Preferred
        );

        let other = serde_json::from_str(&device_response(&["main"])).unwrap();
        assert_eq!(
            selection_from_payload(&other, TEST_PREFERRED).unwrap(),
            Selection::OtherProfile
        );

        let ambiguous = serde_json::from_str(&device_response(&[TEST_PREFERRED, "main"])).unwrap();
        assert_eq!(
            selection_from_payload(&ambiguous, TEST_PREFERRED).unwrap(),
            Selection::OtherProfile
        );

        let none = serde_json::from_str(&device_response(&[])).unwrap();
        assert_eq!(
            selection_from_payload(&none, TEST_PREFERRED).unwrap(),
            Selection::NoActiveProfile
        );

        let disconnected = serde_json::json!({"code": 200, "status": 0, "device": null});
        assert_eq!(
            selection_from_payload(&disconnected, TEST_PREFERRED).unwrap(),
            Selection::DeviceNotConnected
        );
    }

    #[test]
    fn device_lookup_decodes_a_chunked_response() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        let server = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let request = read_request(&mut stream);
            assert!(request.starts_with(&format!("GET /api/devices/{TEST_SERIAL} HTTP/1.1\r\n")));
            assert!(!request.contains("Content-Length"));

            respond_chunked(&mut stream, &device_response(&[TEST_PREFERRED]));
        });

        assert_eq!(
            selection_at(addr, TEST_SERIAL, TEST_PREFERRED).unwrap(),
            Selection::Preferred
        );
        server.join().unwrap();
    }

    #[test]
    fn does_not_rewrite_profiles_when_the_preferred_profile_is_selected() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        let server = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let request = read_request(&mut stream);
            assert!(request.starts_with("GET "));

            // A POST after this point would have to reconnect, and the listener is gone.
            drop(listener);
            respond_chunked(&mut stream, &device_response(&[TEST_PREFERRED]));
        });

        assert_eq!(
            ensure_profile_at(addr, TEST_SERIAL, TEST_PREFERRED).unwrap(),
            EnsureOutcome::AlreadySelected
        );
        server.join().unwrap();
    }

    #[test]
    fn switches_the_device_when_another_profile_is_active() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        let server = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let request = read_request(&mut stream);
            assert!(request.starts_with("GET "));
            respond_chunked(&mut stream, &device_response(&["main"]));
            drop(stream);

            let (mut stream, _) = listener.accept().unwrap();
            let request = read_request(&mut stream);
            assert!(request.starts_with("POST /api/userProfile/change HTTP/1.1\r\n"));
            assert!(request.contains(&format!("\"deviceId\":\"{TEST_SERIAL}\"")));
            assert!(request.contains("\"userProfileName\":\"defaultnightsoword\""));
            respond_chunked(&mut stream, r#"{"code":200,"status":1,"message":"ok"}"#);
        });

        assert_eq!(
            ensure_profile_at(addr, TEST_SERIAL, TEST_PREFERRED).unwrap(),
            EnsureOutcome::Selected
        );
        server.join().unwrap();
    }

    #[test]
    fn does_not_touch_a_disconnected_device() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        let server = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let request = read_request(&mut stream);
            assert!(request.starts_with("GET "));

            drop(listener);
            respond_chunked(&mut stream, r#"{"code":200,"status":0,"device":null}"#);
        });

        assert_eq!(
            ensure_profile_at(addr, TEST_SERIAL, TEST_PREFERRED).unwrap(),
            EnsureOutcome::DeviceNotConnected
        );
        server.join().unwrap();
    }

    #[test]
    fn startup_reconciliation_normalizes_and_corrects_the_running_selection() {
        let dir = TempDir::new("reconcile");
        let preferred = dir.write(
            &preferred_file_name(SERIAL, PREFERRED_PROFILE),
            &profile(false, SERIAL),
        );
        let main = dir.write(&format!("{SERIAL}-main.json"), &profile(true, SERIAL));

        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        let server = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let request = read_request(&mut stream);
            assert!(request.starts_with("GET "));
            respond_chunked(&mut stream, &device_response(&["main"]));
            drop(stream);

            let (mut stream, _) = listener.accept().unwrap();
            let request = read_request(&mut stream);
            assert!(request.starts_with("POST /api/userProfile/change HTTP/1.1\r\n"));
            assert!(request.contains(&format!("\"deviceId\":\"{SERIAL}\"")));
            assert!(request.contains(&format!("\"userProfileName\":\"{PREFERRED_PROFILE}\"")));
            respond_chunked(&mut stream, r#"{"code":200,"status":1,"message":"ok"}"#);
        });

        let mut inotify = Inotify::init().unwrap();
        inotify.watches().add(&dir.0, watch_mask()).unwrap();
        let mut buffer = [0u8; 4096];
        reconcile_at(&mut inotify, &mut buffer, &dir.0, addr, true).unwrap();

        assert!(read_active(&preferred));
        assert!(!read_active(&main));
        server.join().unwrap();
    }

    #[test]
    fn chunked_http_success_is_decoded_and_the_payload_is_sent() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        let server = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let mut request = String::new();
            stream.read_to_string(&mut request).unwrap();
            assert!(request.starts_with("POST /api/userProfile/change HTTP/1.1\r\n"));
            assert!(request.contains(&format!("\"deviceId\":\"{TEST_SERIAL}\"")));
            assert!(request.contains("\"userProfileName\":\"defaultnightsoword\""));

            let body = r#"{"code":200,"status":1,"message":"ok"}"#;
            let first = &body[..10];
            let rest = &body[10..];
            write!(
                stream,
                "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n\
                 {:x}\r\n{first}\r\n{:x}\r\n{rest}\r\n0\r\n\r\n",
                first.len(),
                rest.len()
            )
            .unwrap();
        });

        change_profile_at(addr, TEST_SERIAL, TEST_PREFERRED).unwrap();
        server.join().unwrap();
    }

    #[test]
    fn http_error_payload_is_reported() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        let server = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let request = read_request(&mut stream);
            assert!(request.starts_with("POST /api/userProfile/change HTTP/1.1\r\n"));
            let body = r#"{"code":200,"status":0,"message":"device is not connected"}"#;
            write!(
                stream,
                "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n\
                 {:x}\r\n{body}\r\n0\r\n\r\n",
                body.len()
            )
            .unwrap();
        });

        let err = change_profile_at(addr, TEST_SERIAL, TEST_PREFERRED).unwrap_err();
        assert!(err.contains("device is not connected"), "{err}");
        server.join().unwrap();
    }
}
