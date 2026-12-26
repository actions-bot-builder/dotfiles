use commonui_installer::github::GitHubClient;
use commonui_installer::self_update::{
    DEFAULT_ASSET_NAME, UpdateOutcome, check_for_self_update_with_api_root,
    decode_latest_installer_release, decode_revision_response, is_cargo_target_binary,
    package_failure_hint, perform_self_update_with_api_root, process_start_time,
    sdk_health_issue_is_repairable, verify_candidate_binary,
};
use commonui_installer::{FileLock, sha256_hex};
use serde_json::json;
use std::fs;
use std::io::{Read, Write};
use std::net::TcpListener;
use std::os::unix::fs::PermissionsExt;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};
use std::thread;
use std::time::Duration;

static SEQ: AtomicU64 = AtomicU64::new(0);
struct TempDir(PathBuf);
impl TempDir {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!("commonui-upd-test-{name}-{}-{}", std::process::id(), SEQ.fetch_add(1, Ordering::Relaxed)));
        let _ = fs::remove_dir_all(&path);
        fs::create_dir_all(&path).unwrap();
        Self(path)
    }
}
impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn spawn_mock_server<F>(max_requests: usize, handler: F) -> String
where
    F: Fn(&str) -> (u16, Vec<(String, String)>, Vec<u8>) + Send + 'static,
{
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    thread::spawn(move || {
        for _ in 0..max_requests {
            let Ok((mut stream, _)) = listener.accept() else { break };
            let mut buf = [0u8; 4096];
            let n = stream.read(&mut buf).unwrap_or(0);
            let req = String::from_utf8_lossy(&buf[..n]);
            let path = req.lines().next().and_then(|l| l.split_whitespace().nth(1)).unwrap_or("/");
            let (status, headers, body) = handler(path);
            let mut head = format!("HTTP/1.1 {status} OK\r\nContent-Length: {}\r\nConnection: close\r\n", body.len());
            for (k, v) in headers {
                head.push_str(&format!("{k}: {v}\r\n"));
            }
            head.push_str("\r\n");
            let _ = stream.write_all(head.as_bytes());
            let _ = stream.write_all(&body);
            let _ = stream.flush();
        }
    });
    format!("http://{addr}")
}

#[test]
fn revision_and_release_decoding_and_hints() {
    let rev = "a".repeat(40);
    assert_eq!(decode_revision_response(format!(r#"{{"sha":"{rev}"}}"#).as_bytes()).unwrap(), rev);
    assert!(decode_revision_response(br#"{"sha":"abc"}"#).is_err());

    let digest = format!("sha256:{}", "b".repeat(64));
    let payload = serde_json::to_vec(&json!([
        {"tag_name": "commonui-installer-v0.1.2", "draft": false, "body": format!("Built from {rev}."),
         "assets": [{"name": DEFAULT_ASSET_NAME, "id": 10, "digest": digest}]},
        {"tag_name": "commonui-installer-v0.2.0", "draft": true,
         "assets": [{"name": DEFAULT_ASSET_NAME, "id": 11, "digest": digest}]},
        {"tag_name": "commonui-installer-v0.3.0", "draft": false, "prerelease": true,
         "assets": [{"name": DEFAULT_ASSET_NAME, "id": 12, "digest": digest}]},
        {"tag_name": "commonui-installer-v0.1.1", "draft": false,
         "assets": [{"name": DEFAULT_ASSET_NAME, "id": 9, "digest": digest}]},
        {"tag_name": "commonui-installer-v0.4.0", "draft": false,
         "assets": [{"name": DEFAULT_ASSET_NAME, "id": 13, "digest": "sha256:bad"}]},
        {"tag_name": "commonui-installer-v0.5.0", "draft": false,
         "assets": [{"name": DEFAULT_ASSET_NAME, "id": 14, "digest": digest, "browser_download_url": "http://github.com/insecure"}]},
        {"tag_name": "commonui-installer-v0.6.0", "draft": false,
         "assets": [{"name": DEFAULT_ASSET_NAME, "id": 15, "digest": digest, "browser_download_url": "https://user@github.com/owner/apps/releases/download/x"}]},
        {"tag_name": "commonui-installer-v0.7.0", "draft": false,
         "assets": [{"name": DEFAULT_ASSET_NAME, "id": 16, "digest": digest, "browser_download_url": "https://github.com:444/owner/apps/releases/download/x"}]}
    ])).unwrap();
    let rel = decode_latest_installer_release(&payload, "owner/apps", DEFAULT_ASSET_NAME).unwrap().unwrap();
    assert_eq!(rel.version, (0, 1, 2));
    assert_eq!(rel.commit_sha.as_deref(), Some(rev.as_str()));
    assert!(decode_latest_installer_release(&payload, "../bad", DEFAULT_ASSET_NAME).is_err());

    let tmp = TempDir::new("cargo-bin");
    fs::write(tmp.0.join("Cargo.toml"), "[package]\nname = \"x\"\n").unwrap();
    let dev_bin = tmp.0.join("target/release/commonui-installer");
    let target_bin = tmp.0.join("target/x86_64-unknown-linux-gnu/release/commonui-installer");
    let installed_bin = tmp.0.join(".local/bin/commonui-installer");
    assert!(is_cargo_target_binary(&dev_bin));
    assert!(is_cargo_target_binary(&target_bin));
    assert!(!is_cargo_target_binary(&installed_bin));

    assert_eq!(package_failure_hint("unable to lock database"), "pacman database is locked by another process");
    assert_eq!(package_failure_hint("failed retrieving file from mirror"), "package mirror or network error");
    assert!(!sdk_health_issue_is_repairable("earlier QML import paths shadow the installed SDK"));
    assert!(sdk_health_issue_is_repairable("CommonUI SDK QML runtime files are missing"));
    assert!(process_start_time(std::process::id()).is_some());
    assert!(process_start_time(999_999_999).is_none());
}

#[test]
fn perform_self_update_end_to_end_verifies_sha256_version_and_atomicity() {
    let tmp = TempDir::new("e2e");
    let data = tmp.0.join("data");
    let target = tmp.0.join("commonui-installer");
    let old_bin = b"#!/bin/sh\necho 'commonui-installer 0.1.0 (old)'\n".to_vec();
    fs::write(&target, &old_bin).unwrap();
    fs::set_permissions(&target, fs::Permissions::from_mode(0o755)).unwrap();

    let good_bin = b"#!/bin/sh\necho 'commonui-installer 0.1.4 (bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb)'\n".to_vec();
    let good_digest = sha256_hex(&good_bin);
    let wrong_ver_bin = b"#!/bin/sh\necho 'commonui-installer 0.1.40 (wrong)'\n".to_vec();
    let wrong_ver_digest = sha256_hex(&wrong_ver_bin);

    let bin_for_srv = good_bin.clone();
    let good_d_for_srv = good_digest.clone();
    let wrong_for_srv = wrong_ver_bin.clone();
    let wrong_d_for_srv = wrong_ver_digest.clone();
    let base = spawn_mock_server(8, move |path| {
        if path.starts_with("/repos/owner/apps/releases?") {
            let body = serde_json::to_vec(&json!([
                {"tag_name": "commonui-installer-v0.1.4", "draft": false,
                 "assets": [{"name": DEFAULT_ASSET_NAME, "id": 100, "digest": format!("sha256:{good_d_for_srv}")}]}
            ])).unwrap();
            (200, vec![], body)
        } else if path == "/repos/owner/apps/releases/assets/100" {
            (200, vec![], bin_for_srv.clone())
        } else if path.starts_with("/repos/tamper/apps/releases?") {
            let body = serde_json::to_vec(&json!([
                {"tag_name": "commonui-installer-v0.1.4", "draft": false,
                 "assets": [{"name": DEFAULT_ASSET_NAME, "id": 101, "digest": format!("sha256:{good_d_for_srv}")}]}
            ])).unwrap();
            (200, vec![], body)
        } else if path == "/repos/tamper/apps/releases/assets/101" {
            (200, vec![], b"corrupted".to_vec())
        } else if path.starts_with("/repos/badver/apps/releases?") {
            let body = serde_json::to_vec(&json!([
                {"tag_name": "commonui-installer-v0.1.4", "draft": false,
                 "assets": [{"name": DEFAULT_ASSET_NAME, "id": 102, "digest": format!("sha256:{wrong_d_for_srv}")}]}
            ])).unwrap();
            (200, vec![], body)
        } else if path == "/repos/badver/apps/releases/assets/102" {
            (200, vec![], wrong_for_srv.clone())
        } else {
            (404, vec![], b"{}".to_vec())
        }
    });

    let client = GitHubClient::new(Duration::from_secs(5), Some(&data), false);
    client.set_token(None);

    // Tampered SHA-256 must fail and leave old binary intact.
    let err = perform_self_update_with_api_root(&client, "tamper/apps", &data, &target, DEFAULT_ASSET_NAME, "0.1.0", &base, true, false).unwrap_err();
    assert!(err.contains("SHA-256 mismatch"), "{err}");
    assert_eq!(fs::read(&target).unwrap(), old_bin);

    // Substring version mismatch ("0.1.40" != "0.1.4") must fail and leave old binary intact.
    let err2 = perform_self_update_with_api_root(&client, "badver/apps", &data, &target, DEFAULT_ASSET_NAME, "0.1.0", &base, true, false).unwrap_err();
    assert!(err2.contains("unexpected version"), "{err2}");
    assert_eq!(fs::read(&target).unwrap(), old_bin);

    // Happy path replaces binary atomically with no leftover backup file.
    let outcome = perform_self_update_with_api_root(&client, "owner/apps", &data, &target, DEFAULT_ASSET_NAME, "0.1.0", &base, true, false).unwrap();
    match outcome {
        UpdateOutcome::Updated(rel) => assert_eq!(rel.version_str, "0.1.4"),
        other => panic!("expected Updated, got {other:?}"),
    }
    assert_eq!(fs::read(&target).unwrap(), good_bin);
    assert!(fs::read_dir(&tmp.0).unwrap().flatten().all(|e| {
        let name = e.file_name().to_string_lossy().into_owned();
        name == "data" || name == "commonui-installer"
    }));

    // Re-checking at the new version reports UpToDate.
    let outcome2 = perform_self_update_with_api_root(&client, "owner/apps", &data, &target, DEFAULT_ASSET_NAME, "0.1.4", &base, true, false).unwrap();
    assert_eq!(outcome2, UpdateOutcome::UpToDate);
}

#[test]
fn check_for_self_update_paginates_and_respects_force() {
    let tmp = TempDir::new("page");
    let data = tmp.0.join("data");
    let digest = format!("sha256:{}", "c".repeat(64));
    let d1 = digest.clone();
    let d2 = digest.clone();
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    let base = format!("http://{addr}");
    let next_url = format!("{base}/repos/owner/apps/releases?per_page=100&page=2");
    let reqs = std::sync::Arc::new(std::sync::Mutex::new(Vec::new()));
    let reqs_srv = std::sync::Arc::clone(&reqs);
    let srv = thread::spawn(move || {
        for i in 0..4 {
            let Ok((mut stream, _)) = listener.accept() else { break };
            let mut buf = [0u8; 4096];
            let n = stream.read(&mut buf).unwrap_or(0);
            let req = String::from_utf8_lossy(&buf[..n]);
            let path = req.lines().next().and_then(|l| l.split_whitespace().nth(1)).unwrap_or("/");
            reqs_srv.lock().unwrap().push(path.to_owned());
            // Match `&page=1` rather than `page=1`, because `per_page=100` also contains `page=1`.
            let (link, body) = if path.ends_with("&page=1") && i == 0 {
                (format!("Link: <{next_url}>; rel=\"next\"\r\n"), serde_json::to_vec(&json!([
                    {"tag_name": "mymedia-v0.0.45", "draft": false, "assets": []}
                ])).unwrap())
            } else {
                (String::new(), serde_json::to_vec(&json!([
                    {"tag_name": "commonui-installer-v0.1.5", "draft": false,
                     "assets": [{"name": DEFAULT_ASSET_NAME, "id": 55, "digest": if i == 1 { d2.clone() } else { d1.clone() }}]}
                ])).unwrap())
            };
            let head = format!("HTTP/1.1 200 OK\r\nContent-Length: {}\r\n{link}Connection: close\r\n\r\n", body.len());
            let _ = stream.write_all(head.as_bytes());
            let _ = stream.write_all(&body);
        }
    });

    let client = GitHubClient::new(Duration::from_secs(5), Some(&data), false);
    client.set_token(None);
    let found = check_for_self_update_with_api_root(&client, "owner/apps", &base, true, DEFAULT_ASSET_NAME, "0.1.0", false).unwrap().unwrap();
    assert_eq!(found.version, (0, 1, 5));

    let same_no_force = check_for_self_update_with_api_root(&client, "owner/apps", &base, true, DEFAULT_ASSET_NAME, "0.1.5", false).unwrap();
    assert!(same_no_force.is_none());

    let same_force = check_for_self_update_with_api_root(&client, "owner/apps", &base, true, DEFAULT_ASSET_NAME, "0.1.5", true).unwrap().unwrap();
    assert_eq!(same_force.version, (0, 1, 5));

    srv.join().unwrap();
    assert_eq!(
        reqs.lock().unwrap().as_slice(),
        [
            "/repos/owner/apps/releases?per_page=100&page=1",
            "/repos/owner/apps/releases?per_page=100&page=2",
            "/repos/owner/apps/releases?per_page=100&page=1",
            "/repos/owner/apps/releases?per_page=100&page=1",
        ]
    );
}

#[test]
fn verify_candidate_binary_rejects_bad_exit_and_wrong_version() {
    let tmp = TempDir::new("cand");
    let bad_exit = tmp.0.join("bad-exit");
    fs::write(&bad_exit, "#!/bin/sh\nexit 1\n").unwrap();
    fs::set_permissions(&bad_exit, fs::Permissions::from_mode(0o755)).unwrap();
    assert!(verify_candidate_binary(&bad_exit, "0.1.0").is_err());

    let wrong = tmp.0.join("wrong");
    fs::write(&wrong, "#!/bin/sh\necho 'commonui-installer 0.1.00'\n").unwrap();
    fs::set_permissions(&wrong, fs::Permissions::from_mode(0o755)).unwrap();
    assert!(verify_candidate_binary(&wrong, "0.1.0").is_err());
}

#[test]
fn self_update_lock_rejects_symlinks_and_serializes_access() {
    let tmp = TempDir::new("lock");
    let lock_path = tmp.0.join("self-update.lock");
    let outside = tmp.0.join("outside");
    fs::write(&outside, b"").unwrap();
    std::os::unix::fs::symlink(&outside, &lock_path).unwrap();
    assert!(FileLock::acquire_exclusive(&lock_path, "self-update lock").is_err());
    fs::remove_file(&lock_path).unwrap();

    let lock = FileLock::acquire_exclusive(&lock_path, "self-update lock").unwrap();
    assert!(FileLock::try_acquire_exclusive(&lock_path, "self-update lock").unwrap().is_none());
    drop(lock);
    assert!(FileLock::try_acquire_exclusive(&lock_path, "self-update lock").unwrap().is_some());
}
