use commonui_installer::config::DEFAULT_REPO;
use commonui_installer::daemon::{OutdatedInstalledQuery, outdated_installed_ids, sync_all_ids};
use commonui_installer::default_apps_root_with;
use commonui_installer::manifest::{DevBuildInfo, InstalledEntry};
use serde_json::json;
use std::collections::BTreeMap;
use std::fs;
use std::os::unix::fs::PermissionsExt;
use std::path::PathBuf;
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, Instant};

static SEQ: AtomicU64 = AtomicU64::new(0);
struct TempDir(PathBuf);
impl TempDir {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!("commonui-cli-test-{name}-{}-{}", std::process::id(), SEQ.fetch_add(1, Ordering::Relaxed)));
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

#[test]
fn auto_update_selection_skips_dev_builds_other_repos_uninstalled_and_backed_off_apps() {
    let manifest = json!({
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {"native": {}, "intel13": {}},
        "components": [
            {"id": "outdated-app", "version": "v0.0.5", "release": true, "install": "binary"},
            {"id": "current-app", "version": "v0.0.2", "release": true, "install": "binary"},
            {"id": "new-app", "version": "v0.0.1", "release": true, "install": "binary"},
            {"id": "dev-app", "version": "v0.0.5", "release": true, "install": "binary"},
            {"id": "fork-app", "version": "v0.0.5", "release": true, "install": "binary"},
            {"id": "backed-off", "version": "v0.0.5", "release": true, "install": "binary"},
            {"id": "newer-app", "version": "v0.0.5", "release": true, "install": "binary"}
        ]
    });
    let installed = BTreeMap::from([
        ("outdated-app".to_owned(), InstalledEntry { version: "v0.0.4".to_owned(), cpu: "intel13".to_owned(), repo: DEFAULT_REPO.to_owned() }),
        ("current-app".to_owned(), InstalledEntry { version: "v0.0.2".to_owned(), cpu: "intel13".to_owned(), repo: DEFAULT_REPO.to_owned() }),
        ("dev-app".to_owned(), InstalledEntry { version: "v0.0.1".to_owned(), cpu: "intel13".to_owned(), repo: DEFAULT_REPO.to_owned() }),
        ("fork-app".to_owned(), InstalledEntry { version: "v0.0.1".to_owned(), cpu: "intel13".to_owned(), repo: "fork/dotfiles".to_owned() }),
        ("backed-off".to_owned(), InstalledEntry { version: "v0.0.4".to_owned(), cpu: "intel13".to_owned(), repo: DEFAULT_REPO.to_owned() }),
        ("newer-app".to_owned(), InstalledEntry { version: "v0.0.9".to_owned(), cpu: "intel13".to_owned(), repo: DEFAULT_REPO.to_owned() }),
    ]);
    let devs = BTreeMap::from([(
        "dev-app".to_owned(),
        DevBuildInfo { commit: "a".repeat(40), branch: "main".to_owned(), dirty: true },
    )]);
    let avail = BTreeMap::from([
        ("outdated-app".to_owned(), BTreeMap::from([("intel13".to_owned(), "v0.0.5".to_owned())])),
        ("current-app".to_owned(), BTreeMap::from([("intel13".to_owned(), "v0.0.2".to_owned())])),
        ("new-app".to_owned(), BTreeMap::from([("intel13".to_owned(), "v0.0.1".to_owned())])),
        ("dev-app".to_owned(), BTreeMap::from([("intel13".to_owned(), "v0.0.5".to_owned())])),
        ("fork-app".to_owned(), BTreeMap::from([("intel13".to_owned(), "v0.0.5".to_owned())])),
        ("backed-off".to_owned(), BTreeMap::from([("intel13".to_owned(), "v0.0.5".to_owned())])),
        ("newer-app".to_owned(), BTreeMap::from([("intel13".to_owned(), "v0.0.5".to_owned())])),
    ]);
    let now = Instant::now();
    let backoff = BTreeMap::from([(("backed-off".to_owned(), "v0.0.5".to_owned()), now + Duration::from_secs(600))]);

    assert_eq!(
        outdated_installed_ids(OutdatedInstalledQuery {
            manifest: &manifest,
            installed: &installed,
            dev_builds: &devs,
            available_versions: &avail,
            selected_cpu: "intel13",
            repo: DEFAULT_REPO,
            failed_backoff: &backoff,
            now,
        }),
        vec!["outdated-app"]
    );
    // After cooldown expires, backed-off app becomes eligible again.
    assert_eq!(
        outdated_installed_ids(OutdatedInstalledQuery {
            manifest: &manifest,
            installed: &installed,
            dev_builds: &devs,
            available_versions: &avail,
            selected_cpu: "intel13",
            repo: DEFAULT_REPO,
            failed_backoff: &backoff,
            now: now + Duration::from_secs(601),
        }),
        vec!["backed-off", "outdated-app"]
    );
    // sync all includes missing new-app and outdated apps, still skipping dev-app & current-app.
    assert_eq!(
        sync_all_ids(&manifest, &installed, &devs, &avail, "intel13", DEFAULT_REPO),
        vec!["backed-off", "fork-app", "new-app", "newer-app", "outdated-app"]
    );
}

#[test]
fn cli_alerts_when_daemon_is_not_running() {
    let tmp = TempDir::new("nodaemon");
    let data = tmp.0.join("data");
    let exe = env!("CARGO_BIN_EXE_commonui-installer");

    for args in [
        vec!["status"],
        vec!["sync", "all"],
        vec!["sync", "outdated"],
        vec!["sync", "mymedia"],
        vec!["update"],
        vec!["refresh"],
        vec!["stop"],
    ] {
        let out = Command::new(exe)
            .args(&args)
            .args(["--data-home", &data.to_string_lossy(), "--repo", "isolated/repo"])
            .output()
            .unwrap();
        assert!(!out.status.success(), "expected failure for {args:?}");
        assert!(String::from_utf8_lossy(&out.stderr).contains("daemon is not running"), "{args:?}: {}", String::from_utf8_lossy(&out.stderr));
    }
}

#[test]
fn daemon_ipc_lifecycle_validates_sync_targets_and_cleans_up_without_notify_send() {
    let tmp = TempDir::new("daemon");
    let apps = tmp.0.join("apps");
    let data = tmp.0.join("data");
    let bin = tmp.0.join("bin");
    let fake_bin = tmp.0.join("fake-bin");
    let notify_marker = tmp.0.join("notify-called");
    for d in [&apps, &data, &bin, &fake_bin] {
        fs::create_dir_all(d).unwrap();
    }
    fs::write(
        apps.join("release-components.json"),
        json!({
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}, "intel13": {}},
            "components": [
                {"id": "sample-app", "version": "v0.0.1", "release": true, "install": "binary", "path": "sample-app", "artifact": "sample-app"}
            ]
        })
        .to_string(),
    )
    .unwrap();
    let notify = fake_bin.join("notify-send");
    fs::write(&notify, format!("#!/bin/sh\necho called > {}\n", notify_marker.display())).unwrap();
    fs::set_permissions(&notify, fs::Permissions::from_mode(0o755)).unwrap();

    let exe = env!("CARGO_BIN_EXE_commonui-installer");
    let path_env = format!("{}:{}", fake_bin.display(), std::env::var("PATH").unwrap_or_default());
    let mut daemon = Command::new(exe)
        .args([
            "daemon",
            "--apps-root", &apps.to_string_lossy(),
            "--data-home", &data.to_string_lossy(),
            "--install-dir", &bin.to_string_lossy(),
            "--repo", "isolated/repo",
            "--skip-release-check",
        ])
        .env("PATH", &path_env)
        .spawn()
        .unwrap();

    let mut ready = false;
    for _ in 0..80 {
        if let Ok(Some(status)) = daemon.try_wait() {
            panic!("daemon exited prematurely with {status}");
        }
        let st = Command::new(exe)
            .args(["status", "--data-home", &data.to_string_lossy(), "--repo", "isolated/repo"])
            .output()
            .unwrap();
        if st.status.success() {
            let stdout = String::from_utf8_lossy(&st.stdout);
            assert!(stdout.contains("\"ok\":true") && stdout.contains("\"busy\":false"));
            ready = true;
            break;
        }
        std::thread::sleep(Duration::from_millis(25));
    }
    assert!(ready, "daemon did not come up");

    let list_apps = Command::new(exe)
        .args(["list-apps", "--apps-root", &apps.to_string_lossy(), "--data-home", &data.to_string_lossy()])
        .output()
        .unwrap();
    assert!(list_apps.status.success());
    assert_eq!(String::from_utf8_lossy(&list_apps.stdout).trim(), "sample-app");

    let bad_sync = Command::new(exe)
        .args(["sync", "nonexistent", "--data-home", &data.to_string_lossy(), "--repo", "isolated/repo"])
        .output()
        .unwrap();
    assert!(!bad_sync.status.success());
    assert!(String::from_utf8_lossy(&bad_sync.stderr).contains("unknown installable app"));

    let updates = Command::new(exe)
        .args(["updates", "--json", "--data-home", &data.to_string_lossy(), "--repo", "isolated/repo"])
        .output()
        .unwrap();
    assert!(!updates.status.success());
    assert!(String::from_utf8_lossy(&updates.stderr).contains("skip-release-check"));

    let refresh = Command::new(exe)
        .args(["refresh", "--data-home", &data.to_string_lossy(), "--repo", "isolated/repo"])
        .output()
        .unwrap();
    assert!(refresh.status.success());

    let stop = Command::new(exe)
        .args(["stop", "--data-home", &data.to_string_lossy(), "--repo", "isolated/repo"])
        .output()
        .unwrap();
    assert!(stop.status.success());
    let exit_status = daemon.wait().unwrap();
    assert!(exit_status.success());
    assert!(!notify_marker.exists(), "daemon must never call notify-send");
    assert!(
        fs::read_dir(data.join("commonui-apps-launcher"))
            .unwrap()
            .flatten()
            .all(|e| e.path().extension().and_then(|s| s.to_str()) != Some("sock")),
        "daemon socket was not removed on stop"
    );
}

#[test]
fn bash_completion_parses_and_completes_commands_and_apps() {
    let tmp = TempDir::new("comp");
    let apps = tmp.0.join("apps");
    let bin = tmp.0.join("bin");
    fs::create_dir_all(&apps).unwrap();
    fs::create_dir_all(&bin).unwrap();
    fs::write(
        apps.join("release-components.json"),
        json!({
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}},
            "components": [
                {"id": "musicplayer", "version": "v0.0.1", "release": true, "install": "binary"},
                {"id": "mymedia", "version": "v0.0.1", "release": true, "install": "binary"}
            ]
        })
        .to_string(),
    )
    .unwrap();
    let exe = env!("CARGO_BIN_EXE_commonui-installer");
    std::os::unix::fs::symlink(exe, bin.join("commonui-installer")).unwrap();

    let comp = Command::new(exe).args(["completion", "bash"]).output().unwrap();
    assert!(comp.status.success());
    let script = String::from_utf8(comp.stdout).unwrap();
    let comp_file = tmp.0.join("commonui-installer.bash");
    fs::write(&comp_file, &script).unwrap();

    let syntax = Command::new("bash").args(["-n", &comp_file.to_string_lossy()]).output().unwrap();
    assert!(syntax.status.success(), "{}", String::from_utf8_lossy(&syntax.stderr));

    let path_env = format!("{}:{}", bin.display(), std::env::var("PATH").unwrap_or_default());
    let probe = Command::new("bash")
        .args([
            "-c",
            &format!(
                "source '{}'; COMP_WORDS=(commonui-installer sync --apps-root '{}' ''); COMP_CWORD=4; _commonui_installer_complete; printf '%s\n' \"${{COMPREPLY[@]}}\"",
                comp_file.display(),
                apps.display()
            ),
        ])
        .current_dir(&tmp.0)
        .env("PATH", &path_env)
        .output()
        .unwrap();
    assert!(probe.status.success());
    let out = String::from_utf8_lossy(&probe.stdout);
    assert!(out.contains("all") && out.contains("outdated") && out.contains("musicplayer") && out.contains("mymedia"), "{out}");
    assert!(script.contains("--github-api-base"));
    assert!(script.contains("set-login-check") && script.contains("check-updates") && script.contains("updates") && script.contains("refresh") && script.contains("reinstall-all"));

    let probe_with_base = Command::new("bash")
        .args([
            "-c",
            &format!(
                "source '{}'; COMP_WORDS=(commonui-installer --github-api-base http://127.0.0.1:1234 sync --apps-root '{}' ''); COMP_CWORD=6; _commonui_installer_complete; printf '%s\\n' \"${{COMPREPLY[@]}}\"",
                comp_file.display(),
                apps.display()
            ),
        ])
        .current_dir(&tmp.0)
        .env("PATH", &path_env)
        .output()
        .unwrap();
    assert!(probe_with_base.status.success());
    let out_with_base = String::from_utf8_lossy(&probe_with_base.stdout);
    assert!(
        out_with_base.contains("musicplayer") && out_with_base.contains("mymedia"),
        "{out_with_base}"
    );
}

#[test]
fn cli_save_paths_set_login_check_logs_and_version_flag() {
    let tmp = TempDir::new("cli-opts");
    let data = tmp.0.join("data");
    let priv1 = tmp.0.join("private1");
    let priv2 = tmp.0.join("private2");
    let sync = tmp.0.join("sync");
    let notes = tmp.0.join("notes");
    let exe = env!("CARGO_BIN_EXE_commonui-installer");

    let first = Command::new(exe)
        .args([
            "save-paths",
            "--data-home", &data.to_string_lossy(),
            "--private", &priv1.to_string_lossy(),
            "--sync", &sync.to_string_lossy(),
            "--zettelkasten", &notes.to_string_lossy(),
        ])
        .output()
        .unwrap();
    assert!(first.status.success(), "{}", String::from_utf8_lossy(&first.stderr));

    let partial = Command::new(exe)
        .args([
            "save-paths",
            "--data-home", &data.to_string_lossy(),
            &format!("--private={}", priv2.display()),
        ])
        .output()
        .unwrap();
    assert!(partial.status.success(), "{}", String::from_utf8_lossy(&partial.stderr));
    let cfg_path = commonui_installer::config::config_path(&data);
    let saved: serde_json::Value = serde_json::from_str(&fs::read_to_string(&cfg_path).unwrap()).unwrap();
    assert_eq!(saved["DOTFILES_PRIVATE_REPO"], priv2.to_string_lossy().as_ref());
    assert_eq!(saved["DOTFILES_SYNC_REPO"], sync.to_string_lossy().as_ref());
    assert_eq!(saved["ZETTELKASTEN_DIR"], notes.to_string_lossy().as_ref());

    let on = Command::new(exe)
        .args(["set-login-check", "on", "--data-home", &data.to_string_lossy()])
        .output()
        .unwrap();
    assert!(on.status.success(), "{}", String::from_utf8_lossy(&on.stderr));
    let autostart = data.join("isolated-config-home/autostart/commonui-installer-update-check.desktop");
    assert!(autostart.is_file());
    let on_with_base = Command::new(exe)
        .args([
            "set-login-check",
            "on",
            "--data-home",
            &data.to_string_lossy(),
            "--github-api-base",
            "http://127.0.0.1:1234",
        ])
        .output()
        .unwrap();
    assert!(
        on_with_base.status.success(),
        "{}",
        String::from_utf8_lossy(&on_with_base.stderr)
    );
    let autostart_text = fs::read_to_string(&autostart).unwrap();
    assert!(autostart_text.contains("--github-api-base"), "{autostart_text}");
    assert!(autostart_text.contains("http://127.0.0.1:1234"), "{autostart_text}");
    let off = Command::new(exe)
        .args(["set-login-check", "off", "--data-home", &data.to_string_lossy()])
        .output()
        .unwrap();
    assert!(off.status.success(), "{}", String::from_utf8_lossy(&off.stderr));
    assert!(!autostart.exists());

    let logs_ok = Command::new(exe)
        .args(["logs", "--data-home", &data.to_string_lossy(), "--hours=24"])
        .output()
        .unwrap();
    assert!(logs_ok.status.success());
    for bad in ["abc", "-1"] {
        let logs_bad = Command::new(exe)
            .args(["logs", "--data-home", &data.to_string_lossy(), &format!("--hours={bad}")])
            .output()
            .unwrap();
        assert_eq!(logs_bad.status.code(), Some(2));
    }

    let version_dir = tmp.0.join("version");
    let not_hijacked = Command::new(exe)
        .args([
            "--install-dir", &version_dir.to_string_lossy(),
            "--data-home", &data.to_string_lossy(),
            "--repo", "isolated/repo",
            "status",
        ])
        .output()
        .unwrap();
    assert!(!not_hijacked.status.success());
    assert!(String::from_utf8_lossy(&not_hijacked.stderr).contains("daemon is not running"));

    let unknown_flag = Command::new(exe)
        .args(["status", "--bogus-flag", "--data-home", &data.to_string_lossy()])
        .output()
        .unwrap();
    assert_eq!(unknown_flag.status.code(), Some(2));
    assert!(String::from_utf8_lossy(&unknown_flag.stderr).contains("unknown option"));

    fs::create_dir_all(&priv2).unwrap();
    let manifest = tmp.0.join("manifest.json");
    fs::write(
        &manifest,
        json!({
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}},
            "components": [
                {
                    "id": "watchlistd",
                    "version": "v0.0.1",
                    "release": true,
                    "install": "binary",
                    "artifact": "watchlistd",
                    "env_requirements": [
                        {"name": "OMDB_API_KEY", "feature": "lookups", "required": false},
                        {"name": "DOTFILES_PRIVATE_REPO", "feature": "repo", "source": "installer"}
                    ]
                }
            ]
        })
        .to_string(),
    )
    .unwrap();
    let env_cmd = Command::new(exe)
        .args([
            "add-missing-env",
            "--data-home", &data.to_string_lossy(),
            "--manifest", &manifest.to_string_lossy(),
        ])
        .output()
        .unwrap();
    assert!(env_cmd.status.success(), "{}", String::from_utf8_lossy(&env_cmd.stderr));
    let env_path = priv2.join(".env");
    assert_eq!(fs::read_to_string(&env_path).unwrap(), "OMDB_API_KEY=\n");
    assert_eq!(fs::metadata(&env_path).unwrap().permissions().mode() & 0o777, 0o600);
}

#[test]
fn default_apps_root_finds_user_local_share_payload() {
    let tmp = TempDir::new("apps-root");
    let data = tmp.0.join("data");
    let payload = data.join("commonui-installer");
    fs::create_dir_all(&payload).unwrap();
    fs::write(payload.join("release-components.json"), "{}").unwrap();
    let resolved = default_apps_root_with(Some(&data), Some(&tmp.0.join("bin/commonui-installer")), Some(&tmp.0)).unwrap();
    assert_eq!(resolved, payload);
}
