//! End-to-end coverage for updating Plasma widgets from changed sources and
//! through the installer's self-update payload replacement flow.

use commonui_installer::base64_encode;
use commonui_installer::config::{
    DEFAULT_REPO, config_path, save_config, save_login_update_check,
};
use commonui_installer::desktop::shell_quote;
use commonui_installer::github::GitHubClient;
use commonui_installer::notify::{INSTALLER_ICON_NAME, INSTALLER_ICON_SVG, PLASMASHELL_RESTART_BODY};
use commonui_installer::sni::{
    DbusConnection, MSG_METHOD_CALL, PROPERTIES_IFACE, SNI_IFACE, SNI_PATH, SniValue,
    WATCHER_DEST, decode_properties_dict, decode_string, encode_i32_pair, encode_string,
};
use commonui_installer::plasmoids::{inspect_plasmoids, setup_plasmoids};
use commonui_installer::self_update::{
    DEFAULT_ASSET_NAME, DEFAULT_PAYLOAD_ASSET_NAME, UpdateOutcome,
    perform_self_update_with_api_root,
};
use commonui_installer::sha256_hex;
use commonui_installer::systemd::SERVICE_DROPIN_NAME;
use serde_json::{Value, json};
use std::fs;
use std::io::{Read, Write};
use std::net::TcpListener;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Output, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::thread;
use std::time::{Duration, Instant};

const REPO: &str = "isolated/widget-test";
const RESTART_COMMAND: &str = "--user restart plasma-plasmashell.service";

static SEQ: AtomicU64 = AtomicU64::new(0);

struct TempTree(PathBuf);

impl TempTree {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!(
            "commonui-widget-test-{name}-{}-{}",
            std::process::id(),
            SEQ.fetch_add(1, Ordering::Relaxed)
        ));
        let _ = fs::remove_dir_all(&path);
        fs::create_dir_all(&path).unwrap();
        Self(path)
    }
}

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

fn write_file(path: &Path, contents: impl AsRef<[u8]>) {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent).unwrap();
    }
    fs::write(path, contents).unwrap();
}

fn write_executable(path: &Path, contents: &str) {
    write_file(path, contents);
    fs::set_permissions(path, fs::Permissions::from_mode(0o755)).unwrap();
}

struct TestEnv {
    home: PathBuf,
    data_home: PathBuf,
    config_home: PathBuf,
    runtime_dir: PathBuf,
    fake_bin: PathBuf,
    notify_log: PathBuf,
    restart_log: PathBuf,
}

impl TestEnv {
    fn apply(&self, command: &mut Command) {
        let path = format!(
            "{}:{}",
            self.fake_bin.display(),
            std::env::var("PATH").unwrap_or_default()
        );
        command
            .env("PATH", path)
            .env("HOME", &self.home)
            .env("XDG_CACHE_HOME", self.home.join(".cache"))
            .env("XDG_DATA_HOME", &self.data_home)
            .env("XDG_CONFIG_HOME", &self.config_home)
            .env("XDG_RUNTIME_DIR", &self.runtime_dir)
            .env("FAKE_NOTIFY_LOG", &self.notify_log)
            .env("FAKE_RESTART_LOG", &self.restart_log);
    }

    fn cli(&self, exe: &Path, args: &[&str]) -> Output {
        let mut command = Command::new(exe);
        command.args(args).arg("--repo").arg(REPO);
        self.apply(&mut command);
        command.output().expect("run installer CLI")
    }
}

struct TestPaths {
    env: TestEnv,
    apps: PathBuf,
    install_dir: PathBuf,
}

fn setup_test_paths(root: &Path) -> TestPaths {
    let home = root.join("home");
    let data_home = home.join(".local/share");
    let config_home = home.join(".config");
    let runtime_dir = home.join("run");
    let apps = root.join("apps");
    let install_dir = root.join("bin");
    let fake_bin = root.join("fake-bin");
    let notify_log = root.join("notify.log");
    let restart_log = root.join("restart.log");
    for dir in [
        &home,
        &data_home,
        &config_home,
        &runtime_dir,
        &apps,
        &install_dir,
        &fake_bin,
    ] {
        fs::create_dir_all(dir).unwrap();
    }
    TestPaths {
        env: TestEnv {
            home,
            data_home,
            config_home,
            runtime_dir,
            fake_bin,
            notify_log,
            restart_log,
        },
        apps,
        install_dir,
    }
}

fn sample_manifest() -> String {
    json!({
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {"native": {}, "intel13": {}},
        "components": [{
            "id": "sample-app",
            "version": "v0.0.1",
            "release": true,
            "install": "binary",
            "path": "sample-app",
            "artifact": "sample-app"
        }]
    })
    .to_string()
}

fn install_fake_desktop_tools(env: &TestEnv) {
    write_executable(
        &env.fake_bin.join("notify-send"),
        r#"#!/bin/sh
if [ -n "$FAKE_NOTIFY_LOG" ]; then
    printf '%s\n' "$@" >> "$FAKE_NOTIFY_LOG"
fi
printf 'Restart\n'
"#,
    );
    write_executable(
        &env.fake_bin.join("systemctl"),
        r#"#!/bin/sh
if [ "$1" = "--user" ] && [ "$2" = "show" ]; then
    printf '0123456789abcdef0123456789abcdef\n'
    exit 0
fi
if [ "$1" = "--user" ] && [ "$2" = "restart" ] && [ "$3" = "plasma-plasmashell.service" ] && [ -n "$FAKE_RESTART_LOG" ]; then
    printf '%s\n' "$*" >> "$FAKE_RESTART_LOG"
fi
exit 0
"#,
    );
}

fn spawn_daemon(env: &TestEnv, exe: &Path, apps: &Path, install_dir: &Path) -> DaemonGuard {
    let apps_arg = apps.to_string_lossy().into_owned();
    let install_arg = install_dir.to_string_lossy().into_owned();
    let mut command = Command::new(exe);
    command.args([
        "daemon",
        "--repo",
        REPO,
        "--apps-root",
        &apps_arg,
        "--install-dir",
        &install_arg,
        "--skip-release-check",
    ]);
    env.apply(&mut command);
    let child = command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .expect("spawn installer daemon");
    DaemonGuard { child }
}

fn stop_daemon(env: &TestEnv, exe: &Path, daemon: &mut DaemonGuard) {
    let stop = env.cli(exe, &["stop"]);
    assert!(
        stop.status.success(),
        "stop failed: {}",
        String::from_utf8_lossy(&stop.stderr)
    );
    let exit = daemon.child.wait().unwrap();
    assert!(exit.success(), "daemon exited with {exit}");
}

fn wait_until<F: FnMut() -> bool>(label: &str, timeout: Duration, mut check: F, logs: &[&Path]) {
    let deadline = Instant::now() + timeout;
    loop {
        if check() {
            return;
        }
        if Instant::now() >= deadline {
            let mut details = String::new();
            for path in logs {
                let text = fs::read_to_string(path).unwrap_or_default();
                details.push_str(&format!("\n--- {} ---\n{text}", path.display()));
            }
            panic!("timed out waiting for {label}{details}");
        }
        thread::sleep(Duration::from_millis(50));
    }
}

fn restart_requested(env: &TestEnv) -> bool {
    fs::read_to_string(&env.restart_log)
        .is_ok_and(|text| text.lines().any(|line| line == RESTART_COMMAND))
}

struct MockSniBus {
    child: Child,
    address: String,
    registrations: Arc<Mutex<Vec<std::collections::BTreeMap<String, SniValue>>>>,
}

impl MockSniBus {
    fn start_and_auto_activate() -> Option<Self> {
        use std::io::BufReader;
        let mut child = Command::new("dbus-daemon")
            .args(["--session", "--nofork", "--print-address=1"])
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .ok()?;
        let stdout = child.stdout.take()?;
        let mut line = String::new();
        std::io::BufRead::read_line(&mut BufReader::new(stdout), &mut line).ok()?;
        let address = line.trim().to_owned();
        if address.is_empty() {
            let _ = child.kill();
            let _ = child.wait();
            return None;
        }
        let mut watcher = DbusConnection::connect(Some(&address)).ok()?;
        watcher.hello().ok()?;
        if !matches!(watcher.request_name(WATCHER_DEST), Ok(1 | 4)) {
            let _ = child.kill();
            let _ = child.wait();
            return None;
        }
        let registrations = Arc::new(Mutex::new(Vec::new()));
        let regs_srv = Arc::clone(&registrations);
        thread::spawn(move || {
            while let Ok(msg) = watcher.next_message() {
                if msg.msg_type != MSG_METHOD_CALL
                    || msg.member.as_deref() != Some("RegisterStatusNotifierItem")
                {
                    continue;
                }
                let Some(service) = decode_string(&msg.body, msg.little_endian) else {
                    continue;
                };
                let _ = watcher.send_method_return(msg.sender.as_deref(), msg.serial, None, &[]);
                if let Ok(reply) = watcher.call_method(
                    &service,
                    SNI_PATH,
                    PROPERTIES_IFACE,
                    "GetAll",
                    Some("s"),
                    &encode_string(SNI_IFACE),
                ) && let Some(props) = decode_properties_dict(&reply.body, reply.little_endian)
                {
                    regs_srv.lock().unwrap().push(props);
                }
                // Simulate left click on the taskbar tray icon.
                let _ = watcher.call_method(
                    &service,
                    SNI_PATH,
                    SNI_IFACE,
                    "Activate",
                    Some("ii"),
                    &encode_i32_pair(0, 0),
                );
            }
        });
        Some(Self {
            child,
            address,
            registrations,
        })
    }

    fn registration_count(&self) -> usize {
        self.registrations.lock().unwrap().len()
    }
}

impl Drop for MockSniBus {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

fn spawn_daemon_with_bus(
    env: &TestEnv,
    exe: &Path,
    apps: &Path,
    install_dir: &Path,
    bus_address: &str,
) -> DaemonGuard {
    let apps_arg = apps.to_string_lossy().into_owned();
    let install_arg = install_dir.to_string_lossy().into_owned();
    let mut command = Command::new(exe);
    command.args([
        "daemon",
        "--repo",
        REPO,
        "--apps-root",
        &apps_arg,
        "--install-dir",
        &install_arg,
        "--skip-release-check",
    ]);
    env.apply(&mut command);
    command.env("DBUS_SESSION_BUS_ADDRESS", bus_address);
    let child = command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .expect("spawn installer daemon");
    DaemonGuard { child }
}

fn assert_restart_tray_icon(env: &TestEnv, bus: &MockSniBus) {
    let restart_text = fs::read_to_string(&env.restart_log).expect("restart log");
    assert!(
        restart_text.lines().any(|line| line == RESTART_COMMAND),
        "restart action was not invoked:\n{restart_text}"
    );
    assert!(
        !env.notify_log.exists(),
        "restart prompt must use a tray icon instead of notify-send"
    );
    let regs = bus.registrations.lock().unwrap();
    assert_eq!(regs.len(), 1, "expected one restart tray icon, got {regs:?}");
    let props = &regs[0];
    assert_eq!(props.get("Status"), Some(&SniValue::Str("Active".to_owned())));
    assert_eq!(props.get("ItemIsMenu"), Some(&SniValue::Bool(false)));
    assert_eq!(props.get("Menu"), Some(&SniValue::Str("/".to_owned())));
    assert_eq!(
        props.get("IconName"),
        Some(&SniValue::Str(INSTALLER_ICON_NAME.to_owned()))
    );
    let Some(SniValue::Str(icon_theme_path)) = props.get("IconThemePath") else {
        panic!("missing IconThemePath property: {props:?}");
    };
    let icon_path = Path::new(icon_theme_path).join(format!("{INSTALLER_ICON_NAME}.svg"));
    assert_eq!(
        fs::read(&icon_path).expect("tray icon SVG file"),
        INSTALLER_ICON_SVG
    );
    assert_eq!(
        props.get("ToolTip"),
        Some(&SniValue::ToolTip {
            icon: INSTALLER_ICON_NAME.to_owned(),
            title: "CommonUI Apps".to_owned(),
            body: PLASMASHELL_RESTART_BODY.to_owned(),
        })
    );
}

fn spawn_mock_server<F>(max_requests: usize, handler: F) -> String
where
    F: Fn(&str) -> (u16, Vec<(String, String)>, Vec<u8>) + Send + 'static,
{
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    thread::spawn(move || {
        for _ in 0..max_requests {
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
            let (status, headers, body) = handler(path);
            let mut head = format!(
                "HTTP/1.1 {status} OK\r\nContent-Length: {}\r\nConnection: close\r\n",
                body.len()
            );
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

fn create_payload_tarball(
    work: &Path,
    revision: &str,
    setup_symlinks: &[u8],
    widget_qml: &str,
) -> Vec<u8> {
    let src = work.join("payload-src");
    let _ = fs::remove_dir_all(&src);
    fs::create_dir_all(&src).unwrap();
    write_file(&src.join("release-components.json"), sample_manifest());
    write_file(&src.join("scripts/setup_symlinks.py"), setup_symlinks);
    write_file(
        &src.join("plasmoids/org.example.widget/metadata.json"),
        json!({"KPlugin": {"Id": "org.example.widget"}}).to_string(),
    );
    write_file(
        &src.join("plasmoids/org.example.widget/contents/ui/main.qml"),
        widget_qml,
    );
    write_file(&src.join("BUILD_REVISION"), format!("{revision}\n"));
    let tar_out = work.join("payload.tar.gz");
    let status = Command::new("tar")
        .args(["-C", src.to_str().unwrap(), "-czf", tar_out.to_str().unwrap(), "."])
        .status()
        .expect("build payload tarball");
    assert!(status.success());
    let bytes = fs::read(&tar_out).unwrap();
    let _ = fs::remove_file(&tar_out);
    let _ = fs::remove_dir_all(&src);
    bytes
}

#[test]
fn changed_widget_source_is_updated_and_requests_plasmashell_restart() {
    let Some(sni_bus) = MockSniBus::start_and_auto_activate() else {
        eprintln!("skipping widget tray restart test: dbus-daemon unavailable");
        return;
    };
    let roots = TempTree::new("update");
    let TestPaths {
        env,
        apps,
        install_dir,
    } = setup_test_paths(&roots.0);
    // Treat the synthetic source tree as a checkout so the daemon leaves
    // payload reconciliation alone.
    fs::create_dir_all(apps.join(".git")).unwrap();

    let repo_root = Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap();
    write_file(
        &apps.join("scripts/setup_symlinks.py"),
        fs::read(repo_root.join("scripts/setup_symlinks.py")).unwrap(),
    );
    write_file(&apps.join("release-components.json"), sample_manifest());
    let package = apps.join("plasmoids/org.example.widget");
    write_file(
        &package.join("metadata.json"),
        json!({"KPlugin": {"Id": "org.example.widget"}}).to_string(),
    );
    let main_qml = package.join("contents/ui/main.qml");
    write_file(&main_qml, "Item { property int step: 1 }\n");

    let initial = setup_plasmoids(&apps, &env.data_home, &env.config_home, false, &[], None)
        .unwrap();
    assert!(initial.updated, "{}", initial.message);
    let widget_link = env.data_home.join("plasma/plasmoids/org.example.widget");
    assert_eq!(
        fs::canonicalize(&widget_link).unwrap(),
        fs::canonicalize(&package).unwrap()
    );
    install_fake_desktop_tools(&env);

    let exe = Path::new(env!("CARGO_BIN_EXE_commonui-installer"));
    let log_path = env
        .data_home
        .join("commonui-apps-launcher")
        .join("installer.log");
    let mut daemon = spawn_daemon_with_bus(&env, exe, &apps, &install_dir, &sni_bus.address);

    let status_json = || -> Option<Value> {
        let output = env.cli(exe, &["status"]);
        if !output.status.success() {
            return None;
        }
        serde_json::from_slice(&output.stdout).ok()
    };
    wait_until(
        "daemon ready with healthy widget links",
        Duration::from_secs(20),
        || {
            status_json().is_some_and(|value| {
                value.get("ok").and_then(Value::as_bool) == Some(true)
                    && value.get("busy").and_then(Value::as_bool) == Some(false)
            }) && inspect_plasmoids(&apps, &env.data_home, &env.config_home, &[], None)
                .is_ok_and(|status| status.healthy)
        },
        &[&log_path],
    );
    assert!(
        !env.notify_log.exists() && sni_bus.registration_count() == 0,
        "unchanged widgets must not request a restart"
    );

    write_file(&main_qml, "Item { property int step: 2 }\n");
    let refresh = env.cli(exe, &["refresh"]);
    assert!(
        refresh.status.success(),
        "refresh failed: {}",
        String::from_utf8_lossy(&refresh.stderr)
    );
    wait_until(
        "widget update restart tray icon and action",
        Duration::from_secs(20),
        || restart_requested(&env),
        &[&log_path, &env.notify_log, &env.restart_log],
    );
    assert_restart_tray_icon(&env, &sni_bus);
    assert_eq!(
        fs::canonicalize(&widget_link).unwrap(),
        fs::canonicalize(&package).unwrap()
    );
    let post_update =
        inspect_plasmoids(&apps, &env.data_home, &env.config_home, &[], None).unwrap();
    assert!(post_update.healthy, "{}", post_update.summary);
    stop_daemon(&env, exe, &mut daemon);
}

#[test]
fn self_update_payload_replacement_updates_changed_widget_and_notifies() {
    let Some(sni_bus) = MockSniBus::start_and_auto_activate() else {
        eprintln!("skipping self-update tray restart test: dbus-daemon unavailable");
        return;
    };
    let roots = TempTree::new("self-update");
    let TestPaths {
        env,
        apps: _,
        install_dir,
    } = setup_test_paths(&roots.0);
    let repo_root = Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap();
    let setup_symlinks = fs::read(repo_root.join("scripts/setup_symlinks.py")).unwrap();

    let payload_dir = env.data_home.join("commonui-installer");
    let old_revision = "a".repeat(40);
    let new_revision = "b".repeat(40);
    write_file(&payload_dir.join("release-components.json"), sample_manifest());
    write_file(&payload_dir.join("scripts/setup_symlinks.py"), &setup_symlinks);
    write_file(&payload_dir.join("BUILD_REVISION"), format!("{old_revision}\n"));
    write_file(
        &payload_dir.join("plasmoids/org.example.widget/metadata.json"),
        json!({"KPlugin": {"Id": "org.example.widget"}}).to_string(),
    );
    let payload_main_qml = payload_dir.join("plasmoids/org.example.widget/contents/ui/main.qml");
    write_file(&payload_main_qml, "Item { property int step: 1 }\n");
    write_file(
        &payload_dir.join("plasmoids/org.example.widget/obsolete.txt"),
        "removed in replacement payload\n",
    );

    let seeded =
        setup_plasmoids(&payload_dir, &env.data_home, &env.config_home, false, &[], None)
            .unwrap();
    assert!(seeded.updated, "{}", seeded.message);
    let widget_link = env.data_home.join("plasma/plasmoids/org.example.widget");
    assert_eq!(
        fs::canonicalize(&widget_link).unwrap(),
        fs::canonicalize(payload_dir.join("plasmoids/org.example.widget")).unwrap()
    );

    let new_widget_qml = "Item { property int step: 2; property bool fromUpdate: true }\n";
    let payload_tar = create_payload_tarball(
        &roots.0.join("payload-build"),
        &new_revision,
        &setup_symlinks,
        new_widget_qml,
    );
    let payload_digest = sha256_hex(&payload_tar);

    let real_binary = env!("CARGO_BIN_EXE_commonui-installer");
    let new_binary = format!(
        "#!/bin/sh\nif [ \"$1\" = \"--version\" ]; then\n  echo 'commonui-installer 0.1.9 ({new_revision})'\n  exit 0\nfi\nexec {} \"$@\"\n",
        shell_quote(real_binary)
    )
    .into_bytes();
    let binary_digest = sha256_hex(&new_binary);

    let target_exe = install_dir.join("commonui-installer");
    write_executable(
        &target_exe,
        "#!/bin/sh\necho 'commonui-installer 0.1.0 (old)'\n",
    );

    let release_body = serde_json::to_vec(&json!([{
        "tag_name": "commonui-installer-v0.1.9",
        "draft": false,
        "prerelease": false,
        "body": format!("Built from {new_revision}."),
        "assets": [
            {
                "name": DEFAULT_ASSET_NAME,
                "id": 100,
                "state": "uploaded",
                "digest": format!("sha256:{binary_digest}")
            },
            {
                "name": DEFAULT_PAYLOAD_ASSET_NAME,
                "id": 101,
                "state": "uploaded",
                "digest": format!("sha256:{payload_digest}")
            }
        ]
    }]))
    .unwrap();
    let release_path = format!("/repos/{REPO}/releases?");
    let binary_path = format!("/repos/{REPO}/releases/assets/100");
    let payload_path = format!("/repos/{REPO}/releases/assets/101");
    let release_for_srv = release_body.clone();
    let binary_for_srv = new_binary.clone();
    let payload_for_srv = payload_tar.clone();
    let base = spawn_mock_server(3, move |path| {
        if path.starts_with(&release_path) {
            (200, vec![], release_for_srv.clone())
        } else if path == binary_path {
            (200, vec![], binary_for_srv.clone())
        } else if path == payload_path {
            (200, vec![], payload_for_srv.clone())
        } else {
            (404, vec![], b"{}".to_vec())
        }
    });

    let client = GitHubClient::new(Duration::from_secs(5), Some(&env.data_home), false);
    client.set_token(None);
    let outcome = perform_self_update_with_api_root(
        &client,
        commonui_installer::self_update::SelfUpdateRequest {
            repo: REPO,
            data_home: &env.data_home,
            target_exe: &target_exe,
            asset_name: DEFAULT_ASSET_NAME,
            current_version: "0.1.0",
            api_root: &base,
            allow_any_link_host: true,
            force: false,
        },
    )
    .unwrap();
    match outcome {
        UpdateOutcome::Updated(release) => {
            assert_eq!(release.version_str, "0.1.9");
            assert!(release.payload.is_some());
        }
        other => panic!("expected Updated, got {other:?}"),
    }
    assert_eq!(fs::read(&target_exe).unwrap(), new_binary);
    assert_eq!(
        fs::read_to_string(payload_dir.join("BUILD_REVISION"))
            .unwrap()
            .trim(),
        new_revision
    );
    assert_eq!(
        fs::read_to_string(&payload_main_qml).unwrap(),
        new_widget_qml
    );
    assert!(
        fs::symlink_metadata(payload_dir.join("plasmoids/org.example.widget/obsolete.txt"))
            .is_err(),
        "self-update payload replacement must remove files from the previous payload"
    );
    let stale =
        inspect_plasmoids(&payload_dir, &env.data_home, &env.config_home, &[], None).unwrap();
    assert_eq!(stale.content_changed, vec!["org.example.widget".to_owned()]);
    assert!(stale.summary.contains("out of date"), "{}", stale.summary);

    install_fake_desktop_tools(&env);
    let log_path = env
        .data_home
        .join("commonui-apps-launcher")
        .join("installer.log");
    let mut daemon = spawn_daemon_with_bus(&env, &target_exe, &payload_dir, &install_dir, &sni_bus.address);
    wait_until(
        "self-updated widget restart tray icon and action",
        Duration::from_secs(20),
        || restart_requested(&env),
        &[&log_path, &env.notify_log, &env.restart_log],
    );
    assert_restart_tray_icon(&env, &sni_bus);
    assert_eq!(
        fs::canonicalize(&widget_link).unwrap(),
        fs::canonicalize(payload_dir.join("plasmoids/org.example.widget")).unwrap()
    );
    let healed =
        inspect_plasmoids(&payload_dir, &env.data_home, &env.config_home, &[], None).unwrap();
    assert!(healed.healthy, "{}", healed.summary);
    stop_daemon(&env, &target_exe, &mut daemon);
}

#[test]
fn daemon_polls_configured_github_api_and_self_updates_end_to_end() {
    let Some(sni_bus) = MockSniBus::start_and_auto_activate() else {
        eprintln!("skipping auto self-update tray restart test: dbus-daemon unavailable");
        return;
    };
    let roots = TempTree::new("daemon-auto-self-update");
    let TestPaths {
        env,
        apps: _,
        install_dir,
    } = setup_test_paths(&roots.0);
    let repo_root = Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap();
    let setup_symlinks = fs::read(repo_root.join("scripts/setup_symlinks.py")).unwrap();
    save_login_update_check(&config_path(&env.data_home), true).unwrap();

    let payload_dir = env.data_home.join("commonui-installer");
    let old_revision = "a".repeat(40);
    let new_revision = "b".repeat(40);
    write_file(&payload_dir.join("release-components.json"), sample_manifest());
    write_file(&payload_dir.join("scripts/setup_symlinks.py"), &setup_symlinks);
    write_file(&payload_dir.join("BUILD_REVISION"), format!("{old_revision}\n"));
    write_file(
        &payload_dir.join("plasmoids/org.example.widget/metadata.json"),
        json!({"KPlugin": {"Id": "org.example.widget"}}).to_string(),
    );
    let payload_main_qml = payload_dir.join("plasmoids/org.example.widget/contents/ui/main.qml");
    write_file(&payload_main_qml, "Item { property int step: 1 }\n");
    let seeded =
        setup_plasmoids(&payload_dir, &env.data_home, &env.config_home, false, &[], None)
            .unwrap();
    assert!(seeded.updated, "{}", seeded.message);
    let widget_link = env.data_home.join("plasma/plasmoids/org.example.widget");

    let new_widget_qml = "Item { property int step: 2; property bool fromAutoUpdate: true }\n";
    let payload_tar = create_payload_tarball(
        &roots.0.join("payload-build"),
        &new_revision,
        &setup_symlinks,
        new_widget_qml,
    );
    let payload_digest = sha256_hex(&payload_tar);

    let real_binary = env!("CARGO_BIN_EXE_commonui-installer");
    let new_binary = format!(
        "#!/bin/sh\nif [ \"$1\" = \"--version\" ]; then\n  echo 'commonui-installer 0.1.9 ({new_revision})'\n  exit 0\nfi\nexec {} \"$@\"\n",
        shell_quote(real_binary)
    )
    .into_bytes();
    let binary_digest = sha256_hex(&new_binary);
    let initial_exe = install_dir.join("commonui-installer");
    fs::copy(real_binary, &initial_exe).unwrap();
    fs::set_permissions(&initial_exe, fs::Permissions::from_mode(0o755)).unwrap();

    let release_body = serde_json::to_vec(&json!([{
        "tag_name": "commonui-installer-v0.1.9",
        "draft": false,
        "prerelease": false,
        "body": format!("Built from {new_revision}."),
        "assets": [
            {
                "name": DEFAULT_ASSET_NAME,
                "id": 100,
                "state": "uploaded",
                "digest": format!("sha256:{binary_digest}")
            },
            {
                "name": DEFAULT_PAYLOAD_ASSET_NAME,
                "id": 101,
                "state": "uploaded",
                "digest": format!("sha256:{payload_digest}")
            }
        ]
    }]))
    .unwrap();
    let manifest_body = serde_json::to_vec(&json!({
        "encoding": "base64",
        "content": base64_encode(sample_manifest().as_bytes()),
    }))
    .unwrap();
    let head_body = serde_json::to_vec(&json!({"sha": "c".repeat(40)})).unwrap();
    let workflow_runs_body = br#"{"workflow_runs":[]}"#.to_vec();

    let release_list_path = format!("/repos/{DEFAULT_REPO}/releases?per_page=100&page=1");
    let release_page2_path = format!("/repos/{DEFAULT_REPO}/releases?per_page=100&page=2");
    let binary_path = format!("/repos/{DEFAULT_REPO}/releases/assets/100");
    let payload_path = format!("/repos/{DEFAULT_REPO}/releases/assets/101");
    let head_path = format!("/repos/{DEFAULT_REPO}/commits/main");
    let manifest_path = format!("/repos/{DEFAULT_REPO}/contents/release-components.json");
    let workflow_runs_path =
        format!("/repos/{DEFAULT_REPO}/actions/workflows/release.yml/runs?branch=main&per_page=20");

    let release_calls = Arc::new(Mutex::new(0usize));
    let page2_calls = Arc::new(Mutex::new(0usize));
    let requests = Arc::new(Mutex::new(Vec::<String>::new()));
    let base_slot = Arc::new(OnceLock::<String>::new());
    let release_calls_srv = Arc::clone(&release_calls);
    let page2_calls_srv = Arc::clone(&page2_calls);
    let requests_srv = Arc::clone(&requests);
    let base_slot_srv = Arc::clone(&base_slot);
    let release_list_for_srv = release_list_path.clone();
    let release_page2_for_srv = release_page2_path.clone();
    let binary_for_srv = binary_path.clone();
    let payload_for_srv = payload_path.clone();
    let head_for_srv = head_path.clone();
    let manifest_for_srv = manifest_path.clone();
    let workflow_for_srv = workflow_runs_path.clone();
    let new_binary_for_srv = new_binary.clone();
    let base = spawn_mock_server(32, move |path| {
        requests_srv.lock().unwrap().push(path.to_owned());
        if path == release_list_for_srv {
            *release_calls_srv.lock().unwrap() += 1;
            let base = base_slot_srv.get().expect("mock base URL initialized").clone();
            let next_url = format!(
                "{base}/repos/{DEFAULT_REPO}/releases?per_page=100&page=2"
            );
            return (
                200,
                vec![("Link".to_owned(), format!("<{next_url}>; rel=\"next\""))],
                b"[]".to_vec(),
            );
        }
        if path == release_page2_for_srv {
            let mut calls = page2_calls_srv.lock().unwrap();
            *calls += 1;
            if *calls == 1 {
                return (200, vec![], release_body.clone());
            }
            return (200, vec![], b"[]".to_vec());
        }
        if path == binary_for_srv {
            return (200, vec![], new_binary_for_srv.clone());
        }
        if path == payload_for_srv {
            return (200, vec![], payload_tar.clone());
        }
        if path == head_for_srv {
            return (200, vec![], head_body.clone());
        }
        if path == manifest_for_srv {
            return (200, vec![], manifest_body.clone());
        }
        if path == workflow_for_srv {
            return (200, vec![], workflow_runs_body.clone());
        }
        (404, vec![], b"{}".to_vec())
    });
    base_slot.set(base.clone()).unwrap();

    install_fake_desktop_tools(&env);
    let log_path = env
        .data_home
        .join("commonui-apps-launcher")
        .join("installer.log");
    let apps_arg = payload_dir.to_string_lossy().into_owned();
    let install_arg = install_dir.to_string_lossy().into_owned();
    let mut command = Command::new(&initial_exe);
    command.args([
        "daemon",
        "--github-api-base",
        &base,
        "--apps-root",
        &apps_arg,
        "--install-dir",
        &install_arg,
    ]);
    env.apply(&mut command);
    command.env("DBUS_SESSION_BUS_ADDRESS", &sni_bus.address);
    let child = command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .expect("spawn auto-updating daemon");
    let mut daemon = DaemonGuard { child };

    wait_until(
        "daemon automatic self-update and post-reexec release poll",
        Duration::from_secs(30),
        || {
            let binary_updated = fs::read(&initial_exe).ok().as_deref() == Some(new_binary.as_slice());
            let payload_updated = fs::read_to_string(payload_dir.join("BUILD_REVISION"))
                .ok()
                .is_some_and(|text| text.trim() == new_revision);
            let polled = {
                let seen = requests.lock().unwrap();
                seen.iter().any(|p| p == &head_path)
                    && seen.iter().any(|p| p == &manifest_path)
                    && seen.iter().any(|p| p == &workflow_runs_path)
            };
            binary_updated && payload_updated && restart_requested(&env) && polled
        },
        &[&log_path, &env.notify_log, &env.restart_log],
    );
    assert_restart_tray_icon(&env, &sni_bus);
    let autostart = env
        .config_home
        .join("autostart/commonui-installer-update-check.desktop");
    let autostart_text = fs::read_to_string(&autostart).expect("login update autostart");
    assert!(autostart_text.contains("--github-api-base"), "{autostart_text}");
    assert!(autostart_text.contains(&base), "{autostart_text}");
    assert_eq!(fs::read(&initial_exe).unwrap(), new_binary);
    assert_eq!(
        fs::read_to_string(payload_dir.join("BUILD_REVISION"))
            .unwrap()
            .trim(),
        new_revision
    );
    assert_eq!(fs::read_to_string(&payload_main_qml).unwrap(), new_widget_qml);
    assert_eq!(
        fs::canonicalize(&widget_link).unwrap(),
        fs::canonicalize(payload_dir.join("plasmoids/org.example.widget")).unwrap()
    );
    let healed =
        inspect_plasmoids(&payload_dir, &env.data_home, &env.config_home, &[], None).unwrap();
    assert!(healed.healthy, "{}", healed.summary);
    let seen = requests.lock().unwrap().clone();
    for expected in [
        &release_list_path,
        &release_page2_path,
        &binary_path,
        &payload_path,
        &head_path,
        &manifest_path,
    ] {
        assert!(
            seen.iter().any(|path| path == expected),
            "configured GitHub API base did not receive {expected}: {seen:?}"
        );
    }
    assert!(*release_calls.lock().unwrap() >= 2);
    assert!(*page2_calls.lock().unwrap() >= 2);

    let mut stop_command = Command::new(&initial_exe);
    stop_command.arg("stop");
    env.apply(&mut stop_command);
    let stop = stop_command.output().expect("stop daemon");
    assert!(
        stop.status.success(),
        "stop failed: {}",
        String::from_utf8_lossy(&stop.stderr)
    );
    let exit = daemon.child.wait().unwrap();
    assert!(exit.success(), "daemon exited with {exit}");
}

#[test]
fn daemon_refresh_repairs_service_dropins_and_failed_units() {
    let roots = TempTree::new("service-heal");
    let TestPaths {
        env,
        apps,
        install_dir,
    } = setup_test_paths(&roots.0);
    fs::create_dir_all(apps.join(".git")).unwrap();

    let repo_root = Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap();
    write_file(
        &apps.join("scripts/setup_symlinks.py"),
        fs::read(repo_root.join("scripts/setup_symlinks.py")).unwrap(),
    );
    write_file(&apps.join("release-components.json"), sample_manifest());
    let package = apps.join("plasmoids/org.example.widget");
    write_file(
        &package.join("metadata.json"),
        json!({"KPlugin": {"Id": "org.example.widget"}}).to_string(),
    );
    write_file(
        &package.join("contents/ui/main.qml"),
        "Item { property int step: 1 }\n",
    );
    let initial = setup_plasmoids(&apps, &env.data_home, &env.config_home, false, &[], None)
        .unwrap();
    assert!(initial.updated, "{}", initial.message);

    let private_repo = roots.0.join("private-repo");
    let sync_repo = roots.0.join("sync-repo");
    fs::create_dir_all(&private_repo).unwrap();
    fs::create_dir_all(&sync_repo).unwrap();
    save_config(
        &config_path(&env.data_home),
        private_repo.to_str().unwrap(),
        sync_repo.to_str().unwrap(),
        "",
        Some(false),
    )
    .unwrap();

    install_fake_desktop_tools(&env);
    write_executable(
        &env.fake_bin.join("systemctl"),
        r#"#!/bin/sh
base="$(dirname "$FAKE_RESTART_LOG")"
printf '%s\n' "$*" >> "$base/systemctl.log"
if [ "$1" = "--user" ] && [ "$2" = "show" ]; then
    printf '0123456789abcdef0123456789abcdef\n'
    exit 0
fi
if [ "$1" = "--user" ] && [ "$2" = "restart" ] && [ "$3" = "plasma-plasmashell.service" ] && [ -n "$FAKE_RESTART_LOG" ]; then
    printf '%s\n' "$*" >> "$FAKE_RESTART_LOG"
    exit 0
fi
if [ "$1" = "--user" ] && [ "$2" = "is-active" ] && [ -n "$3" ]; then
    if [ -f "$base/failed-units" ] && grep -qx "$3" "$base/failed-units" 2>/dev/null; then
        printf 'failed\n'
        exit 3
    fi
    printf 'active\n'
    exit 0
fi
if [ "$1" = "--user" ] && [ "$2" = "restart" ] && [ -n "$3" ] && [ -f "$base/failed-units" ]; then
    grep -vx "$3" "$base/failed-units" > "$base/failed-units.next" 2>/dev/null || true
    mv -f "$base/failed-units.next" "$base/failed-units" 2>/dev/null || true
fi
exit 0
"#,
    );

    let exe = Path::new(env!("CARGO_BIN_EXE_commonui-installer"));
    let log_path = env
        .data_home
        .join("commonui-apps-launcher")
        .join("installer.log");
    let systemctl_log = roots.0.join("systemctl.log");
    let failed_units = roots.0.join("failed-units");
    let watchlist_dropin = env
        .config_home
        .join("systemd/user/watchlistd.service.d")
        .join(SERVICE_DROPIN_NAME);
    let watchers_dropin = env
        .config_home
        .join("systemd/user/watchers.service.d")
        .join(SERVICE_DROPIN_NAME);
    let status_json = || -> Option<Value> {
        let output = env.cli(exe, &["status"]);
        if !output.status.success() {
            return None;
        }
        serde_json::from_slice(&output.stdout).ok()
    };
    let mut daemon = spawn_daemon(&env, exe, &apps, &install_dir);
    wait_until(
        "daemon ready with service drop-ins",
        Duration::from_secs(20),
        || {
            status_json().is_some_and(|value| {
                value.get("ok").and_then(Value::as_bool) == Some(true)
                    && value.get("busy").and_then(Value::as_bool) == Some(false)
            }) && watchlist_dropin.is_file()
                && watchers_dropin.is_file()
        },
        &[&log_path],
    );
    let watchlist_original = fs::read(&watchlist_dropin).unwrap();
    let watchers_original = fs::read(&watchers_dropin).unwrap();
    assert!(
        String::from_utf8_lossy(&watchlist_original)
            .contains(private_repo.to_str().unwrap()),
        "drop-in should preserve configured repository path"
    );

    // Deleting one drop-in, corrupting another, and failing a managed unit must
    // all be repaired by a plain refresh without restarting the daemon.
    fs::remove_file(&watchlist_dropin).unwrap();
    write_file(&watchers_dropin, "[Service]\nEnvironment=\"WRONG=1\"\n");
    write_file(&failed_units, "watchers.service\n");
    let refresh = env.cli(exe, &["refresh"]);
    assert!(
        refresh.status.success(),
        "refresh failed: {}",
        String::from_utf8_lossy(&refresh.stderr)
    );
    wait_until(
        "damaged drop-ins restored and failed watchers restarted",
        Duration::from_secs(20),
        || {
            fs::read(&watchlist_dropin).ok().as_deref()
                == Some(watchlist_original.as_slice())
                && fs::read(&watchers_dropin).ok().as_deref()
                    == Some(watchers_original.as_slice())
                && fs::read_to_string(&systemctl_log)
                    .is_ok_and(|log| log.contains("--user restart watchers.service"))
                && status_json().is_some_and(|value| {
                    value.get("busy").and_then(Value::as_bool) == Some(false)
                })
        },
        &[&log_path],
    );
    let calls = fs::read_to_string(&systemctl_log).unwrap_or_default();
    assert!(calls.contains("--user reset-failed watchers.service"), "{calls}");
    assert_eq!(
        fs::symlink_metadata(&watchlist_dropin)
            .unwrap()
            .permissions()
            .mode()
            & 0o777,
        0o600
    );

    // With drop-ins already current, a subsequently failed unit is still healed
    // by the periodic/refresh self-heal path.
    write_file(&failed_units, "watchers.service\n");
    let before = fs::read_to_string(&systemctl_log).unwrap_or_default();
    let refresh = env.cli(exe, &["refresh"]);
    assert!(
        refresh.status.success(),
        "second refresh failed: {}",
        String::from_utf8_lossy(&refresh.stderr)
    );
    wait_until(
        "failed managed unit self-healed without drop-in changes",
        Duration::from_secs(20),
        || {
            let log = fs::read_to_string(&systemctl_log).unwrap_or_default();
            let new_calls = log.strip_prefix(&before).unwrap_or(&log);
            new_calls.contains("--user reset-failed watchers.service")
                && new_calls.contains("--user restart watchers.service")
                && !new_calls.contains("restart watchlistd.service")
                && status_json().is_some_and(|value| {
                    value.get("busy").and_then(Value::as_bool) == Some(false)
                        && value
                            .get("last_status")
                            .and_then(Value::as_str)
                            .is_some_and(|status| {
                                status.contains("Restarted failed service(s): watchers.service.")
                            })
                })
        },
        &[&log_path],
    );
    assert_eq!(fs::read(&watchlist_dropin).unwrap(), watchlist_original);
    assert_eq!(fs::read(&watchers_dropin).unwrap(), watchers_original);
    stop_daemon(&env, exe, &mut daemon);
}

#[test]
fn install_self_cli_uses_configured_github_api_base() {
    let roots = TempTree::new("install-self-cli");
    let TestPaths {
        env,
        apps: _,
        install_dir,
    } = setup_test_paths(&roots.0);
    let repo_root = Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap();
    let setup_symlinks = fs::read(repo_root.join("scripts/setup_symlinks.py")).unwrap();
    let new_revision = "d".repeat(40);
    let new_widget_qml = "Item { property bool installedViaCliBase: true }\n";
    let payload_tar = create_payload_tarball(
        &roots.0.join("payload-build"),
        &new_revision,
        &setup_symlinks,
        new_widget_qml,
    );
    let payload_digest = sha256_hex(&payload_tar);

    let real_binary = env!("CARGO_BIN_EXE_commonui-installer");
    let new_binary = format!(
        "#!/bin/sh\nif [ \"$1\" = \"--version\" ]; then\n  echo 'commonui-installer 0.1.9 ({new_revision})'\n  exit 0\nfi\nexec {} \"$@\"\n",
        shell_quote(real_binary)
    )
    .into_bytes();
    let binary_digest = sha256_hex(&new_binary);

    let release_body = serde_json::to_vec(&json!([{
        "tag_name": "commonui-installer-v0.1.9",
        "draft": false,
        "prerelease": false,
        "body": format!("Built from {new_revision}."),
        "assets": [
            {
                "name": DEFAULT_ASSET_NAME,
                "id": 200,
                "state": "uploaded",
                "digest": format!("sha256:{binary_digest}")
            },
            {
                "name": DEFAULT_PAYLOAD_ASSET_NAME,
                "id": 201,
                "state": "uploaded",
                "digest": format!("sha256:{payload_digest}")
            }
        ]
    }]))
    .unwrap();
    let release_list_path = format!("/repos/{REPO}/releases?per_page=100&page=1");
    let binary_path = format!("/repos/{REPO}/releases/assets/200");
    let payload_path = format!("/repos/{REPO}/releases/assets/201");
    let requests = Arc::new(Mutex::new(Vec::<String>::new()));
    let requests_srv = Arc::clone(&requests);
    let release_list_for_srv = release_list_path.clone();
    let binary_for_srv = binary_path.clone();
    let payload_for_srv = payload_path.clone();
    let new_binary_for_srv = new_binary.clone();
    let base = spawn_mock_server(8, move |path| {
        requests_srv.lock().unwrap().push(path.to_owned());
        if path == release_list_for_srv {
            return (200, vec![], release_body.clone());
        }
        if path == binary_for_srv {
            return (200, vec![], new_binary_for_srv.clone());
        }
        if path == payload_for_srv {
            return (200, vec![], payload_tar.clone());
        }
        (404, vec![], b"{}".to_vec())
    });

    let data_arg = env.data_home.to_string_lossy().into_owned();
    let install_arg = install_dir.to_string_lossy().into_owned();
    let mut command = Command::new(real_binary);
    command.args([
        "install-self",
        "--github-api-base",
        &base,
        "--repo",
        REPO,
        "--data-home",
        &data_arg,
        "--install-dir",
        &install_arg,
        "--no-systemd",
    ]);
    env.apply(&mut command);
    let output = command.output().expect("run install-self CLI");
    assert!(
        output.status.success(),
        "install-self failed: {}",
        String::from_utf8_lossy(&output.stderr)
    );

    let target_exe = install_dir.join("commonui-installer");
    assert_eq!(fs::read(&target_exe).unwrap(), new_binary);
    let payload_dir = env.data_home.join("commonui-installer");
    assert_eq!(
        fs::read_to_string(payload_dir.join("BUILD_REVISION"))
            .unwrap()
            .trim(),
        new_revision
    );
    assert_eq!(
        fs::read_to_string(payload_dir.join("plasmoids/org.example.widget/contents/ui/main.qml"))
            .unwrap(),
        new_widget_qml
    );
    let seen = requests.lock().unwrap().clone();
    for expected in [&release_list_path, &binary_path, &payload_path] {
        assert!(
            seen.iter().any(|path| path == expected),
            "configured GitHub API base did not receive {expected}: {seen:?}"
        );
    }
}
