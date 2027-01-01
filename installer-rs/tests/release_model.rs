use commonui_installer::config::DEFAULT_REPO;
use commonui_installer::manifest::{
    app_status, decode_active_release_job_versions, decode_active_release_run_ids,
    decode_github_manifest_response, decode_github_release_asset_digests,
    decode_github_release_test_statuses, decode_github_release_versions,
    decode_github_releases_response, decode_latest_release_run,
    detect_cpu_target, expected_release_assets, github_next_page_url,
    github_next_page_url_with_base, github_releases_url,
    pending_release_message, release_run_failure_message, validate_manifest_shape,
};
use commonui_installer::self_update::{
    DEFAULT_GITHUB_API_ROOT, github_api_base_https_only, normalize_github_api_base,
};
use commonui_installer::notify::{
    INSTALLER_ICON_NAME, INSTALLER_ICON_SVG, PLASMASHELL_RESTART_BODY,
    ensure_installer_tray_icon, login_update_autostart_path, notify_send_argv,
    remove_login_update_autostart, write_login_update_autostart,
};
use commonui_installer::systemd::{
    CmdOutput, SERVICE_DROPIN_NAME, SYSTEMCTL_RESTART_TIMEOUT_SECS,
    reconcile_user_services_with, repair_failed_user_services_with,
    restart_services_for_installs_with, service_needs_restart, write_user_service_dropins,
};
use commonui_installer::base64_encode;
use serde_json::{Map, Value, json};
use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::os::unix::fs::PermissionsExt;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};

static SEQ: AtomicU64 = AtomicU64::new(0);
struct TempDir(PathBuf);
impl TempDir {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!(
            "commonui-rel-test-{name}-{}-{}",
            std::process::id(),
            SEQ.fetch_add(1, Ordering::Relaxed)
        ));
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

fn fixture_manifest(components: Value) -> Value {
    json!({
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {"native": {}, "intel13": {}, "intel11": {}, "amd5700u": {}},
        "components": components,
    })
}

#[test]
fn github_api_base_override_accepts_https_and_loopback_http_only() {
    assert_eq!(
        normalize_github_api_base("https://api.github.com/").unwrap(),
        DEFAULT_GITHUB_API_ROOT
    );
    assert!(github_api_base_https_only(DEFAULT_GITHUB_API_ROOT));
    assert_eq!(
        normalize_github_api_base("http://127.0.0.1:4567/").unwrap(),
        "http://127.0.0.1:4567"
    );
    assert!(!github_api_base_https_only("http://127.0.0.1:4567"));
    assert_eq!(
        normalize_github_api_base("http://localhost:8080").unwrap(),
        "http://localhost:8080"
    );
    assert_eq!(
        normalize_github_api_base("http://[::1]:8080").unwrap(),
        "http://[::1]:8080"
    );
    assert_eq!(
        normalize_github_api_base("HTTP://LOCALHOST:8080/").unwrap(),
        "http://localhost:8080"
    );
    assert!(!github_api_base_https_only("HTTP://LOCALHOST:8080"));
    assert_eq!(
        normalize_github_api_base("https://api.github.com:443/").unwrap(),
        DEFAULT_GITHUB_API_ROOT
    );
    assert_eq!(
        normalize_github_api_base("http://LOCALHOST:80/").unwrap(),
        "http://localhost"
    );
    for invalid in [
        "",
        "not-a-url",
        "http://example.com",
        "ftp://127.0.0.1:4567",
        "https://user:pass@example.com",
        "https://example.com/api",
        "https://example.com?x=1",
        "https://example.com#frag",
    ] {
        assert!(
            normalize_github_api_base(invalid).is_err(),
            "expected {invalid:?} to be rejected"
        );
    }
}

#[test]
fn cpu_target_detection_matches_profiles_and_fallbacks() {
    let mut targets = Map::new();
    for k in ["native", "intel13", "intel11", "amd5700u"] {
        targets.insert(k.to_owned(), json!({}));
    }
    assert_eq!(detect_cpu_target(&targets, Some("13th Gen Intel(R) Core(TM) i7-13700H"), Some("x86_64")), "intel13");
    assert_eq!(detect_cpu_target(&targets, Some("Intel(R) Core(TM) i7-1165G7"), Some("x86_64")), "intel11");
    assert_eq!(detect_cpu_target(&targets, Some("AMD Ryzen 7 5700U with Radeon"), Some("x86_64")), "amd5700u");
    assert_eq!(detect_cpu_target(&targets, Some("Intel Core Ultra 7 155H"), Some("x86_64")), "native");
    assert_eq!(detect_cpu_target(&targets, Some("Apple M3"), Some("arm64")), "");
}

#[test]
fn manifest_and_pagination_validation() {
    let manifest = fixture_manifest(json!([
        {"id": "sample-app", "version": "v0.0.4", "release": true, "install": "binary", "artifact": "{app}/sample-app"}
    ]));
    assert!(validate_manifest_shape(manifest.clone()).is_ok());

    let mut bad_ver = manifest.clone();
    bad_ver["components"][0]["version"] = json!("v0.0.01");
    assert!(validate_manifest_shape(bad_ver).is_err());

    let mut escaped = manifest.clone();
    escaped["tag_format"] = json!("{{component}}-{sequence}");
    assert!(validate_manifest_shape(escaped).is_err());

    let encoded = base64_encode(&serde_json::to_vec(&manifest).unwrap());
    let payload = serde_json::to_vec(&json!({"encoding": "base64", "content": format!("\n{encoded}")})).unwrap();
    assert_eq!(decode_github_manifest_response(&payload).unwrap(), manifest);

    assert_eq!(github_releases_url("owner/apps", 1).unwrap(), "https://api.github.com/repos/owner/apps/releases?per_page=100&page=1");
    assert_eq!(
        github_next_page_url("<https://api.github.com/repositories/12345/releases?page=2>; rel=\"next\"", Some("owner/apps")).unwrap(),
        Some("https://api.github.com/repositories/12345/releases?page=2".to_owned())
    );
    assert_eq!(github_next_page_url("<http://api.github.com/repos/owner/apps/releases?page=2>; rel=\"next\"", None).unwrap(), None);
    assert_eq!(github_next_page_url("<https://api.github.com/repositories/012/releases?page=2>; rel=\"next\"", None).unwrap(), None);
    assert!(github_next_page_url("<https://api.github.com/repos/other/apps/releases?page=2>; rel=\"next\"", Some("owner/apps")).is_err());

    let local_base = "http://127.0.0.1:4567";
    assert_eq!(
        github_next_page_url_with_base(
            &format!("<{local_base}/repos/owner/apps/releases?page=2>; rel=\"next\""),
            Some("owner/apps"),
            local_base,
        )
        .unwrap(),
        Some(format!("{local_base}/repos/owner/apps/releases?page=2"))
    );
    assert_eq!(
        github_next_page_url_with_base(
            "<http://127.0.0.1:9999/repos/owner/apps/releases?page=2>; rel=\"next\"",
            Some("owner/apps"),
            local_base,
        )
        .unwrap(),
        None
    );
    assert_eq!(
        github_next_page_url_with_base(
            "<https://api.github.com/repos/owner/apps/releases?page=2>; rel=\"next\"",
            Some("owner/apps"),
            local_base,
        )
        .unwrap(),
        None
    );
    assert_eq!(
        github_next_page_url_with_base(
            "<https://api.github.com/repos/owner/apps/releases?page=2>; rel=\"next\"",
            Some("owner/apps"),
            "https://api.github.com:443",
        )
        .unwrap(),
        Some("https://api.github.com/repos/owner/apps/releases?page=2".to_owned())
    );
}

#[test]
fn release_inventory_fallback_and_test_statuses() {
    let manifest = fixture_manifest(json!([
        {
            "id": "audio-editor",
            "version": "v0.0.4",
            "release": true,
            "install": "binary",
            "artifact": "{app}/audioeditor",
            "runtime_assets": [
                {"source": "audioeditor-mue.xml", "install": "mime/packages/audioeditor-mue.xml", "introduced_in": "v0.0.4"}
            ]
        }
    ]));
    let releases = serde_json::to_vec(&json!([
        {"tag_name": "audio-editor-v0.0.3", "draft": false, "assets": [{"name": "audio-editor-intel13-audioeditor"}]},
        {"tag_name": "audio-editor-v0.0.4", "draft": false, "assets": [{"name": "audio-editor-intel13-audioeditor"}]}
    ])).unwrap();
    let vers = decode_github_release_versions(&releases, &manifest).unwrap();
    assert_eq!(vers["audio-editor"]["intel13"], "v0.0.3");
    assert_eq!(decode_github_releases_response(&releases, &manifest).unwrap()["audio-editor"], BTreeSet::from(["intel13".to_owned()]));

    let assets = expected_release_assets(&manifest["components"][0], "intel13", Some("v0.0.4")).unwrap();
    assert!(assets.contains("audio-editor-intel13-runtime-mime-packages-audioeditor-mue.xml"));

    let run_url = "https://github.com/owner/apps/actions/runs/123";
    let marker = format!("<!-- commonui-ci-tests: {} -->", json!({
        "schema_version": 1, "component": "audio-editor", "version": "v0.0.4", "result": "failure", "url": run_url
    }));
    let status_payload = serde_json::to_vec(&json!([
        {"tag_name": "audio-editor-v0.0.4", "draft": false, "body": format!("Notes\n{marker}")}
    ])).unwrap();
    let statuses = decode_github_release_test_statuses(&status_payload, &manifest, "owner/apps").unwrap();
    assert_eq!(statuses["audio-editor"].result, "failure");
    assert_eq!(statuses["audio-editor"].url, run_url);

    let comp = &manifest["components"][0];
    assert!(pending_release_message(comp, Some("v0.0.3"), "intel13", true).unwrap().contains("Release build in progress"));
    assert_eq!(app_status(comp, None, "intel13", DEFAULT_REPO, None), "Not installed");
}

#[test]
fn release_inventory_skips_prereleases() {
    let manifest = fixture_manifest(json!([{
        "id": "app-a",
        "version": "v0.0.2",
        "release": true,
        "install": "binary",
        "artifact": "{app}/app-a"
    }]));
    let releases = serde_json::to_vec(&json!([
        {
            "tag_name": "app-a-v0.0.1",
            "draft": false,
            "assets": [{"name": "app-a-native-app-a"}]
        },
        {
            "tag_name": "app-a-v0.0.2",
            "draft": false,
            "prerelease": true,
            "assets": [{"name": "app-a-native-app-a"}]
        }
    ]))
    .unwrap();
    let versions = decode_github_release_versions(&releases, &manifest).unwrap();
    assert_eq!(versions["app-a"]["native"], "v0.0.1");

    // Asset digests and CI test status records from prerelease entries must be
    // ignored too, so a prerelease cannot masquerade as the shipped build.
    let prerelease_only = serde_json::to_vec(&json!([{
        "tag_name": "app-a-v0.0.2",
        "draft": false,
        "prerelease": true,
        "body": format!("<!-- commonui-ci-tests: {} -->", json!({
            "schema_version": 1,
            "component": "app-a",
            "version": "v0.0.2",
            "result": "success",
            "url": "https://github.com/owner/apps/actions/runs/456"
        })),
        "assets": [{
            "name": "app-a-native-app-a",
            "state": "uploaded",
            "digest": format!("sha256:{}", "c".repeat(64))
        }]
    }]))
    .unwrap();
    let prerelease_versions = BTreeMap::from([(
        "app-a".to_owned(),
        BTreeMap::from([("native".to_owned(), "v0.0.2".to_owned())]),
    )]);
    let digests = decode_github_release_asset_digests(
        &prerelease_only,
        &manifest,
        "native",
        &prerelease_versions,
    )
    .unwrap();
    assert!(digests.is_empty());
    let statuses = decode_github_release_test_statuses(&prerelease_only, &manifest, "owner/apps").unwrap();
    assert!(statuses.is_empty());
}

#[test]
fn release_workflow_run_and_job_decoders() {
    let runs = serde_json::to_vec(&json!({
        "workflow_runs": [
            {"id": 222, "event": "push", "head_branch": "main", "status": "completed", "conclusion": "failure",
             "html_url": "https://github.com/owner/apps/actions/runs/222", "head_sha": "a".repeat(40)},
            {"id": 123, "event": "push", "head_branch": "main", "status": "in_progress", "conclusion": null,
             "html_url": "https://github.com/owner/apps/actions/runs/123", "head_sha": "b".repeat(40)}
        ]
    })).unwrap();
    let latest = decode_latest_release_run(&runs, "owner/apps").unwrap().unwrap();
    assert_eq!(latest.id, 222);
    assert_eq!(release_run_failure_message(Some(&latest)).as_deref(), Some("Latest release workflow run failed"));
    assert_eq!(decode_active_release_run_ids(&runs).unwrap(), vec![123]);

    let jobs = serde_json::to_vec(&json!({
        "jobs": [
            {"name": "Publish mytoolbox@v0.0.9", "status": "in_progress"},
            {"name": "Publish musicplayer@v0.0.8", "status": "in_progress"}
        ]
    })).unwrap();
    let pending = BTreeMap::from([("mytoolbox".to_owned(), "v0.0.9".to_owned()), ("musicplayer".to_owned(), "v0.0.9".to_owned())]);
    assert_eq!(decode_active_release_job_versions(&jobs, &pending).unwrap().len(), 1);
}

#[test]
fn systemd_dropins_and_reconcile_and_autostart_and_notify_argv() {
    let tmp = TempDir::new("systemd");
    let private_dir = tmp.0.join("private \"repo\"/100% data");
    let sync_dir = tmp.0.join("sync repo");
    let userscripts = tmp.0.join("data/watchers/userscripts");
    let changed = write_user_service_dropins(
        &tmp.0.join("config"),
        &private_dir.to_string_lossy(),
        &sync_dir.to_string_lossy(),
        Some(&userscripts),
    ).unwrap();
    assert_eq!(changed.len(), 3);
    assert!(changed.iter().all(|p| p.file_name().and_then(|n| n.to_str()) == Some(SERVICE_DROPIN_NAME)));
    assert!(changed.iter().all(|p| fs::metadata(p).unwrap().permissions().mode() & 0o777 == 0o600));
    assert!(write_user_service_dropins(&tmp.0.join("config"), &private_dir.to_string_lossy(), &sync_dir.to_string_lossy(), Some(&userscripts)).unwrap().is_empty());

    let mut restarted = Vec::new();
    let manifest = json!({
        "components": [
            {"id": "watchlistd", "install_requires": []},
            {"id": "mymedia", "install_requires": ["watchlistd"]}
        ]
    });
    let msg = restart_services_for_installs_with(
        &["mymedia".to_owned(), "watchlistd".to_owned()],
        &manifest,
        Some("/usr/bin/systemctl"),
        |_ctl, args| {
            if args.contains(&"restart") {
                restarted.push(args.last().unwrap().to_string());
            }
            let code = if args.contains(&"is-active") && args.last() == Some(&"watchlistd.service") { 0 } else if args.contains(&"is-active") { 3 } else { 0 };
            CmdOutput { code, stdout: String::new(), stderr: String::new() }
        },
    ).unwrap();
    assert!(msg.contains("watchlistd.service"));
    assert_eq!(restarted, vec!["watchlistd.service"]);

    let rec = reconcile_user_services_with(
        &tmp.0.join("config2"),
        &tmp.0.join("priv").to_string_lossy(),
        &tmp.0.join("sync").to_string_lossy(),
        None,
        Some("/usr/bin/systemctl"),
        |_ctl, _args| CmdOutput { code: 0, stdout: "active\n".to_owned(), stderr: String::new() },
    ).unwrap();
    assert!(rec.contains("restarted: watchlistd.service"));

    let unavailable = reconcile_user_services_with(
        &tmp.0.join("config3"),
        &tmp.0.join("priv").to_string_lossy(),
        &tmp.0.join("sync").to_string_lossy(),
        None,
        Some(""),
        |_ctl, _args| unreachable!(),
    ).unwrap();
    assert!(unavailable.contains("systemctl unavailable"));

    let reload_fail = reconcile_user_services_with(
        &tmp.0.join("config4"),
        &tmp.0.join("priv").to_string_lossy(),
        &tmp.0.join("sync").to_string_lossy(),
        None,
        Some("/usr/bin/systemctl"),
        |_ctl, _args| CmdOutput { code: 1, stdout: String::new(), stderr: "err".to_owned() },
    ).unwrap();
    assert!(reload_fail.contains("reload failed"));

    let mut recover_calls = Vec::new();
    let mut recover_failed = true;
    let recovered = restart_services_for_installs_with(
        &["watchlistd".to_owned()],
        &manifest,
        Some("/usr/bin/systemctl"),
        |_ctl, args| {
            recover_calls.push(args.join(" "));
            if args.contains(&"restart") {
                recover_failed = false;
                CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
            } else if args.contains(&"is-active") && recover_failed {
                CmdOutput { code: 3, stdout: "failed\n".to_owned(), stderr: String::new() }
            } else {
                CmdOutput { code: 0, stdout: "active\n".to_owned(), stderr: String::new() }
            }
        },
    ).unwrap();
    assert!(recovered.contains("Restarted: watchlistd.service."), "{recovered}");
    assert!(!recovered.contains("Could not restart"), "{recovered}");
    assert!(recover_calls.iter().any(|c| c.contains("reset-failed watchlistd.service")));

    let none_active = restart_services_for_installs_with(
        &["watchlistd".to_owned()],
        &manifest,
        Some("/usr/bin/systemctl"),
        |_ctl, args| {
            let code = if args.contains(&"is-active") { 3 } else { 0 };
            CmdOutput { code, stdout: "inactive\n".to_owned(), stderr: String::new() }
        },
    ).unwrap();
    assert!(none_active.contains("no affected service was active"));

    let autostart = login_update_autostart_path(&tmp.0.join("cfg"));
    write_login_update_autostart(&autostart, &["/usr/bin/commonui-installer".to_owned(), "check-updates".to_owned()]).unwrap();
    assert!(fs::read_to_string(&autostart).unwrap().contains("OnlyShowIn=KDE;"));
    assert!(remove_login_update_autostart(&autostart));

    let foreign = login_update_autostart_path(&tmp.0.join("other-cfg"));
    fs::create_dir_all(foreign.parent().unwrap()).unwrap();
    fs::write(&foreign, "[Desktop Entry]\nExec=/bin/true\n").unwrap();
    assert!(write_login_update_autostart(&foreign, &["/bin/x".to_owned()]).is_err());
    assert!(!remove_login_update_autostart(&foreign));

    let with_action = notify_send_argv("/usr/bin/notify-send", "msg", true);
    assert!(with_action.contains(&"-A".to_owned()) && with_action.contains(&"--wait".to_owned()));
    let plain = notify_send_argv("/usr/bin/notify-send", "msg", false);
    assert!(!plain.contains(&"-A".to_owned()));

    assert_eq!(
        PLASMASHELL_RESTART_BODY,
        "Click to restart Plasma Shell and update widgets"
    );
    let icon_dir = tmp.0.join("tray-icons");
    let (theme_path, icon_name) = ensure_installer_tray_icon(&icon_dir).unwrap();
    assert_eq!(theme_path, icon_dir.to_string_lossy().as_ref());
    assert_eq!(icon_name, INSTALLER_ICON_NAME);
    let icon_path = icon_dir.join(format!("{INSTALLER_ICON_NAME}.svg"));
    assert_eq!(fs::read(&icon_path).unwrap(), INSTALLER_ICON_SVG);
    assert_eq!(fs::metadata(&icon_path).unwrap().permissions().mode() & 0o777, 0o644);
    assert_eq!(ensure_installer_tray_icon(&icon_dir).unwrap(), (theme_path, icon_name));
    let symlink_target = tmp.0.join("outside.svg");
    fs::write(&symlink_target, b"keep").unwrap();
    fs::remove_file(&icon_path).unwrap();
    std::os::unix::fs::symlink(&symlink_target, &icon_path).unwrap();
    assert!(ensure_installer_tray_icon(&icon_dir).is_err());
    assert_eq!(fs::read(&symlink_target).unwrap(), b"keep");
}

#[test]
fn systemd_failed_service_self_heal_restarts_only_failed_units() {
    let mut calls = Vec::new();
    let mut failed_units = vec!["watchers.service".to_owned()];
    let mut restarted = Vec::new();
    let message = repair_failed_user_services_with(Some("/usr/bin/systemctl"), |_ctl, args| {
        calls.push(args.join(" "));
        if args.contains(&"is-active") {
            let unit = args.last().copied().unwrap_or("");
            return match unit {
                "watchlistd.service" | "mytoolbox.service" => CmdOutput {
                    code: 0,
                    stdout: "active\n".to_owned(),
                    stderr: String::new(),
                },
                "watchers.service" if failed_units.iter().any(|u| u == unit) => CmdOutput {
                    code: 3,
                    stdout: "failed\n".to_owned(),
                    stderr: String::new(),
                },
                "watchers.service" => CmdOutput {
                    code: 0,
                    stdout: "active\n".to_owned(),
                    stderr: String::new(),
                },
                _ => CmdOutput {
                    code: 4,
                    stdout: "inactive\n".to_owned(),
                    stderr: String::new(),
                },
            };
        }
        if args.contains(&"reset-failed") {
            return CmdOutput { code: 0, stdout: String::new(), stderr: String::new() };
        }
        if args.contains(&"restart") {
            let unit = args.last().copied().unwrap_or("");
            restarted.push(unit.to_owned());
            failed_units.retain(|u| u != unit);
            return CmdOutput { code: 0, stdout: String::new(), stderr: String::new() };
        }
        CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
    })
    .unwrap();
    assert_eq!(message, "Restarted failed service(s): watchers.service.");
    assert_eq!(restarted, vec!["watchers.service"]);
    assert!(calls.iter().any(|call| call.contains("reset-failed watchers.service")));
    assert!(calls.iter().any(|call| call.contains("restart watchers.service")));
    assert!(!calls.iter().any(|call| call.contains("restart watchlistd.service")));
    assert!(!calls.iter().any(|call| call.contains("restart mytoolbox.service")));

    let healthy = repair_failed_user_services_with(Some("/usr/bin/systemctl"), |_ctl, args| {
        let inactive = args.contains(&"is-active") && args.last() == Some(&"mytoolbox.service");
        CmdOutput {
            code: if inactive { 3 } else { 0 },
            stdout: if inactive { "inactive\n".to_owned() } else { "active\n".to_owned() },
            stderr: String::new(),
        }
    })
    .unwrap();
    assert_eq!(healthy, "");

    let still_failed = repair_failed_user_services_with(Some("/usr/bin/systemctl"), |_ctl, args| {
        if args.contains(&"is-active") {
            CmdOutput { code: 3, stdout: "failed\n".to_owned(), stderr: String::new() }
        } else {
            CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
        }
    })
    .unwrap();
    assert!(still_failed.contains("Could not restart failed service(s)"), "{still_failed}");

    let unavailable = repair_failed_user_services_with(Some(""), |_ctl, _args| unreachable!()).unwrap();
    assert_eq!(unavailable, "");
}

#[test]
fn systemd_restart_waits_for_activation_and_reports_only_final_failures() {
    let manifest = json!({
        "components": [{
            "id": "watchlistd",
            "install_requires": []
        }]
    });
    const { assert!(SYSTEMCTL_RESTART_TIMEOUT_SECS >= 480); }

    // A transitioning unit is already being restarted; do not issue another
    // restart or turn the in-progress state into a warning.
    for state in ["activating", "deactivating", "reloading"] {
        let result = CmdOutput {
            code: 3,
            stdout: format!("{state}\n"),
            stderr: String::new(),
        };
        assert_eq!(service_needs_restart(&result), (false, false, false), "{state}");
    }
    let mut restarted_while_active = false;
    let in_progress = restart_services_for_installs_with(
        &["watchlistd".to_owned()],
        &manifest,
        Some("/usr/bin/systemctl"),
        |_ctl, args| {
            if args.contains(&"restart") {
                restarted_while_active = true;
            }
            let code = if args.contains(&"is-active") { 3 } else { 0 };
            CmdOutput {
                code,
                stdout: "activating\n".to_owned(),
                stderr: String::new(),
            }
        },
    ).unwrap();
    assert!(!restarted_while_active);
    assert!(!in_progress.contains("Could not restart"), "{in_progress}");

    // The restart client timed out after 30s while systemd was still
    // activating mytoolbox.service. Wait for the transition to finish and
    // report it as successful instead of warning.
    let mut restart_calls = 0;
    let mut post_restart_polls = 0;
    let waited = restart_services_for_installs_with(
        &["watchlistd".to_owned()],
        &manifest,
        Some("/usr/bin/systemctl"),
        |_ctl, args| {
            if args.contains(&"restart") {
                restart_calls += 1;
                return CmdOutput {
                    code: 124,
                    stdout: String::new(),
                    stderr: "timed out after 30s".to_owned(),
                };
            }
            if args.contains(&"is-active") {
                if restart_calls == 0 {
                    return CmdOutput {
                        code: 0,
                        stdout: "active\n".to_owned(),
                        stderr: String::new(),
                    };
                }
                post_restart_polls += 1;
                if post_restart_polls == 1 {
                    return CmdOutput {
                        code: 3,
                        stdout: "activating\n".to_owned(),
                        stderr: String::new(),
                    };
                }
                return CmdOutput {
                    code: 0,
                    stdout: "active\n".to_owned(),
                    stderr: String::new(),
                };
            }
            CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
        },
    ).unwrap();
    assert_eq!(restart_calls, 1);
    assert!(post_restart_polls >= 2);
    assert!(waited.contains("Restarted: watchlistd.service."), "{waited}");
    assert!(!waited.contains("Could not restart"), "{waited}");

    // Once activation finishes in the failed state, that is a real error.
    let mut restart_started = false;
    let failed = restart_services_for_installs_with(
        &["watchlistd".to_owned()],
        &manifest,
        Some("/usr/bin/systemctl"),
        |_ctl, args| {
            if args.contains(&"restart") {
                restart_started = true;
                return CmdOutput { code: 124, stdout: String::new(), stderr: "timed out after 30s".to_owned() };
            }
            if args.contains(&"is-active") {
                if !restart_started {
                    return CmdOutput { code: 0, stdout: "active\n".to_owned(), stderr: String::new() };
                }
                return CmdOutput { code: 3, stdout: "failed\n".to_owned(), stderr: String::new() };
            }
            CmdOutput { code: 0, stdout: String::new(), stderr: String::new() }
        },
    ).unwrap();
    assert!(failed.contains("Could not restart: watchlistd.service."), "{failed}");
}
