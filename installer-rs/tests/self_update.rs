use commonui_installer::github::GitHubClient;
use commonui_installer::self_update::{
    DEFAULT_ASSET_NAME, DEFAULT_PAYLOAD_ASSET_NAME, UpdateOutcome,
    check_for_self_update_with_api_root, decode_latest_installer_release,
    decode_latest_sdk_release_with_base, decode_revision_response, install_self_with_api_root,
    is_cargo_target_binary, package_failure_hint, perform_self_update_with_api_root,
    process_start_time, reconcile_payload_assets, required_sdk_version_for_roots,
    resolve_sdk_release, sdk_health_issue_is_repairable, sdk_health_issue_with_runner,
    sdk_release_satisfies, sdk_version_is_older, verify_candidate_binary,
};
use commonui_installer::systemd::CmdOutput;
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
fn sdk_shadowing_quarantines_conflicting_user_qml_modules() {
    let tmp = TempDir::new("sdk-shadow");
    let data = tmp.0.join("data");
    let qml = tmp.0.join("home/.local/lib/qt6/qml");
    let modules = [
        "CommonUi/Helpers",
        "CommonUi/ThemeBridge",
        "Watchers/Native",
    ];
    for module in modules {
        let dir = qml.join(module);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("qmldir"), format!("module {}\n", module.replace('/', "."))).unwrap();
    }
    let issue = format!(
        "earlier QML import paths shadow the installed SDK: {}; move the conflicting module directories out of earlier QML import paths or put the SDK path first, then retry; this check changed no files",
        modules
            .iter()
            .map(|module| qml.join(module).to_string_lossy().into_owned())
            .collect::<Vec<_>>()
            .join(", ")
    );
    assert!(sdk_health_issue_is_repairable(&issue));
    let moved = commonui_installer::self_update::quarantine_sdk_shadowing(&issue, &data).unwrap();
    assert_eq!(moved.len(), modules.len(), "{moved:?}");
    for module in modules {
        assert!(
            fs::symlink_metadata(qml.join(module)).is_err(),
            "shadowing module must be moved out of the QML import path: {module}"
        );
    }
    let backup_root = data.join("commonui-apps-launcher/backups/sdk-qml-shadow");
    assert_eq!(fs::read_dir(&backup_root).unwrap().count(), modules.len());
    let backup_files: Vec<_> = fs::read_dir(&backup_root)
        .unwrap()
        .flatten()
        .map(|entry| entry.path().join("qmldir"))
        .collect();
    assert!(backup_files.iter().all(|path| path.is_file()));

    // Re-running after the conflicting modules are gone is a no-op.
    assert!(commonui_installer::self_update::quarantine_sdk_shadowing(&issue, &data).unwrap().is_empty());

    for unsafe_path in [
        "/usr/lib/qt6/qml/CommonUi/Helpers",
        "/home/user/.local/lib/qt6/qml/../../etc/CommonUi/Helpers",
        "/home/user/.local/lib/qt6/qml/Other/Thing",
    ] {
        let unsafe_issue = format!(
            "earlier QML import paths shadow the installed SDK: {unsafe_path}; move the conflicting module directories"
        );
        assert!(!sdk_health_issue_is_repairable(&unsafe_issue), "{unsafe_path}");
        assert!(commonui_installer::self_update::quarantine_sdk_shadowing(&unsafe_issue, &data).is_err());
    }

    let linked_target = tmp.0.join("checkout/CommonUi/Helpers");
    fs::create_dir_all(&linked_target).unwrap();
    fs::write(linked_target.join("qmldir"), "module Checkout.Helpers\n").unwrap();
    let linked_qml = tmp.0.join("linked/.local/lib/qt6/qml/CommonUi");
    fs::create_dir_all(linked_qml.parent().unwrap()).unwrap();
    std::os::unix::fs::symlink(linked_target.parent().unwrap(), &linked_qml).unwrap();
    let linked_issue = format!(
        "earlier QML import paths shadow the installed SDK: {}; move the conflicting module directories",
        linked_qml.join("Helpers").display()
    );
    let err = commonui_installer::self_update::quarantine_sdk_shadowing(&linked_issue, &data)
        .unwrap_err();
    assert!(err.contains("symlinked or non-directory parent"), "{err}");
    assert!(linked_target.join("qmldir").is_file());
}

#[test]
fn commonui_sdk_requirement_aggregates_roots_and_selects_latest_release() {
    let tmp = TempDir::new("sdk-agg");
    let payload = tmp.0.join("payload");
    let bundle = tmp.0.join("bundle");
    fs::create_dir_all(&payload).unwrap();
    fs::create_dir_all(&bundle).unwrap();
    fs::write(payload.join("commonui-sdk.required"), "0.0.31\n").unwrap();
    fs::write(bundle.join("commonui-sdk.required"), "0.0.33\n").unwrap();
    assert_eq!(
        required_sdk_version_for_roots(&payload, &[payload.clone(), bundle.clone()]),
        Some("0.0.33".to_owned())
    );
    assert_eq!(
        required_sdk_version_for_roots(&payload, &[bundle.clone(), payload.clone()]),
        Some("0.0.33".to_owned())
    );
    fs::write(bundle.join("commonui-sdk.required"), "0.0.32\n").unwrap();
    assert_eq!(
        required_sdk_version_for_roots(&payload, &[payload.clone(), bundle.clone()]),
        Some("0.0.32".to_owned())
    );
    fs::remove_file(bundle.join("commonui-sdk.required")).unwrap();
    assert_eq!(
        required_sdk_version_for_roots(&payload, &[payload.clone(), bundle.clone()]),
        Some("0.0.31".to_owned())
    );
    let dev = tmp.0.join("dev");
    fs::create_dir_all(dev.join("commonui-sdk")).unwrap();
    fs::write(dev.join("commonui-sdk/VERSION"), "0.0.30\n").unwrap();
    assert_eq!(
        required_sdk_version_for_roots(&dev, std::slice::from_ref(&dev)),
        Some("0.0.30".to_owned())
    );

    let digest = format!("sha256:{}", "f".repeat(64));
    let sdk_release = |ver: &str, id: u64| -> serde_json::Value {
        json!({
            "tag_name": format!("commonui-sdk-v{ver}"),
            "draft": false,
            "assets": [{
                "name": format!("commonui-sdk-{ver}-1-x86_64.pkg.tar.zst"),
                "id": id,
                "state": "uploaded",
                "digest": digest,
            }]
        })
    };
    let mut prerelease = sdk_release("0.0.33", 33);
    prerelease["prerelease"] = json!(true);
    let mut draft = sdk_release("0.0.34", 34);
    draft["draft"] = json!(true);
    let mut bad_digest = sdk_release("0.0.35", 35);
    bad_digest["assets"][0]["digest"] = json!("sha256:bad");
    let mut uploading = sdk_release("0.0.36", 36);
    uploading["assets"][0]["state"] = json!("uploading");
    let mut insecure_url = sdk_release("0.0.37", 37);
    insecure_url["assets"][0]["browser_download_url"] = json!("http://github.com/insecure");
    let mut wrong_asset = sdk_release("0.0.38", 38);
    wrong_asset["assets"][0]["name"] = json!("commonui-sdk-0.0.38-1-x86_64.zip");
    let releases = json!([
        sdk_release("0.0.31", 31),
        sdk_release("0.0.32", 32),
        prerelease,
        draft,
        bad_digest,
        uploading,
        insecure_url,
        wrong_asset,
    ]);
    let body = serde_json::to_vec(&releases).unwrap();
    let rel = decode_latest_sdk_release_with_base(
        &body,
        "owner/apps",
        "https://api.github.com",
    )
    .unwrap()
    .unwrap();
    assert_eq!(rel.version_str, "0.0.32");
    assert_eq!(rel.tag_name, "commonui-sdk-v0.0.32");
    assert_eq!(rel.asset_name, "commonui-sdk-0.0.32-1-x86_64.pkg.tar.zst");
    assert_eq!(rel.asset_id, 32);
    assert_eq!(
        rel.download_url,
        "https://api.github.com/repos/owner/apps/releases/assets/32"
    );
    assert!(sdk_release_satisfies(&rel, "0.0.31").is_ok());
    assert!(sdk_release_satisfies(&rel, "0.0.32").is_ok());
    let err = sdk_release_satisfies(&rel, "0.0.33").unwrap_err();
    assert!(err.contains("does not satisfy required 0.0.33"), "{err}");
    assert!(sdk_release_satisfies(&rel, "bad").is_err());
    assert!(sdk_version_is_older("0.0.31", "0.0.32"));
    assert!(!sdk_version_is_older("0.0.32", "0.0.32"));
    assert!(!sdk_version_is_older("0.0.33", "0.0.32"));
    assert!(!sdk_version_is_older("bad", "0.0.32"));
}

#[test]
fn sdk_health_check_detects_damaged_package_files_and_probe_failure() {
    let tmp = TempDir::new("sdk-health");
    let apps = tmp.0.join("apps");
    fs::create_dir_all(apps.join("scripts")).unwrap();
    fs::write(
        apps.join("scripts/check_commonui_sdk.py"),
        "#!/usr/bin/env python3\nraise SystemExit(0)\n",
    )
    .unwrap();
    let qml = tmp.0.join("qml");
    for rel in commonui_installer::self_update::SDK_QML_FILES {
        let path = qml.join(rel);
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        fs::write(&path, b"present\n").unwrap();
    }
    let pacman = PathBuf::from("/usr/bin/pacman");

    let mut calls = Vec::new();
    let mut clean_runner = |program: &str, args: &[&str]| {
        calls.push(format!("{program} {}", args.join(" ")));
        if program == "python3" {
            CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
        } else if args.first() == Some(&"-Qkk") {
            CmdOutput {
                code: 0,
                stdout: "commonui-sdk: 247 total files, 0 altered files\n".to_owned(),
                stderr: String::new(),
            }
        } else {
            CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
        }
    };
    assert_eq!(
        sdk_health_issue_with_runner(
            &apps,
            Some(&qml),
            Some("0.0.43"),
            Some(&pacman),
            &mut clean_runner
        ),
        None
    );
    assert!(calls.iter().any(|call| call.ends_with("-Qkk commonui-sdk")), "{calls:?}");
    assert!(calls.iter().any(|call| call.starts_with("python3 ")), "{calls:?}");

    let mut damaged_runner = |program: &str, args: &[&str]| {
        if program == "python3" {
            CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
        } else if args.first() == Some(&"-Qkk") {
            CmdOutput {
                code: 1,
                stdout: "commonui-sdk: /usr/lib/python3.14/site-packages/commonui.py (No such file or directory)\ncommonui-sdk: 247 total files, 1 altered file\n".to_owned(),
                stderr: String::new(),
            }
        } else {
            CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
        }
    };
    let issue = sdk_health_issue_with_runner(
        &apps,
        Some(&qml),
        Some("0.0.43"),
        Some(&pacman),
        &mut damaged_runner,
    )
    .expect("damaged package files must fail SDK health");
    assert!(issue.contains("missing or modified"), "{issue}");

    let mut probe_fail_runner = |program: &str, args: &[&str]| {
        if program == "python3" {
            CmdOutput {
                code: 1,
                stdout: String::new(),
                stderr: "SDK import failed\n".to_owned(),
            }
        } else if args.first() == Some(&"-Qkk") {
            CmdOutput {
                code: 0,
                stdout: "commonui-sdk: 247 total files, 0 altered files\n".to_owned(),
                stderr: String::new(),
            }
        } else {
            CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
        }
    };
    let issue = sdk_health_issue_with_runner(
        &apps,
        Some(&qml),
        Some("0.0.43"),
        Some(&pacman),
        &mut probe_fail_runner,
    )
    .expect("probe failure must fail SDK health");
    assert!(issue.contains("SDK import failed"), "{issue}");

    fs::remove_file(qml.join("CommonUi/Theme.qml")).unwrap();
    let mut no_call_runner = |_program: &str, _args: &[&str]| -> CmdOutput {
        panic!("missing QML runtime must be reported before running package probes")
    };
    let issue = sdk_health_issue_with_runner(
        &apps,
        Some(&qml),
        Some("0.0.43"),
        Some(&pacman),
        &mut no_call_runner,
    )
    .expect("missing runtime files must fail SDK health");
    assert!(issue.contains("QML runtime files are missing"), "{issue}");
}

#[test]
fn sdk_repair_resolves_latest_published_release_and_enforces_minimum() {
    let tmp = TempDir::new("sdk-resolve");
    let data = tmp.0.join("data");
    let digest = format!("sha256:{}", "e".repeat(64));
    let release_body = serde_json::to_vec(&json!([
        {
            "tag_name": "commonui-sdk-v0.0.31",
            "draft": false,
            "assets": [{
                "name": "commonui-sdk-0.0.31-1-x86_64.pkg.tar.zst",
                "id": 31,
                "digest": digest,
            }]
        },
        {
            "tag_name": "commonui-sdk-v0.0.32",
            "draft": false,
            "assets": [{
                "name": "commonui-sdk-0.0.32-1-x86_64.pkg.tar.zst",
                "id": 32,
                "digest": digest,
            }]
        }
    ]))
    .unwrap();
    let base = spawn_mock_server(2, move |path| {
        if path.starts_with("/repos/owner/apps/releases?per_page=100&page=1") {
            (200, vec![], release_body.clone())
        } else {
            (404, vec![], b"{}".to_vec())
        }
    });
    let client = GitHubClient::new(Duration::from_secs(5), Some(&data), false);
    client.set_token(None);

    let latest = resolve_sdk_release(&client, "owner/apps", &base, "0.0.31", None, true)
        .unwrap();
    assert_eq!(latest.version_str, "0.0.32");
    assert_eq!(latest.asset_id, 32);
    assert_eq!(
        latest.download_url,
        format!("{base}/repos/owner/apps/releases/assets/32")
    );

    let known = resolve_sdk_release(
        &client,
        "owner/apps",
        "http://127.0.0.1:9",
        "0.0.31",
        Some(&latest),
        true,
    )
    .unwrap();
    assert_eq!(known, latest);

    let err = resolve_sdk_release(&client, "owner/apps", &base, "0.0.33", None, true)
        .unwrap_err();
    assert!(err.contains("does not satisfy required 0.0.33"), "{err}");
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
    let err = perform_self_update_with_api_root(
        &client,
        commonui_installer::self_update::SelfUpdateRequest {
            repo: "tamper/apps",
            data_home: &data,
            target_exe: &target,
            asset_name: DEFAULT_ASSET_NAME,
            current_version: "0.1.0",
            api_root: &base,
            allow_any_link_host: true,
            force: false,
        },
    ).unwrap_err();
    assert!(err.contains("SHA-256 mismatch"), "{err}");
    assert_eq!(fs::read(&target).unwrap(), old_bin);

    // Substring version mismatch ("0.1.40" != "0.1.4") must fail and leave old binary intact.
    let err2 = perform_self_update_with_api_root(
        &client,
        commonui_installer::self_update::SelfUpdateRequest {
            repo: "badver/apps",
            data_home: &data,
            target_exe: &target,
            asset_name: DEFAULT_ASSET_NAME,
            current_version: "0.1.0",
            api_root: &base,
            allow_any_link_host: true,
            force: false,
        },
    ).unwrap_err();
    assert!(err2.contains("unexpected version"), "{err2}");
    assert_eq!(fs::read(&target).unwrap(), old_bin);

    // Happy path replaces binary atomically with no leftover backup file.
    let outcome = perform_self_update_with_api_root(
        &client,
        commonui_installer::self_update::SelfUpdateRequest {
            repo: "owner/apps",
            data_home: &data,
            target_exe: &target,
            asset_name: DEFAULT_ASSET_NAME,
            current_version: "0.1.0",
            api_root: &base,
            allow_any_link_host: true,
            force: false,
        },
    ).unwrap();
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
    let outcome2 = perform_self_update_with_api_root(
        &client,
        commonui_installer::self_update::SelfUpdateRequest {
            repo: "owner/apps",
            data_home: &data,
            target_exe: &target,
            asset_name: DEFAULT_ASSET_NAME,
            current_version: "0.1.4",
            api_root: &base,
            allow_any_link_host: true,
            force: false,
        },
    ).unwrap();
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
        for i in 0..5 {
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

    let older_force = check_for_self_update_with_api_root(&client, "owner/apps", &base, true, DEFAULT_ASSET_NAME, "0.1.6", true).unwrap();
    assert!(older_force.is_none());

    srv.join().unwrap();
    assert_eq!(
        reqs.lock().unwrap().as_slice(),
        [
            "/repos/owner/apps/releases?per_page=100&page=1",
            "/repos/owner/apps/releases?per_page=100&page=2",
            "/repos/owner/apps/releases?per_page=100&page=1",
            "/repos/owner/apps/releases?per_page=100&page=1",
            "/repos/owner/apps/releases?per_page=100&page=1",
        ]
    );
}

#[test]
fn check_for_self_update_paginates_configurable_loopback_api_without_allow_any_host() {
    let tmp = TempDir::new("page-loopback");
    let data = tmp.0.join("data");
    let digest = format!("sha256:{}", "d".repeat(64));
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    let base = format!("http://{addr}");
    let next_url = format!("{base}/repos/owner/apps/releases?per_page=100&page=2");
    let srv = thread::spawn(move || {
        for i in 0..2 {
            let Ok((mut stream, _)) = listener.accept() else {
                break;
            };
            let mut buf = [0u8; 4096];
            let n = stream.read(&mut buf).unwrap_or(0);
            let req = String::from_utf8_lossy(&buf[..n]);
            let path = req
                .lines()
                .next()
                .and_then(|l| l.split_whitespace().nth(1))
                .unwrap_or("/");
            let (link, body) = if path.ends_with("&page=1") && i == 0 {
                (
                    format!("Link: <{next_url}>; rel=\"next\"\r\n"),
                    b"[]".to_vec(),
                )
            } else {
                (
                    String::new(),
                    serde_json::to_vec(&json!([{
                        "tag_name": "commonui-installer-v0.1.5",
                        "draft": false,
                        "assets": [{
                            "name": DEFAULT_ASSET_NAME,
                            "id": 55,
                            "digest": digest
                        }]
                    }]))
                    .unwrap(),
                )
            };
            let head = format!(
                "HTTP/1.1 200 OK\r\nContent-Length: {}\r\n{link}Connection: close\r\n\r\n",
                body.len()
            );
            let _ = stream.write_all(head.as_bytes());
            let _ = stream.write_all(&body);
        }
    });

    let client = GitHubClient::new(Duration::from_secs(5), Some(&data), false);
    client.set_token(None);
    let found = check_for_self_update_with_api_root(
        &client,
        "owner/apps",
        &base,
        false,
        DEFAULT_ASSET_NAME,
        "0.1.0",
        false,
    )
    .unwrap()
    .unwrap();
    assert_eq!(found.version, (0, 1, 5));
    srv.join().unwrap();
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

fn create_payload_tarball(work_dir: &std::path::Path, rev: &str, with_symlink: bool) -> Vec<u8> {
    let src = work_dir.join("payload-src");
    let _ = fs::remove_dir_all(&src);
    fs::create_dir_all(src.join("scripts")).unwrap();
    fs::create_dir_all(src.join("systemd/plasma-plasmashell.service.d")).unwrap();
    fs::create_dir_all(src.join("mime")).unwrap();
    fs::create_dir_all(src.join("completions")).unwrap();
    fs::create_dir_all(src.join("plasmoids")).unwrap();
    fs::write(src.join("BUILD_REVISION"), format!("{rev}\n")).unwrap();
    fs::write(
        src.join("release-components.json"),
        json!({
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}},
            "components": [{"id": "sample-app", "version": "v0.0.1", "release": true, "install": "binary", "artifact": "sample-app"}]
        })
        .to_string(),
    )
    .unwrap();
    fs::write(src.join("commonui-sdk.required"), "0.0.31\n").unwrap();
    let app_release = "#!/usr/bin/env python3\n# app release\n";
    fs::write(src.join("scripts/app_release.py"), app_release).unwrap();
    fs::write(
        src.join("payload-manifest.json"),
        json!({
            "schema_version": 1,
            "files": [{
                "path": "scripts/app_release.py",
                "sha256": sha256_hex(app_release.as_bytes()),
                "size": app_release.len()
            }]
        })
        .to_string(),
    )
    .unwrap();
    fs::write(src.join("scripts/app_build.py"), "# app build\n").unwrap();
    fs::write(src.join("scripts/dotfiles_sync_gate.py"), "#!/usr/bin/env python3\n# gate\n").unwrap();
    fs::write(src.join("scripts/setup_symlinks.py"), "#!/usr/bin/env python3\n# links\n").unwrap();
    fs::write(src.join("scripts/check_commonui_sdk.py"), "# sdk probe\n").unwrap();
    fs::write(src.join("scripts/plasma_crash_guard.py"), "#!/usr/bin/env python3\n# guard\n").unwrap();
    fs::write(src.join("scripts/ram-build-reaper.sh"), "#!/bin/sh\n# reaper\n").unwrap();
    fs::write(src.join("systemd/commonui-installer.service"), "[Service]\nExecStart=%h/.local/bin/commonui-installer daemon\n").unwrap();
    fs::write(src.join("systemd/watchlistd.service"), "[Service]\nExecStart=%h/.local/bin/watchlistd\n").unwrap();
    fs::write(src.join("systemd/watchers.service"), "[Service]\nExecStart=%h/.local/bin/watchers\n").unwrap();
    fs::write(src.join("systemd/mytoolbox.service"), "[Service]\nExecStart=%h/.local/bin/mytoolbox\n").unwrap();
    fs::write(src.join("systemd/everything-search-hdd-indexer.service"), "[Service]\nExecStart=%h/.local/bin/everything-search-hdd-indexer\n").unwrap();
    fs::write(src.join("systemd/everything-search-hdd-indexer.timer"), "[Timer]\nOnBootSec=5min\n").unwrap();
    fs::write(src.join("systemd/plasma-plasmashell.service.d/10-commonui-resilience.conf"), "[Unit]\nStartLimitIntervalSec=0\n").unwrap();
    fs::write(src.join("mime/audioeditor-mue.xml"), "<mime-info/>\n").unwrap();
    fs::write(src.join("completions/commonui-installer.bash"), "# completion\n").unwrap();
    if with_symlink {
        std::os::unix::fs::symlink("/etc/passwd", src.join("scripts/evil")).unwrap();
    }
    let tar_out = work_dir.join("payload.tar.gz");
    let status = std::process::Command::new("tar")
        .args(["-C", &src.to_string_lossy(), "-czf", &tar_out.to_string_lossy(), "."])
        .status()
        .unwrap();
    assert!(status.success());
    let bytes = fs::read(&tar_out).unwrap();
    let _ = fs::remove_file(&tar_out);
    let _ = fs::remove_dir_all(&src);
    bytes
}

#[test]
fn self_update_updates_payload_and_install_self_works_without_repo() {
    let tmp = TempDir::new("payload");
    let data = tmp.0.join("data");
    let cfg = tmp.0.join("config");
    let bin_dir = tmp.0.join("bin");
    fs::create_dir_all(&bin_dir).unwrap();
    let target = bin_dir.join("commonui-installer");
    let old_bin = b"#!/bin/sh\necho 'commonui-installer 0.1.0'\n".to_vec();
    fs::write(&target, &old_bin).unwrap();
    fs::set_permissions(&target, fs::Permissions::from_mode(0o755)).unwrap();

    let new_bin = b"#!/bin/sh\necho 'commonui-installer 0.1.9 (cccccccccccccccccccccccccccccccccccccccc)'\n".to_vec();
    let bin_digest = sha256_hex(&new_bin);
    let same_version_bin = format!(
        "#!/bin/sh\necho 'commonui-installer {}'\n",
        commonui_installer::BUILD_VERSION
    )
    .into_bytes();
    let same_version_bin_digest = sha256_hex(&same_version_bin);
    let good_tar = create_payload_tarball(&tmp.0, &"c".repeat(40), false);
    let good_tar_digest = sha256_hex(&good_tar);
    let evil_tar = create_payload_tarball(&tmp.0, &"d".repeat(40), true);
    let evil_tar_digest = sha256_hex(&evil_tar);

    let bad_meta = serde_json::to_vec(&json!([{
        "tag_name": "commonui-installer-v0.1.9", "draft": false,
        "assets": [
            {"name": DEFAULT_ASSET_NAME, "id": 10, "digest": format!("sha256:{bin_digest}")},
            {"name": DEFAULT_PAYLOAD_ASSET_NAME, "id": 11, "digest": "sha256:bad"}
        ]
    }]))
    .unwrap();
    assert!(decode_latest_installer_release(&bad_meta, "owner/apps", DEFAULT_ASSET_NAME).unwrap().is_none());

    let bin_srv = new_bin.clone();
    let same_bin_srv = same_version_bin.clone();
    let tar_srv = good_tar.clone();
    let tar_srv2 = good_tar.clone();
    let evil_srv = evil_tar.clone();
    let bin_d = bin_digest.clone();
    let same_bin_d = same_version_bin_digest.clone();
    let tar_d = good_tar_digest.clone();
    let evil_d = evil_tar_digest.clone();
    let base = spawn_mock_server(48, move |path| {
        if path.starts_with("/repos/evil/apps/releases?") {
            (200, vec![], serde_json::to_vec(&json!([{
                "tag_name": "commonui-installer-v0.1.9", "draft": false,
                "assets": [
                    {"name": DEFAULT_ASSET_NAME, "id": 1, "digest": format!("sha256:{bin_d}")},
                    {"name": DEFAULT_PAYLOAD_ASSET_NAME, "id": 2, "digest": format!("sha256:{evil_d}")}
                ]
            }])).unwrap())
        } else if path == "/repos/evil/apps/releases/assets/1" {
            (200, vec![], bin_srv.clone())
        } else if path == "/repos/evil/apps/releases/assets/2" {
            (200, vec![], evil_srv.clone())
        } else if path.starts_with("/repos/owner/apps/releases?") {
            (200, vec![], serde_json::to_vec(&json!([{
                "tag_name": "commonui-installer-v0.1.9", "draft": false,
                "assets": [
                    {"name": DEFAULT_ASSET_NAME, "id": 10, "digest": format!("sha256:{bin_d}")},
                    {"name": DEFAULT_PAYLOAD_ASSET_NAME, "id": 11, "digest": format!("sha256:{tar_d}")}
                ]
            }])).unwrap())
        } else if path == "/repos/owner/apps/releases/assets/10" {
            (200, vec![], bin_srv.clone())
        } else if path == "/repos/owner/apps/releases/assets/11" {
            (200, vec![], tar_srv.clone())
        } else if path.starts_with("/repos/same/apps/releases?") {
            (200, vec![], serde_json::to_vec(&json!([{
                "tag_name": format!("commonui-installer-v{}", commonui_installer::BUILD_VERSION),
                "draft": false,
                "assets": [
                    {"name": DEFAULT_ASSET_NAME, "id": 20, "digest": format!("sha256:{same_bin_d}")},
                    {"name": DEFAULT_PAYLOAD_ASSET_NAME, "id": 21, "digest": format!("sha256:{tar_d}")}
                ]
            }])).unwrap())
        } else if path == "/repos/same/apps/releases/assets/20" {
            (200, vec![], same_bin_srv.clone())
        } else if path == "/repos/same/apps/releases/assets/21" {
            (200, vec![], tar_srv2.clone())
        } else if path.starts_with("/repos/nopayload/apps/releases?") {
            (200, vec![], serde_json::to_vec(&json!([{
                "tag_name": format!("commonui-installer-v{}", commonui_installer::BUILD_VERSION),
                "draft": false,
                "prerelease": false,
                "body": format!("Built from {}.", "e".repeat(40)),
                "assets": [
                    {
                        "name": DEFAULT_ASSET_NAME,
                        "id": 30,
                        "digest": format!("sha256:{}", "9".repeat(64))
                    }
                ]
            }])).unwrap())
        } else {
            (404, vec![], b"{}".to_vec())
        }
    });

    let client = GitHubClient::new(Duration::from_secs(5), Some(&data), false);
    client.set_token(None);

    // Symlink inside payload tarball must fail BEFORE swapping the binary.
    let err = perform_self_update_with_api_root(
        &client,
        commonui_installer::self_update::SelfUpdateRequest {
            repo: "evil/apps",
            data_home: &data,
            target_exe: &target,
            asset_name: DEFAULT_ASSET_NAME,
            current_version: "0.1.0",
            api_root: &base,
            allow_any_link_host: true,
            force: false,
        },
    )
    .unwrap_err();
    assert!(err.contains("unsupported entry type"), "{err}");
    assert_eq!(fs::read(&target).unwrap(), old_bin);

    // Valid self-update installs BOTH the binary and the payload tree.
    let out = perform_self_update_with_api_root(
        &client,
        commonui_installer::self_update::SelfUpdateRequest {
            repo: "owner/apps",
            data_home: &data,
            target_exe: &target,
            asset_name: DEFAULT_ASSET_NAME,
            current_version: "0.1.0",
            api_root: &base,
            allow_any_link_host: true,
            force: false,
        },
    )
    .unwrap();
    match out {
        UpdateOutcome::Updated(rel) => assert!(rel.payload.is_some()),
        other => panic!("expected Updated, got {other:?}"),
    }
    assert_eq!(fs::read(&target).unwrap(), new_bin);
    let payload_dir = data.join("commonui-installer");
    assert!(payload_dir.join("release-components.json").is_file());
    assert_eq!(fs::read_to_string(payload_dir.join("BUILD_REVISION")).unwrap().trim(), "c".repeat(40));

    // Reconcile preserves an existing live dev symlink while installing regular assets.
    let live_target = tmp.0.join("repo-unit.service");
    fs::write(&live_target, "[Service]\n# dev-owned\n").unwrap();
    let watchlist_dest = cfg.join("systemd/user/watchlistd.service");
    fs::create_dir_all(watchlist_dest.parent().unwrap()).unwrap();
    std::os::unix::fs::symlink(&live_target, &watchlist_dest).unwrap();

    let rep = reconcile_payload_assets(&payload_dir, &data, &cfg, &bin_dir, false, true).unwrap();
    assert!(rep.systemd_changed);
    assert!(watchlist_dest.is_symlink());
    assert_eq!(fs::read_to_string(&live_target).unwrap(), "[Service]\n# dev-owned\n");
    assert!(bin_dir.join("dotfiles-sync-gate").is_file());
    assert!(bin_dir.join("plasma-crash-guard").is_file());
    assert!(data.join("mime/packages/audioeditor-mue.xml").is_file());
    assert!(data.join("bash-completion/completions/commonui-installer").is_file());
    let svc = fs::read_to_string(cfg.join("systemd/user/commonui-installer.service")).unwrap();
    assert!(svc.contains(&bin_dir.join("commonui-installer").to_string_lossy().into_owned()));

    // install_self bootstraps a fresh data_home without any repo.
    let fresh_data = tmp.0.join("fresh-data");
    let fresh_cfg = tmp.0.join("fresh-cfg");
    let fresh_bin = tmp.0.join("fresh-bin");
    fs::create_dir_all(&fresh_bin).unwrap();
    fs::write(fresh_bin.join("commonui-installer"), &old_bin).unwrap();
    fs::set_permissions(fresh_bin.join("commonui-installer"), fs::Permissions::from_mode(0o755)).unwrap();
    let msg = install_self_with_api_root(
        &client,
        commonui_installer::self_update::InstallSelfRequest {
            repo: "owner/apps",
            data_home: &fresh_data,
            config_home: &fresh_cfg,
            install_dir: &fresh_bin,
            api_root: &base,
            allow_any_link_host: true,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home: false,
            run_systemd: false,
            force: false,
        },
    )
    .unwrap();
    assert!(msg.contains("0.1.9"));
    assert!(fresh_data.join("commonui-installer/release-components.json").is_file());
    assert!(fresh_bin.join("dotfiles-sync-gate").is_file());
    assert!(fresh_cfg.join("systemd/user/commonui-installer.service").is_file());
    assert!(fresh_cfg.join("systemd/user/watchlistd.service").is_file());

    // When the downloaded binary already matches the latest release version, install_self still fetches the payload.
    let same_data = tmp.0.join("same-data");
    let same_cfg = tmp.0.join("same-cfg");
    let same_bin = tmp.0.join("same-bin");
    fs::create_dir_all(&same_bin).unwrap();
    let same_msg = install_self_with_api_root(
        &client,
        commonui_installer::self_update::InstallSelfRequest {
            repo: "same/apps",
            data_home: &same_data,
            config_home: &same_cfg,
            install_dir: &same_bin,
            api_root: &base,
            allow_any_link_host: true,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home: false,
            run_systemd: false,
            force: false,
        },
    )
    .unwrap();
    assert!(same_msg.contains(commonui_installer::BUILD_VERSION));
    assert!(same_data.join("commonui-installer/release-components.json").is_file());
    assert!(same_bin.join("dotfiles-sync-gate").is_file());
    assert!(same_cfg.join("systemd/user/commonui-installer.service").is_file());
    assert_eq!(
        commonui_installer::self_update::installed_payload_issue(
            &same_data.join("commonui-installer")
        ),
        None
    );

    // A damaged payload file forces a non-force install_self run to redownload
    // and heal the payload even when the binary version and revision match.
    let app_release_path = same_data.join("commonui-installer/scripts/app_release.py");
    let original_app_release = fs::read(&app_release_path).unwrap();
    let mut corrupted_app_release = original_app_release.clone();
    corrupted_app_release[0] = b'!';
    assert_eq!(corrupted_app_release.len(), original_app_release.len());
    fs::write(&app_release_path, &corrupted_app_release).unwrap();
    assert!(
        commonui_installer::self_update::installed_payload_issue(
            &same_data.join("commonui-installer")
        )
        .is_some_and(|issue| issue.contains("app_release.py"))
    );
    let healed = install_self_with_api_root(
        &client,
        commonui_installer::self_update::InstallSelfRequest {
            repo: "same/apps",
            data_home: &same_data,
            config_home: &same_cfg,
            install_dir: &same_bin,
            api_root: &base,
            allow_any_link_host: true,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home: false,
            run_systemd: false,
            force: false,
        },
    )
    .unwrap();
    assert!(healed.contains(commonui_installer::BUILD_VERSION));
    assert_eq!(fs::read(&app_release_path).unwrap(), original_app_release);

    fs::write(
        same_data.join("commonui-installer/BUILD_REVISION"),
        format!("{}\n", "d".repeat(40)),
    )
    .unwrap();
    install_self_with_api_root(
        &client,
        commonui_installer::self_update::InstallSelfRequest {
            repo: "same/apps",
            data_home: &same_data,
            config_home: &same_cfg,
            install_dir: &same_bin,
            api_root: &base,
            allow_any_link_host: true,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home: false,
            run_systemd: false,
            force: false,
        },
    )
    .unwrap();
    assert_eq!(
        fs::read_to_string(same_data.join("commonui-installer/BUILD_REVISION"))
            .unwrap()
            .trim(),
        "c".repeat(40)
    );

    // A damaged payload must not be reported as repaired when the remote release
    // has no payload archive to restore it from.
    let broken_data = tmp.0.join("broken-data");
    let broken_cfg = tmp.0.join("broken-cfg");
    let broken_bin = tmp.0.join("broken-bin");
    fs::create_dir_all(&broken_bin).unwrap();
    let broken_payload = broken_data.join("commonui-installer");
    fs::create_dir_all(&broken_payload).unwrap();
    fs::write(broken_payload.join("release-components.json"), "{}\n").unwrap();
    assert!(
        commonui_installer::self_update::installed_payload_issue(&broken_payload).is_some()
    );
    let err = install_self_with_api_root(
        &client,
        commonui_installer::self_update::InstallSelfRequest {
            repo: "nopayload/apps",
            data_home: &broken_data,
            config_home: &broken_cfg,
            install_dir: &broken_bin,
            api_root: &base,
            allow_any_link_host: true,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home: false,
            run_systemd: false,
            force: false,
        },
    )
    .unwrap_err();
    assert!(
        err.contains("could not repair CommonUI Installer payload"),
        "{err}"
    );
    assert!(
        commonui_installer::self_update::installed_payload_issue(&broken_payload).is_some()
    );

    // --force reinstalls the same-version binary as well as the payload.
    let forced = install_self_with_api_root(
        &client,
        commonui_installer::self_update::InstallSelfRequest {
            repo: "same/apps",
            data_home: &same_data,
            config_home: &same_cfg,
            install_dir: &same_bin,
            api_root: &base,
            allow_any_link_host: true,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home: false,
            run_systemd: false,
            force: true,
        },
    )
    .unwrap();
    assert!(forced.contains(commonui_installer::BUILD_VERSION));
    assert_eq!(
        fs::read(same_bin.join("commonui-installer")).unwrap(),
        same_version_bin
    );
}
