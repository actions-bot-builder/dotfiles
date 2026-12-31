//! End-to-end installer lifecycle: build a release payload from a synthetic
//! repository checkout, bootstrap the installer through a mocked GitHub release
//! API, install synthetic app releases through the daemon, then damage every
//! managed artifact and verify the daemon repairs it.

use commonui_installer::github::GitHubClient;
use commonui_installer::self_update::{
    DEFAULT_ASSET_NAME, DEFAULT_PAYLOAD_ASSET_NAME, install_self_with_api_root,
    installed_payload_issue,
};
use commonui_installer::{BUILD_VERSION, sha256_hex};
use serde_json::{Value, json};
use std::collections::BTreeMap;
use std::fs;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::os::unix::fs::{PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Output, Stdio};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const REPO: &str = "owner/apps";
const REVISION: &str = "0123456789abcdef0123456789abcdef01234567";
const LEGACY_AUTOSTART_FLAG: &str = "--check-updates-after-login";

fn temp_dir(label: &str) -> PathBuf {
    static COUNTER: AtomicUsize = AtomicUsize::new(0);
    let id = COUNTER.fetch_add(1, Ordering::SeqCst);
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let path = std::env::temp_dir().join(format!(
        "cui-ci-{label}-{}-{nanos}-{id}",
        std::process::id()
    ));
    fs::create_dir_all(&path).unwrap();
    path
}

struct TempTree(PathBuf);

impl Drop for TempTree {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

struct DaemonGuard {
    child: Child,
}

impl Drop for DaemonGuard {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

fn write_file(path: &Path, contents: impl AsRef<[u8]>) -> PathBuf {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent).unwrap();
    }
    fs::write(path, contents).unwrap();
    path.to_path_buf()
}

fn write_mode(path: &Path, contents: impl AsRef<[u8]>, mode: u32) -> PathBuf {
    let path = write_file(path, contents);
    fs::set_permissions(&path, fs::Permissions::from_mode(mode)).unwrap();
    path
}

fn file_mode(path: &Path) -> u32 {
    fs::symlink_metadata(path).unwrap().permissions().mode() & 0o777
}

fn repo_root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR"))
        .parent()
        .expect("repository root")
        .to_path_buf()
}

fn copy_repo_file(root: &Path, relative: &str) {
    let source = repo_root().join(relative);
    let target = root.join(relative);
    fs::create_dir_all(target.parent().unwrap()).unwrap();
    fs::copy(&source, &target)
        .unwrap_or_else(|e| panic!("copy {}: {e}", source.display()));
}

fn create_zip(path: &Path, entries: &[(&str, &str)]) {
    let spec = TempTree(temp_dir("zip-spec"));
    let spec_path = spec.0.join("entries.json");
    let payload: Vec<Value> = entries
        .iter()
        .map(|(name, body)| json!([name, body]))
        .collect();
    fs::write(&spec_path, Value::Array(payload).to_string()).unwrap();
    let script = r#"
import json, sys, zipfile
with open(sys.argv[2], encoding="utf-8") as handle:
    entries = json.load(handle)
with zipfile.ZipFile(sys.argv[1], "w") as archive:
    for name, body in entries:
        info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16
        archive.writestr(info, body)
"#;
    let out = Command::new("python3")
        .args(["-c", script])
        .arg(path)
        .arg(&spec_path)
        .output()
        .expect("run python3 to build synthetic zip");
    assert!(
        out.status.success(),
        "zip creation failed: {}\n{}",
        String::from_utf8_lossy(&out.stdout),
        String::from_utf8_lossy(&out.stderr)
    );
}

fn write_release_asset(root: &Path, tag: &str, name: &str, bytes: &[u8]) {
    write_file(&root.join(tag).join(name), bytes);
}

fn build_synthetic_repo(root: &Path) {
    for relative in [
        "scripts/app_release.py",
        "scripts/app_build.py",
        "scripts/setup_symlinks.py",
        "scripts/dotfiles_sync_gate.py",
        "scripts/plasma_crash_guard.py",
        "installer-rs/systemd/commonui-installer.service",
    ] {
        copy_repo_file(root, relative);
    }
    // The daemon/setup_symlinks probe the installed CommonUI SDK before
    // touching plasma widgets. Stand in a successful probe so the test does
    // not depend on host Qt/PySide/pacman packages.
    write_mode(
        &root.join("scripts/check_commonui_sdk.py"),
        "#!/usr/bin/env python3\nimport sys\nif len(sys.argv) < 2:\n    sys.exit(2)\nraise SystemExit(0)\n",
        0o755,
    );
    write_mode(
        &root.join("scripts/ram-build-reaper.sh"),
        "#!/bin/sh\nexit 0\n",
        0o755,
    );
    write_file(&root.join("commonui-sdk/VERSION"), "0.0.31\n");
    write_file(
        &root.join("audio-editor/audioeditor-mue.xml"),
        "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\"/>\n",
    );
    for (relative, body) in [
        (
            "watchlistd/watchlistd.service",
            "[Service]\nExecStart=%h/.local/bin/watchlistd\n",
        ),
        (
            "watchers/watchers.service",
            "[Service]\nExecStart=%h/.local/bin/watchers\n",
        ),
        (
            "rclone-go/mytoolbox/mytoolbox.service",
            "[Service]\nExecStart=%h/.local/bin/mytoolbox\n",
        ),
        (
            "everything-search/everything-search-hdd-indexer.service",
            "[Service]\nExecStart=%h/.local/bin/everything-search-hdd-indexer\n",
        ),
        (
            "everything-search/everything-search-hdd-indexer.timer",
            "[Timer]\nOnBootSec=5min\n",
        ),
        (
            "systemd/user/plasma-plasmashell.service.d/10-commonui-resilience.conf",
            "[Service]\nRestart=on-failure\n",
        ),
    ] {
        write_file(&root.join(relative), body);
    }
    write_file(
        &root.join("mymedia/mymedia.desktop"),
        "[Desktop Entry]\nType=Application\nName=MyMedia\nExec=mymedia\nIcon=mymedia\nCategories=AudioVideo;\n",
    );
    write_file(
        &root.join("mymedia/mymedia.svg"),
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\"/>",
    );
    write_file(
        &root.join("musicplayer/musicplayer.desktop"),
        "[Desktop Entry]\nType=Application\nName=Music Player\nExec=musicplayer\nIcon=musicplayer\nCategories=AudioVideo;\n",
    );
    write_file(
        &root.join("musicplayer/musicplayer.svg"),
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\"/>",
    );
    write_file(
        &root.join("plasmoids/org.example.music/metadata.json"),
        json!({
            "KPlugin": {"Id": "org.example.music", "Name": "Example Music"},
            "X-Plasma-API": "declarativeappletscript"
        })
        .to_string(),
    );
    write_file(
        &root.join("plasmoids/org.example.music/contents/ui/main.qml"),
        "import QtQuick\nItem {}\n",
    );

    let manifest = json!({
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {
            "native": {"cxx": "-march=native", "rust": "-C target-cpu=native", "goamd64": "v1"}
        },
        "components": [
            {
                "id": "mymedia",
                "version": "v0.0.2",
                "release": true,
                "language": "cpp",
                "depends_on": [],
                "path": "mymedia",
                "target": "mymedia",
                "artifact": "mymedia",
                "install": "binary",
                "runtime_assets": [
                    {
                        "source": "mymedia/runtime.lua",
                        "install": "mymedia/runtime.lua"
                    }
                ],
                "env_requirements": [{
                    "name": "DOTFILES_SYNC_REPO",
                    "feature": "synced MyMedia configuration",
                    "required": false,
                    "source": "installer"
                }]
            },
            {
                "id": "musicplayer",
                "version": "v0.0.3",
                "release": true,
                "language": "cpp",
                "depends_on": [],
                "path": "musicplayer",
                "target": "musicplayer",
                "artifact": "musicplayer",
                "install": "binary",
                "plasmoid_bundle": {
                    "roots": ["plasmoids/org.example.music"],
                    "install": "commonui-apps-launcher/plasmoid-sources/musicplayer"
                },
                "runtime_assets": [
                    {
                        "source": "musicplayer/dist/music-runtime.zip",
                        "install": "musicplayer/runtime",
                        "archive": true,
                        "env": "MUSIC_RUNTIME_DIR"
                    }
                ]
            }
        ]
    });
    write_file(
        &root.join("release-components.json"),
        serde_json::to_string_pretty(&manifest).unwrap(),
    );
}

fn spawn_mock_server(
    max_requests: usize,
    handler: impl Fn(&str) -> (u16, Vec<u8>) + Send + 'static,
) -> String {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    thread::spawn(move || {
        for stream in listener.incoming().take(max_requests) {
            let Ok(mut stream) = stream else { continue };
            let _ = handle_request(&mut stream, &handler);
        }
    });
    format!("http://{addr}")
}

fn handle_request(
    stream: &mut TcpStream,
    handler: &impl Fn(&str) -> (u16, Vec<u8>),
) -> std::io::Result<()> {
    let _ = stream.set_read_timeout(Some(Duration::from_secs(10)));
    let mut buffer = Vec::new();
    let mut chunk = [0u8; 4096];
    loop {
        let n = stream.read(&mut chunk)?;
        if n == 0 {
            break;
        }
        buffer.extend_from_slice(&chunk[..n]);
        if buffer.windows(4).any(|w| w == b"\r\n\r\n") || buffer.len() > 64 * 1024 {
            break;
        }
    }
    let text = String::from_utf8_lossy(&buffer);
    let path = text
        .split_whitespace()
        .nth(1)
        .unwrap_or("/")
        .to_owned();
    let (status, body) = handler(&path);
    let reason = if status == 200 { "OK" } else { "Error" };
    let headers = format!(
        "HTTP/1.1 {status} {reason}\r\nContent-Type: application/octet-stream\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
        body.len()
    );
    stream.write_all(headers.as_bytes())?;
    stream.write_all(&body)?;
    stream.flush()
}

fn run_command(exe: &Path, args: &[&str], envs: &[(&str, &str)]) -> Output {
    let mut command = Command::new(exe);
    command.args(args).stdin(Stdio::null());
    for (key, value) in envs {
        command.env(key, value);
    }
    command.output().expect("command should start")
}

fn assert_success(output: &Output, context: &str) {
    assert!(
        output.status.success(),
        "{context} failed: status={}\nstdout={}\nstderr={}",
        output.status,
        String::from_utf8_lossy(&output.stdout),
        String::from_utf8_lossy(&output.stderr)
    );
}

fn run_cli(exe: &Path, data_home: &Path, args: &[&str]) -> Output {
    let mut full = vec![
        args[0],
        args.get(1).copied().unwrap_or(""),
        "--data-home",
        data_home.to_str().unwrap(),
        "--repo",
        REPO,
    ];
    if args.get(1).is_none() {
        full.remove(1);
    }
    if args.len() > 2 {
        full.extend_from_slice(&args[2..]);
    }
    run_command(exe, &full, &[])
}

fn status_json(exe: &Path, data_home: &Path) -> Option<Value> {
    let output = run_cli(exe, data_home, &["status"]);
    if !output.status.success() {
        return None;
    }
    serde_json::from_slice(&output.stdout).ok()
}

fn wait_until<F: FnMut() -> bool>(label: &str, timeout: Duration, mut check: F, log_path: &Path) {
    let deadline = Instant::now() + timeout;
    loop {
        if check() {
            return;
        }
        if Instant::now() >= deadline {
            let log = fs::read_to_string(log_path).unwrap_or_default();
            panic!("timed out waiting for {label}\n--- installer.log ---\n{log}");
        }
        thread::sleep(Duration::from_millis(100));
    }
}

fn wait_idle(exe: &Path, data_home: &Path, log_path: &Path) {
    wait_until(
        "daemon idle",
        Duration::from_secs(30),
        || {
            status_json(exe, data_home)
                .and_then(|value| value.get("busy").and_then(Value::as_bool))
                == Some(false)
        },
        log_path,
    );
}

fn write_fake_gh(path: &Path) {
    let script = r#"#!/usr/bin/env python3
import fnmatch
import hashlib
import json
import os
import shutil
import sys
from pathlib import Path

args = sys.argv[1:]
releases = Path(os.environ["FAKE_GH_RELEASES_DIR"])
if len(args) >= 2 and args[0] == "api" and args[1].startswith("repos/"):
    parts = args[1].split("/")
    if len(parts) == 6 and parts[3] == "releases" and parts[4] == "tags":
        tag = parts[5]
        tag_dir = releases / tag
        if not tag_dir.is_dir():
            sys.exit(1)
        assets = []
        for entry in sorted(tag_dir.iterdir()):
            if entry.is_file():
                digest = hashlib.sha256(entry.read_bytes()).hexdigest()
                assets.append({
                    "name": entry.name,
                    "state": "uploaded",
                    "digest": "sha256:" + digest,
                })
        print(json.dumps({"tag_name": tag, "assets": assets}))
        sys.exit(0)
if len(args) >= 3 and args[0] == "release" and args[1] == "download":
    tag = args[2]
    tag_dir = releases / tag
    pattern = "*"
    out_dir = "."
    index = 3
    while index < len(args):
        if args[index] == "--pattern" and index + 1 < len(args):
            pattern = args[index + 1]
            index += 2
        elif args[index] == "--dir" and index + 1 < len(args):
            out_dir = args[index + 1]
            index += 2
        elif args[index] == "--repo" and index + 1 < len(args):
            index += 2
        else:
            index += 1
    if not tag_dir.is_dir():
        sys.exit(1)
    matched = False
    for entry in sorted(tag_dir.iterdir()):
        if entry.is_file() and fnmatch.fnmatch(entry.name, pattern):
            shutil.copyfile(entry, Path(out_dir) / entry.name)
            matched = True
    sys.exit(0 if matched else 1)
sys.exit(1)
"#;
    write_mode(path, script, 0o755);
}

#[test]
fn ci_release_bootstrap_install_and_self_heal_lifecycle() {
    let tree = TempTree(temp_dir("work"));
    let root = tree.0.to_path_buf();
    let home = root.join("home");
    fs::create_dir_all(&home).unwrap();

    let synthetic_repo = root.join("repo");
    build_synthetic_repo(&synthetic_repo);

    // This is the same payload build step the GitHub Actions installer release
    // workflow runs before packing the payload tarball.
    let payload_stage = root.join("payload-stage");
    let installer_script = Path::new(env!("CARGO_MANIFEST_DIR")).join("install_payload.py");
    let payload_build = Command::new("python3")
        .arg(&installer_script)
        .arg(&synthetic_repo)
        .arg(&payload_stage)
        .output()
        .expect("run install_payload.py");
    assert_success(&payload_build, "payload generation");
    write_file(&payload_stage.join("BUILD_REVISION"), format!("{REVISION}\n"));
    let completion = run_command(
        Path::new(env!("CARGO_BIN_EXE_commonui-installer")),
        &["completion", "bash"],
        &[],
    );
    assert_success(&completion, "completion generation");
    assert!(!completion.stdout.is_empty());
    write_file(
        &payload_stage.join("completions/commonui-installer.bash"),
        &completion.stdout,
    );
    let payload_tar = root.join("commonui-installer-payload.tar.gz");
    let tar = Command::new("tar")
        .args(["-C"])
        .arg(&payload_stage)
        .args(["-czf"])
        .arg(&payload_tar)
        .arg(".")
        .output()
        .expect("tar payload");
    assert_success(&tar, "payload tarball");

    // Synthetic app releases served by the fake GitHub CLI, matching the
    // release asset names that app_release.py expects.
    let releases_root = root.join("gh-releases");
    let mymedia_binary = b"#!/bin/sh\necho mymedia release\n".to_vec();
    let mymedia_runtime = b"-- synthetic lua runtime\n".to_vec();
    let musicplayer_binary = b"#!/bin/sh\necho musicplayer release\n".to_vec();
    let runtime_tool = b"#!/bin/sh\necho music runtime\n".to_vec();
    let bundle_metadata = json!({
        "KPlugin": {"Id": "org.example.music", "Name": "Example Music"},
        "X-Plasma-API": "declarativeappletscript"
    })
    .to_string()
    .into_bytes();
    let bundle_main = b"import QtQuick\nItem {}\n".to_vec();
    write_release_asset(&releases_root, "mymedia-v0.0.2", "mymedia-native-mymedia", &mymedia_binary);
    write_release_asset(
        &releases_root,
        "mymedia-v0.0.2",
        "mymedia-native-runtime-mymedia-runtime.lua",
        &mymedia_runtime,
    );
    write_release_asset(
        &releases_root,
        "musicplayer-v0.0.3",
        "musicplayer-native-musicplayer",
        &musicplayer_binary,
    );
    let music_runtime_zip = root.join("music-runtime.zip");
    create_zip(
        &music_runtime_zip,
        &[("bin/tool.sh", "#!/bin/sh\necho music runtime\n")],
    );
    write_release_asset(
        &releases_root,
        "musicplayer-v0.0.3",
        "musicplayer-native-runtime-music-runtime.zip",
        &fs::read(&music_runtime_zip).unwrap(),
    );
    let plasmoids_zip = root.join("plasmoids.zip");
    create_zip(
        &plasmoids_zip,
        &[
            ("libs/common-qt-qml/CommonUi/qmldir", "module CommonUi\n"),
            (
                "plasmoids/org.example.music/metadata.json",
                std::str::from_utf8(&bundle_metadata).unwrap(),
            ),
            (
                "plasmoids/org.example.music/contents/ui/main.qml",
                std::str::from_utf8(&bundle_main).unwrap(),
            ),
        ],
    );
    write_release_asset(
        &releases_root,
        "musicplayer-v0.0.3",
        "musicplayer-native-runtime-plasmoids.zip",
        &fs::read(&plasmoids_zip).unwrap(),
    );

    let fake_bin = root.join("bin");
    fs::create_dir_all(&fake_bin).unwrap();
    write_fake_gh(&fake_bin.join("gh"));
    let path_env = format!(
        "{}:{}",
        fake_bin.display(),
        std::env::var("PATH").unwrap_or_default()
    );

    // Mock GitHub release API serving the built installer binary and the real
    // generated payload tarball as a rolling installer release.
    let data_home = root.join("data");
    let config_home = data_home.join("isolated-config-home");
    fs::create_dir_all(&data_home).unwrap();
    let binary_bytes = fs::read(env!("CARGO_BIN_EXE_commonui-installer")).unwrap();
    let payload_bytes = fs::read(&payload_tar).unwrap();
    let binary_digest = sha256_hex(&binary_bytes);
    let payload_digest = sha256_hex(&payload_bytes);
    let server_binary = binary_bytes.clone();
    let server_payload = payload_bytes.clone();
    let tag = format!("commonui-installer-v{BUILD_VERSION}");
    let release_json = json!([{
        "tag_name": tag,
        "draft": false,
        "body": format!("Built from {REVISION}."),
        "assets": [
            {
                "name": DEFAULT_ASSET_NAME,
                "id": 101,
                "state": "uploaded",
                "digest": format!("sha256:{binary_digest}")
            },
            {
                "name": DEFAULT_PAYLOAD_ASSET_NAME,
                "id": 102,
                "state": "uploaded",
                "digest": format!("sha256:{payload_digest}")
            }
        ]
    }]);
    let release_url_path = format!("/repos/{REPO}/releases?");
    let binary_asset_path = format!("/repos/{REPO}/releases/assets/101");
    let payload_asset_path = format!("/repos/{REPO}/releases/assets/102");
    let api_root = spawn_mock_server(6, move |path| {
        if path.starts_with(&release_url_path) {
            (200, release_json.to_string().into_bytes())
        } else if path == binary_asset_path {
            (200, server_binary.clone())
        } else if path == payload_asset_path {
            (200, server_payload.clone())
        } else {
            (404, b"{}".to_vec())
        }
    });

    let client = GitHubClient::new(Duration::from_secs(20), Some(&data_home), false);
    client.set_token(None);
    let install_summary = install_self_with_api_root(
        &client,
        commonui_installer::self_update::InstallSelfRequest {
            repo: REPO,
            data_home: &data_home,
            config_home: &config_home,
            install_dir: &fake_bin,
            api_root: &api_root,
            allow_any_link_host: true,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home: true,
            run_systemd: false,
            force: true,
        },
    )
    .expect("CI-style installer self bootstrap should succeed");
    assert!(
        install_summary.contains(BUILD_VERSION),
        "unexpected install summary: {install_summary}"
    );
    let installed_exe = fake_bin.join("commonui-installer");
    assert_eq!(fs::read(&installed_exe).unwrap(), binary_bytes);
    assert_eq!(file_mode(&installed_exe), 0o755);
    let payload_dir = data_home.join("commonui-installer");
    assert!(payload_dir.join("release-components.json").is_file());
    assert!(payload_dir.join("scripts/app_release.py").is_file());
    assert!(payload_dir.join("scripts/check_commonui_sdk.py").is_file());
    assert!(fake_bin.join("dotfiles-sync-gate").is_file());
    assert!(fake_bin.join("plasma-crash-guard").is_file());
    assert!(data_home.join("bash-completion/completions/commonui-installer").is_file());

    // Legacy CLI aliases must not exist anymore.
    for legacy in [
        vec!["--check-updates-after-login"],
        vec!["--install-updates"],
        vec!["--start-hidden"],
        vec!["--daemon"],
        vec!["--app", "mymedia"],
    ] {
        let output = run_command(&installed_exe, &legacy, &[]);
        assert!(
            !output.status.success(),
            "legacy interface {legacy:?} should fail, stdout={}",
            String::from_utf8_lossy(&output.stdout)
        );
    }

    // Enable the managed login update check, then leave behind a stale
    // pre-cleanup autostart entry for the daemon to repair.
    let login = run_cli(&installed_exe, &data_home, &["set-login-check", "on"]);
    assert_success(&login, "enable login update check");
    let autostart = config_home.join("autostart/commonui-installer-update-check.desktop");
    let initial_autostart = fs::read_to_string(&autostart).expect("autostart should be written");
    assert!(
        initial_autostart.contains("check-updates"),
        "autostart should use modern command: {initial_autostart}"
    );
    let stale_autostart = "[Desktop Entry]\nType=Application\nName=CommonUI Apps Update Check\nExec=\"/usr/bin/commonui-installer\" \"--check-updates-after-login\"\nX-CommonUI-Installer-Autostart=1\n";
    write_file(&autostart, stale_autostart);

    let log_path = data_home.join("commonui-apps-launcher/installer.log");
    let daemon_output = Command::new(&installed_exe)
        .args([
            "daemon",
            "--apps-root",
            payload_dir.to_str().unwrap(),
            "--data-home",
            data_home.to_str().unwrap(),
            "--install-dir",
            fake_bin.to_str().unwrap(),
            "--repo",
            REPO,
            "--skip-release-check",
        ])
        .env("PATH", &path_env)
        .env("HOME", &home)
        .env("FAKE_GH_RELEASES_DIR", &releases_root)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .expect("spawn daemon");
    let _daemon = DaemonGuard {
        child: daemon_output,
    };

    wait_until(
        "daemon IPC ready and stale autostart repaired",
        Duration::from_secs(20),
        || {
            let ready = status_json(&installed_exe, &data_home).is_some();
            let autostart_ok = fs::read_to_string(&autostart)
                .map(|text| {
                    text.contains("check-updates")
                        && !text.contains(LEGACY_AUTOSTART_FLAG)
                        && text.contains(REPO)
                        && text.contains(data_home.to_str().unwrap())
                })
                .unwrap_or(false);
            ready && autostart_ok
        },
        &log_path,
    );
    wait_idle(&installed_exe, &data_home, &log_path);

    // Install the synthetic apps through the daemon, exercising the release
    // backend, app_release.py, desktop sync, and plasmoid bundle setup.
    let install_mymedia = run_cli(&installed_exe, &data_home, &["install", "mymedia"]);
    assert_success(&install_mymedia, "daemon install mymedia");
    wait_until(
        "mymedia installation",
        Duration::from_secs(40),
        || {
            let state_path = data_home.join("commonui-apps-launcher/installed.json");
            let state_ok = fs::read(&state_path)
                .ok()
                .and_then(|bytes| serde_json::from_slice::<Value>(&bytes).ok())
                .and_then(|value| value.get("mymedia").cloned())
                .is_some();
            state_ok
                && fake_bin.join("mymedia").is_file()
                && data_home.join("mymedia/runtime.lua").is_file()
                && data_home.join("applications/mymedia.desktop").is_file()
        },
        &log_path,
    );
    let install_music = run_cli(&installed_exe, &data_home, &["install", "musicplayer"]);
    assert_success(&install_music, "daemon install musicplayer");
    let bundle_root = data_home.join("commonui-apps-launcher/plasmoid-sources/musicplayer");
    let bundle_package = bundle_root.join("plasmoids/org.example.music");
    let plasmoid_link = data_home.join("plasma/plasmoids/org.example.music");
    wait_until(
        "musicplayer installation and plasmoid setup",
        Duration::from_secs(40),
        || {
            let state_path = data_home.join("commonui-apps-launcher/installed.json");
            let state_ok = fs::read(&state_path)
                .ok()
                .and_then(|bytes| serde_json::from_slice::<Value>(&bytes).ok())
                .and_then(|value| value.get("musicplayer").cloned())
                .is_some();
            let link_ok = fs::canonicalize(&plasmoid_link).ok()
                == fs::canonicalize(&bundle_package).ok()
                && fs::symlink_metadata(&plasmoid_link)
                    .map(|meta| meta.file_type().is_symlink())
                    .unwrap_or(false);
            state_ok
                && fake_bin.join("musicplayer").is_file()
                && data_home
                    .join("musicplayer/runtime/bin/tool.sh")
                    .is_file()
                && bundle_package.join("metadata.json").is_file()
                && link_ok
                && data_home.join("applications/musicplayer.desktop").is_file()
        },
        &log_path,
    );
    wait_idle(&installed_exe, &data_home, &log_path);

    // Verify the healthy installed baseline first.
    assert_eq!(fs::read(fake_bin.join("mymedia")).unwrap(), mymedia_binary);
    assert_eq!(file_mode(&fake_bin.join("mymedia")), 0o755);
    assert_eq!(
        fs::read(data_home.join("mymedia/runtime.lua")).unwrap(),
        mymedia_runtime
    );
    assert_eq!(file_mode(&data_home.join("mymedia/runtime.lua")), 0o644);
    assert_eq!(
        fs::read(fake_bin.join("musicplayer")).unwrap(),
        musicplayer_binary
    );
    assert_eq!(
        fs::read(data_home.join("musicplayer/runtime/bin/tool.sh")).unwrap(),
        runtime_tool
    );
    assert_eq!(
        fs::read(bundle_package.join("metadata.json")).unwrap(),
        bundle_metadata
    );
    assert_eq!(
        fs::read(bundle_package.join("contents/ui/main.qml")).unwrap(),
        bundle_main
    );
    assert!(
        fs::symlink_metadata(bundle_root.join("plasmoids/common-ui"))
            .map(|meta| meta.file_type().is_symlink())
            .unwrap_or(false),
        "bundle should contain managed CommonUi symlink"
    );
    assert_eq!(
        fs::read(data_home.join("mymedia/runtime.lua")).unwrap(),
        mymedia_runtime
    );
    let wrapper_mymedia = data_home.join("commonui-apps-launcher/wrappers/mymedia-mymedia");
    let wrapper_music = data_home.join("commonui-apps-launcher/wrappers/musicplayer-musicplayer");
    assert!(wrapper_mymedia.is_file());
    assert!(wrapper_music.is_file());
    let wrapper_text = fs::read_to_string(&wrapper_mymedia).unwrap();
    assert!(wrapper_text.contains("launch-app") && wrapper_text.contains("--require-sync"));
    let icon_mymedia = data_home.join("icons/hicolor/scalable/apps/commonui-mymedia-mymedia.svg");
    assert!(icon_mymedia.is_file());
    let gate_helper = data_home.join("commonui-apps-launcher/dotfiles_sync_gate.py");
    assert!(gate_helper.is_file());
    assert!(fake_bin.join("dotfiles-sync-gate").is_file());
    assert!(fake_bin.join("plasma-crash-guard").is_file());
    let completion_target = data_home.join("bash-completion/completions/commonui-installer");
    assert_eq!(fs::read(&completion_target).unwrap(), completion.stdout);
    let mime_target = data_home.join("mime/packages/audioeditor-mue.xml");
    assert_eq!(
        fs::read(&mime_target).unwrap(),
        fs::read(synthetic_repo.join("audio-editor/audioeditor-mue.xml")).unwrap()
    );

    // Record unknown future fields in persisted state; repairs must preserve them.
    let state_path = data_home.join("commonui-apps-launcher/installed.json");
    let mut state_value: Value =
        serde_json::from_slice(&fs::read(&state_path).unwrap()).unwrap();
    state_value["future_note"] = json!({"keep": true});
    state_value["mymedia"]["future_entry"] = json!("keep");
    state_value["musicplayer"]["future_entry"] = json!("keep");
    fs::write(&state_path, serde_json::to_vec_pretty(&state_value).unwrap()).unwrap();

    // Damage every layer of the installation: app binaries/runtime trees,
    // plasmoid bundle and destination link, desktop entries/icons/wrappers,
    // payload-installed assets, and the managed autostart entry.
    fs::remove_file(fake_bin.join("mymedia")).unwrap();
    write_file(&fake_bin.join("mymedia/junk"), "not an executable");
    fs::remove_file(data_home.join("mymedia/runtime.lua")).unwrap();
    let outside_runtime = root.join("outside-runtime.lua");
    write_file(&outside_runtime, "-- wrong runtime\n");
    symlink(&outside_runtime, data_home.join("mymedia/runtime.lua")).unwrap();

    write_mode(&fake_bin.join("musicplayer"), "corrupt binary contents", 0o644);
    let runtime_dir = data_home.join("musicplayer/runtime");
    fs::remove_dir_all(&runtime_dir).unwrap();
    let outside_runtime_dir = root.join("outside-runtime-dir");
    write_file(&outside_runtime_dir.join("tool.sh"), "#!/bin/sh\necho wrong\n");
    symlink(&outside_runtime_dir, &runtime_dir).unwrap();

    fs::remove_dir_all(&bundle_root).unwrap();
    fs::remove_file(&plasmoid_link).unwrap();
    write_file(&plasmoid_link.join("stale-junk.json"), "{}");

    fs::remove_file(data_home.join("applications/mymedia.desktop")).unwrap();
    fs::remove_file(&wrapper_mymedia).unwrap();
    fs::remove_file(&wrapper_music).unwrap();
    fs::remove_file(&gate_helper).unwrap();
    fs::remove_file(&icon_mymedia).unwrap();

    fs::remove_file(fake_bin.join("dotfiles-sync-gate")).unwrap();
    fs::remove_file(fake_bin.join("plasma-crash-guard")).unwrap();
    write_file(&completion_target, "broken completion");
    fs::remove_file(&mime_target).unwrap();
    write_file(&autostart, stale_autostart);

    let refresh = run_cli(&installed_exe, &data_home, &["refresh"]);
    assert_success(&refresh, "daemon refresh");
    let app_repair_backup_root = data_home.join("commonui-apps-launcher/backups/app-repair");
    let plasmoid_backup_root = data_home.join("commonui-apps-launcher/backups/plasmoids");
    wait_until(
        "daemon self-heal to restore every damaged artifact",
        Duration::from_secs(60),
        || {
            let binary_ok = is_regular_with(&fake_bin.join("mymedia"), &mymedia_binary, 0o755)
                && is_regular_with(&fake_bin.join("musicplayer"), &musicplayer_binary, 0o755);
            let runtime_ok = is_regular_with(
                &data_home.join("mymedia/runtime.lua"),
                &mymedia_runtime,
                0o644,
            ) && is_regular_with(
                &data_home.join("musicplayer/runtime/bin/tool.sh"),
                &runtime_tool,
                0o644,
            );
            let bundle_ok = is_regular_with(
                &bundle_package.join("metadata.json"),
                &bundle_metadata,
                0o644,
            ) && is_regular_with(
                &bundle_package.join("contents/ui/main.qml"),
                &bundle_main,
                0o644,
            ) && fs::symlink_metadata(bundle_root.join("plasmoids/common-ui"))
                .map(|meta| meta.file_type().is_symlink())
                .unwrap_or(false);
            let link_ok = fs::symlink_metadata(&plasmoid_link)
                .map(|meta| meta.file_type().is_symlink())
                .unwrap_or(false)
                && fs::canonicalize(&plasmoid_link).ok()
                    == fs::canonicalize(&bundle_package).ok();
            let desktop_ok = data_home.join("applications/mymedia.desktop").is_file()
                && data_home.join("applications/mymedia.desktop").metadata().map(|m| m.len() > 0).unwrap_or(false)
                && is_regular_with(
                    &data_home.join("commonui-apps-launcher/wrappers/mymedia-mymedia"),
                    fs::read(data_home.join("commonui-apps-launcher/wrappers/mymedia-mymedia"))
                        .unwrap_or_default()
                        .as_slice(),
                    0o755,
                )
                && data_home.join("commonui-apps-launcher/wrappers/musicplayer-musicplayer").is_file()
                && gate_helper.is_file()
                && icon_mymedia.is_file();
            let payload_ok = is_regular_with(
                &fake_bin.join("dotfiles-sync-gate"),
                &fs::read(payload_dir.join("scripts/dotfiles_sync_gate.py")).unwrap(),
                0o755,
            ) && is_regular_with(
                &fake_bin.join("plasma-crash-guard"),
                &fs::read(payload_dir.join("scripts/plasma_crash_guard.py")).unwrap(),
                0o755,
            ) && is_regular_with(
                &completion_target,
                &completion.stdout,
                0o644,
            ) && is_regular_with(
                &mime_target,
                &fs::read(payload_dir.join("mime/audioeditor-mue.xml")).unwrap(),
                0o644,
            );
            let autostart_ok = fs::read_to_string(&autostart)
                .map(|text| {
                    text.contains("check-updates")
                        && !text.contains(LEGACY_AUTOSTART_FLAG)
                        && text.contains(REPO)
                        && text.contains(data_home.to_str().unwrap())
                })
                .unwrap_or(false);
            let backups_ok = dir_has_entries(&app_repair_backup_root)
                && dir_has_entries(&plasmoid_backup_root);
            let state_preserved = fs::read(&state_path)
                .ok()
                .and_then(|bytes| serde_json::from_slice::<Value>(&bytes).ok())
                .map(|value| {
                    value.get("future_note") == Some(&json!({"keep": true}))
                        && value["mymedia"].get("future_entry") == Some(&json!("keep"))
                        && value["musicplayer"].get("future_entry")
                            == Some(&json!("keep"))
                })
                .unwrap_or(false);
            binary_ok
                && runtime_ok
                && bundle_ok
                && link_ok
                && desktop_ok
                && payload_ok
                && autostart_ok
                && backups_ok
                && state_preserved
        },
        &log_path,
    );
    wait_idle(&installed_exe, &data_home, &log_path);

    let log = fs::read_to_string(&log_path).unwrap_or_default();
    for needle in [
        "Self-heal detected damaged app mymedia",
        "Self-heal detected damaged app musicplayer",
        "Quarantined conflicting install path",
        "Plasma widget self-heal: backed up conflicting org.example.music",
        "Repaired login update autostart entry",
        "Self-healed damaged apps",
    ] {
        assert!(
            log.contains(needle),
            "installer log should mention {needle:?}\n--- log ---\n{log}"
        );
    }
    let backup_count = count_entries(&app_repair_backup_root)
        + count_entries(&plasmoid_backup_root);
    assert!(backup_count >= 3, "expected quarantined repair backups, log={log}");

    // A second refresh must be idempotent: no new issues, no new backups.
    let second_refresh = run_cli(&installed_exe, &data_home, &["refresh"]);
    assert_success(&second_refresh, "second daemon refresh");
    wait_until(
        "idempotent second self-heal",
        Duration::from_secs(30),
        || {
            status_json(&installed_exe, &data_home)
                .and_then(|status| {
                    status
                        .get("last_status")
                        .and_then(Value::as_str)
                        .map(|text| text == "Self-heal complete: no issues found.")
                })
                .unwrap_or(false)
                && status_json(&installed_exe, &data_home)
                    .and_then(|status| status.get("busy").and_then(Value::as_bool))
                    == Some(false)
        },
        &log_path,
    );
    let after_second = count_entries(&app_repair_backup_root)
        + count_entries(&plasmoid_backup_root);
    assert_eq!(
        after_second, backup_count,
        "idempotent self-heal must not create additional backups"
    );

    let stop = run_cli(&installed_exe, &data_home, &["stop"]);
    assert_success(&stop, "daemon stop");

    // A same-size content change must be detected from payload-manifest.json
    // digests and repaired by a non-force install_self run.
    assert_eq!(installed_payload_issue(&payload_dir), None);
    let app_release_path = payload_dir.join("scripts/app_release.py");
    let original_app_release = fs::read(&app_release_path).unwrap();
    let mut corrupted_app_release = original_app_release.clone();
    corrupted_app_release[0] = b'!';
    assert_eq!(corrupted_app_release.len(), original_app_release.len());
    fs::write(&app_release_path, &corrupted_app_release).unwrap();
    let payload_issue = installed_payload_issue(&payload_dir)
        .expect("same-size payload modification should be detected");
    assert!(
        payload_issue.contains("app_release.py"),
        "unexpected payload issue: {payload_issue}"
    );
    let healed = install_self_with_api_root(
        &client,
        commonui_installer::self_update::InstallSelfRequest {
            repo: REPO,
            data_home: &data_home,
            config_home: &config_home,
            install_dir: &fake_bin,
            api_root: &api_root,
            allow_any_link_host: true,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home: true,
            run_systemd: false,
            force: false,
        },
    )
    .expect("non-force install_self should heal a damaged payload file");
    assert!(healed.contains(BUILD_VERSION), "unexpected heal summary: {healed}");
    assert_eq!(fs::read(&app_release_path).unwrap(), original_app_release);
    assert_eq!(installed_payload_issue(&payload_dir), None);
}

fn dir_has_entries(path: &Path) -> bool {
    count_entries(path) > 0
}

fn count_entries(path: &Path) -> usize {
    fs::read_dir(path).map(|it| it.count()).unwrap_or(0)
}

fn is_regular_with(path: &Path, contents: &[u8], mode: u32) -> bool {
    fs::symlink_metadata(path)
        .map(|meta| !meta.file_type().is_symlink() && meta.is_file())
        .unwrap_or(false)
        && fs::read(path).map(|bytes| bytes == contents).unwrap_or(false)
        && file_mode(path) == mode
}

#[test]
fn health_inspection_checks_digests_and_quarantines_conflicts() {
    // A small synthetic app install to cover digest verification and conflict
    // quarantine directly without needing a daemon.
    let tree = TempTree(temp_dir("health"));
    let root = tree.0.to_path_buf();
    let apps_root = root.join("apps");
    let data_home = root.join("data");
    let install_dir = root.join("bin");
    fs::create_dir_all(&data_home).unwrap();
    fs::create_dir_all(&install_dir).unwrap();
    let artifact = b"#!/bin/sh\necho synthetic\n";
    let artifact_sha = sha256_hex(artifact);
    let runtime = b"runtime bytes\n";
    let runtime_sha = sha256_hex(runtime);
    let manifest = json!({
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {"native": {"cxx": "x", "rust": "x", "goamd64": "v1"}},
        "components": [{
            "id": "demo",
            "version": "v0.0.1",
            "release": true,
            "language": "cpp",
            "depends_on": [],
            "path": "demo",
            "target": "demo",
            "artifact": "demo",
            "install": "binary",
            "runtime_assets": [{
                "name": "data.txt",
                "source": "demo/data.txt",
                "install": "demo/data.txt"
            }]
        }]
    });
    write_file(
        &apps_root.join("release-components.json"),
        serde_json::to_string(&manifest).unwrap(),
    );
    write_mode(&install_dir.join("demo"), artifact, 0o755);
    write_mode(&data_home.join("demo/data.txt"), runtime, 0o644);
    write_file(
        &data_home.join("commonui-apps-launcher/installed.json"),
        json!({
            "data_revision": 1,
            "demo": {
                "version": "v0.0.1",
                "cpu": "native",
                "repo": REPO
            }
        })
        .to_string(),
    );
    let component = manifest["components"][0].clone();
    let entry = commonui_installer::manifest::InstalledEntry {
        version: "v0.0.1".to_owned(),
        cpu: "native".to_owned(),
        repo: REPO.to_owned(),
    };
    let digest_map = BTreeMap::from([
        ("demo-native-demo".to_owned(), artifact_sha.clone()),
        (
            "demo-native-runtime-demo-data.txt".to_owned(),
            runtime_sha.clone(),
        ),
    ]);
    let issues = commonui_installer::health::inspect_installed_app(
        &component,
        "native",
        &entry,
        &install_dir,
        &data_home,
        Some(&digest_map),
    )
    .expect("inspect healthy app");
    assert!(
        issues.is_healthy(),
        "healthy install reported issues: {:?}",
        issues.problems
    );

    // Digest verification catches same-size corruption, and the manifest
    // decoder derives digests from the GitHub release asset metadata.
    write_mode(&install_dir.join("demo"), b"#!/bin/sh\necho corrupt!\n", 0o755);
    let digest_issues = commonui_installer::health::inspect_installed_app(
        &component,
        "native",
        &entry,
        &install_dir,
        &data_home,
        Some(&digest_map),
    )
    .expect("inspect corrupted app");
    assert!(
        digest_issues.problems.iter().any(|problem| problem.contains("SHA-256 mismatch")),
        "expected digest mismatch, got {:?}",
        digest_issues.problems
    );
    write_mode(&install_dir.join("demo"), artifact, 0o755);

    let versions = BTreeMap::from([(
        "demo".to_owned(),
        BTreeMap::from([("native".to_owned(), "v0.0.1".to_owned())]),
    )]);
    let release_list = json!([{
        "tag_name": "demo-v0.0.1",
        "assets": [
            {"name": "demo-native-demo", "state": "uploaded", "digest": format!("sha256:{artifact_sha}")},
            {"name": "demo-native-runtime-demo-data.txt", "state": "uploaded", "digest": format!("sha256:{runtime_sha}")}
        ]
    }]);
    let decoded = commonui_installer::manifest::decode_github_release_asset_digests(
        release_list.to_string().as_bytes(),
        &manifest,
        "native",
        &versions,
    )
    .expect("decode release digests");
    let demo_digests = &decoded.get("demo").expect("demo digest set").digests;
    assert_eq!(
        demo_digests.get("demo-native-demo").map(String::as_str),
        Some(artifact_sha.as_str())
    );
    assert_eq!(
        demo_digests
            .get("demo-native-runtime-demo-data.txt")
            .map(String::as_str),
        Some(runtime_sha.as_str())
    );

    // Replace the binary with a conflicting directory; repair prep must move it
    // aside so reinstall can succeed.
    fs::remove_file(install_dir.join("demo")).unwrap();
    write_file(&install_dir.join("demo/blocking"), "data");
    let backup_root = data_home.join("commonui-apps-launcher/backups/app-repair");
    let quarantined = commonui_installer::health::prepare_app_repair(
        &component,
        "native",
        "v0.0.1",
        &install_dir,
        &data_home,
    )
    .expect("prepare repair");
    assert!(!quarantined.is_empty());
    assert!(!install_dir.join("demo").exists());
    assert!(backup_root.is_dir() && count_entries(&backup_root) == 1);

    // A damaged installed payload is detected and forces a fresh payload
    // install during update checks, except for live development checkouts.
    let payload = root.join("payload");
    let mut manifest_files = Vec::new();
    for relative in commonui_installer::self_update::REQUIRED_PAYLOAD_FILES {
        let bytes = if relative == "completions/commonui-installer.bash" {
            b"# completion\n".as_slice()
        } else {
            b"x\n".as_slice()
        };
        write_file(&payload.join(relative), bytes);
        manifest_files.push((relative.to_owned(), bytes.to_vec()));
    }
    let widget_qml = payload.join("plasmoids/org.example.music/contents/ui/main.qml");
    let widget_qml_bytes = b"import QtQuick\nItem {}\n".to_vec();
    write_file(&widget_qml, &widget_qml_bytes);
    manifest_files.push((
        "plasmoids/org.example.music/contents/ui/main.qml".to_owned(),
        widget_qml_bytes,
    ));
    let manifest_entries: Vec<Value> = manifest_files
        .iter()
        .map(|(path, bytes)| {
            json!({
                "path": path,
                "size": bytes.len(),
                "sha256": sha256_hex(bytes),
            })
        })
        .collect();
    write_file(
        &payload.join("payload-manifest.json"),
        json!({"schema_version": 1, "files": manifest_entries}).to_string(),
    );
    assert_eq!(
        commonui_installer::self_update::installed_payload_issue(&payload),
        None
    );
    // A modified non-required template/plasmoid file is caught by the manifest
    // even though the legacy required-file checks alone would miss it.
    let original_qml = fs::read(&widget_qml).unwrap();
    write_file(&widget_qml, vec![b'X'; original_qml.len()]);
    let issue = commonui_installer::self_update::installed_payload_issue(&payload)
        .expect("modified payload asset should be reported");
    assert!(
        issue.contains("main.qml") && issue.contains("modified"),
        "{issue}"
    );
    write_file(&widget_qml, &original_qml);
    assert_eq!(
        commonui_installer::self_update::installed_payload_issue(&payload),
        None
    );
    // Missing generated completion and systemd units must also be reported.
    fs::remove_file(payload.join("completions/commonui-installer.bash")).unwrap();
    let issue = commonui_installer::self_update::installed_payload_issue(&payload)
        .expect("missing payload completion should be reported");
    assert!(
        issue.contains("completions/commonui-installer.bash"),
        "{issue}"
    );
    fs::remove_file(payload.join("systemd/watchlistd.service")).unwrap();
    let issue = commonui_installer::self_update::installed_payload_issue(&payload)
        .expect("missing payload systemd unit should be reported");
    assert!(
        issue.contains("systemd/watchlistd.service"),
        "{issue}"
    );
    // Legacy payloads without a manifest still get the expanded static checks.
    fs::remove_file(payload.join("payload-manifest.json")).unwrap();
    let issue = commonui_installer::self_update::installed_payload_issue(&payload)
        .expect("legacy required payload checks should still report missing files");
    assert!(
        issue.contains("systemd/watchlistd.service"),
        "{issue}"
    );
    write_file(&payload.join("systemd/watchlistd.service"), "x\n");
    write_file(
        &payload.join("completions/commonui-installer.bash"),
        "# completion\n",
    );
    assert_eq!(
        commonui_installer::self_update::installed_payload_issue(&payload),
        None
    );
    fs::create_dir_all(payload.join(".git")).unwrap();
    assert_eq!(
        commonui_installer::self_update::installed_payload_issue(&payload),
        None
    );
}

#[test]
fn source_build_plugin_checks_kwin_abi_without_ci_digest_mismatch() {
    assert_eq!(
        commonui_installer::health::parse_kwin_effect_factory_version(
            b"\x00\x01org.kde.kwin.EffectPluginFactory6.8.4\x00rest"
        ),
        Some("6.8.4".to_owned())
    );
    assert_eq!(
        commonui_installer::health::parse_kwin_version_output("kwin 6.8.3\n"),
        Some("6.8.3".to_owned())
    );
    assert_eq!(
        commonui_installer::health::parse_kwin_version_output("kwin 6.8.3-3.1\n"),
        Some("6.8.3".to_owned())
    );

    let root = temp_dir("source-build-abi");
    let prefix = root.join("prefix");
    let install_dir = prefix.join("bin");
    let plugin_path = prefix.join("lib/qt6/plugins/kwin/effects/plugins/thumbnailasidefork.so");
    write_mode(&plugin_path, b"elf\x00org.kde.kwin.EffectPluginFactory6.8.4\x00", 0o755);

    let component = json!({
        "id": "kwin-thumbnailaside",
        "version": "v0.0.45",
        "release": true,
        "install": "plugin",
        "source_build": {
            "roots": ["kwin-plugins/thumbnailaside"],
            "source_dir": "kwin-plugins/thumbnailaside",
            "abi_check": {
                "plugin": "lib/qt6/plugins/kwin/effects/plugins/thumbnailasidefork.so",
                "kind": "kwin-effect-plugin-factory"
            }
        },
        "artifacts": ["{build}/bin/kwin/effects/plugins/thumbnailasidefork.so"],
        "plugin_files": [
            {
                "artifact": "thumbnailasidefork.so",
                "install": "lib/qt6/plugins/kwin/effects/plugins/thumbnailasidefork.so"
            }
        ]
    });

    let mut mismatch = Vec::new();
    commonui_installer::health::check_source_build_abi(
        &component,
        &install_dir,
        Some("6.8.3"),
        &mut mismatch,
    );
    assert_eq!(mismatch.len(), 1);
    assert!(mismatch[0].contains("6.8.4"), "{mismatch:?}");
    assert!(mismatch[0].contains("6.8.3"), "{mismatch:?}");

    let mut matching = Vec::new();
    commonui_installer::health::check_source_build_abi(
        &component,
        &install_dir,
        Some("6.8.4"),
        &mut matching,
    );
    assert!(matching.is_empty(), "{matching:?}");

    // Unknown host KWin version does not invent a false mismatch.
    let mut unknown = Vec::new();
    commonui_installer::health::check_source_build_abi(
        &component,
        &install_dir,
        None,
        &mut unknown,
    );
    assert!(unknown.is_empty(), "{unknown:?}");
}
