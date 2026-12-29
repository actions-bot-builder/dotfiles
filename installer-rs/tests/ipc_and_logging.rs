use commonui_installer::FileLock;
use commonui_installer::ipc::{IpcEndpoints, SingleInstance};
use commonui_installer::logging::{InstallerLog, MAX_LOG_BYTES};
use commonui_installer::parse_iso_timestamp;
use serde_json::Value;
use std::fs;
use std::io::Write;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::os::unix::io::AsRawFd;
use std::os::unix::net::UnixListener;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::mpsc;
use std::thread;
use std::time::{Duration, Instant};

static SEQ: AtomicU64 = AtomicU64::new(0);
struct TempDir(PathBuf);
impl TempDir {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!("commonui-ipc-test-{name}-{}-{}", std::process::id(), SEQ.fetch_add(1, Ordering::Relaxed)));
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
fn installer_log_enforces_private_mode_rotation_symlink_guard_and_filtering() {
    let tmp = TempDir::new("log");
    let path = tmp.0.join("installer.log");
    let log = InstallerLog::with_echo(&path, false);
    log.write("error", "install failed\nrelease stderr");
    assert_eq!(fs::metadata(&path).unwrap().permissions().mode() & 0o777, 0o600);
    assert!(log.read_all().contains("ERROR") && log.read_all().contains("release stderr"));

    let now = parse_iso_timestamp("2026-12-24T16:00:00+01:00", 3600).unwrap();
    fs::write(&path, "2026-12-23T10:00:00+01:00 INFO    old entry\nold cont\n2026-12-24T02:00:00Z WARNING 13h old\n2026-12-24T10:00:00+01:00 ERROR   recent entry\nrecent cont\n").unwrap();
    let recent12 = log.read_recent(12, Some(now)).unwrap();
    assert!(!recent12.contains("old entry") && !recent12.contains("old cont") && !recent12.contains("13h old"));
    assert!(recent12.contains("recent entry") && recent12.contains("recent cont"));
    assert!(log.read_recent(24, Some(now)).unwrap().contains("13h old"));
    assert!(log.read_recent(-1, Some(now)).is_err());

    // Rotation at MAX_LOG_BYTES.
    fs::write(&path, vec![b'x'; MAX_LOG_BYTES as usize - 2]).unwrap();
    log.write("INFO", "rotate");
    assert!(tmp.0.join("installer.log.1").is_file());
    assert!(log.read_all().contains("rotate"));

    // Symlink read refusal.
    let outside = tmp.0.join("outside.log");
    fs::write(&outside, "secret\n").unwrap();
    let linked = tmp.0.join("linked.log");
    symlink(&outside, &linked).unwrap();
    let sym_log = InstallerLog::with_echo(&linked, false);
    assert!(sym_log.read_all().contains("Refusing to read installer log symlink"));
}

#[test]
fn single_instance_ipc_round_trip_and_reacquire() {
    let tmp = TempDir::new("ipc");
    let endpoints = IpcEndpoints {
        socket_path: tmp.0.join("inst.sock"),
        lock_path: tmp.0.join("inst.lock"),
    };
    let mut primary = SingleInstance::acquire(&endpoints).unwrap();
    assert!(primary.is_primary);
    let secondary = SingleInstance::acquire(&endpoints).unwrap();
    assert!(!secondary.is_primary);

    let sock = endpoints.socket_path.clone();
    let client = thread::spawn(move || SingleInstance::send_request(&sock, "sync-all", None));

    let mut received = None;
    for _ in 0..40 {
        if let Some((req, _arg, mut stream)) = primary.poll_request() {
            let _ = writeln!(stream, r#"{{"ok":true,"req":"{req}"}}"#);
            received = Some(req);
            break;
        }
        thread::sleep(std::time::Duration::from_millis(25));
    }
    assert_eq!(received.as_deref(), Some("sync-all"));
    assert!(client.join().unwrap().unwrap().contains("sync-all"));

    primary.release();
    let mut restarted = SingleInstance::acquire(&endpoints).unwrap();
    assert!(restarted.is_primary);
    restarted.release();
}

#[test]
fn instance_probe_uses_non_creating_shared_lock_and_rejects_symlinks() {
    let tmp = TempDir::new("probe");
    let missing_dir = tmp.0.join("absent");
    let endpoints = IpcEndpoints {
        socket_path: missing_dir.join("inst.sock"),
        lock_path: missing_dir.join("inst.lock"),
    };
    let start = Instant::now();
    assert!(SingleInstance::send_request_endpoints(&endpoints, "status", None).is_none());
    assert!(start.elapsed() < Duration::from_millis(500));
    assert!(!missing_dir.exists(), "probing an absent daemon must not create lock dirs or files");

    let lock_path = tmp.0.join("inst.lock");
    assert!(!FileLock::is_locked(&lock_path, "test lock").unwrap());
    let held = FileLock::try_acquire_exclusive(&lock_path, "test lock").unwrap().unwrap();
    assert!(FileLock::is_locked(&lock_path, "test lock").unwrap());
    drop(held);
    assert!(!FileLock::is_locked(&lock_path, "test lock").unwrap());

    let sym = tmp.0.join("sym.lock");
    symlink(&lock_path, &sym).unwrap();
    assert!(FileLock::is_locked(&sym, "test lock").is_err());
}

#[test]
fn single_instance_acquire_retries_past_transient_shared_probe_lock() {
    let tmp = TempDir::new("probe-race");
    let endpoints = IpcEndpoints {
        socket_path: tmp.0.join("inst.sock"),
        lock_path: tmp.0.join("inst.lock"),
    };
    let file = fs::OpenOptions::new()
        .create(true)
        .read(true)
        .write(true)
        .truncate(false)
        .open(&endpoints.lock_path)
        .unwrap();
    let (ready_tx, ready_rx) = mpsc::channel();
    let holder = thread::spawn(move || {
        assert_eq!(unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_SH | libc::LOCK_NB) }, 0);
        ready_tx.send(()).unwrap();
        thread::sleep(Duration::from_millis(50));
        drop(file);
    });
    ready_rx.recv().unwrap();

    let mut acquired = SingleInstance::acquire(&endpoints).unwrap();
    assert!(acquired.is_primary, "acquire must not fail when a transient LOCK_SH probe overlaps startup");
    holder.join().unwrap();
    acquired.release();
}

#[test]
fn send_request_endpoints_waits_for_daemon_holding_lock_before_socket_bind() {
    let tmp = TempDir::new("wait-bind");
    let endpoints = IpcEndpoints {
        socket_path: tmp.0.join("inst.sock"),
        lock_path: tmp.0.join("inst.lock"),
    };
    let _held = FileLock::try_acquire_exclusive(&endpoints.lock_path, "test lock").unwrap().unwrap();
    let sock = endpoints.socket_path.clone();
    let server = thread::spawn(move || {
        thread::sleep(Duration::from_millis(80));
        let listener = UnixListener::bind(&sock).unwrap();
        let (mut stream, _) = listener.accept().unwrap();
        let _ = writeln!(stream, r#"{{"ok":true,"ready":true}}"#);
    });

    let reply = SingleInstance::send_request_endpoints(&endpoints, "status", None);
    server.join().unwrap();
    assert!(reply.as_deref().is_some_and(|r| r.contains("\"ready\":true")), "got {reply:?}");
}

#[test]
fn packaging_files_match_version_sdk_floor_and_payload_contract() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let app_root = root.parent().unwrap();
    let version = fs::read_to_string(root.join("VERSION")).unwrap().trim().to_owned();
    let cargo = fs::read_to_string(root.join("Cargo.toml")).unwrap();
    assert!(cargo.contains(&format!("version = \"{version}\"")));

    let sdk_version = fs::read_to_string(app_root.join("commonui-sdk/VERSION"))
        .unwrap()
        .trim()
        .to_owned();
    assert!(sdk_version.starts_with("0.0."));
    let manifest: Value = serde_json::from_str(
        &fs::read_to_string(app_root.join("release-components.json")).unwrap(),
    )
    .unwrap();
    let sdk = manifest["components"]
        .as_array()
        .unwrap()
        .iter()
        .find(|component| component["id"].as_str() == Some("commonui-sdk"))
        .unwrap();
    assert_eq!(sdk["version"].as_str(), Some(format!("v{sdk_version}").as_str()));
    let sdk_pkgbuild = fs::read_to_string(app_root.join("commonui-sdk/PKGBUILD")).unwrap();
    assert!(
        sdk_pkgbuild
            .lines()
            .any(|line| line == format!("pkgver={sdk_version}")),
        "commonui-sdk/PKGBUILD pkgver disagrees with commonui-sdk/VERSION"
    );

    let pkgbuild = fs::read_to_string(root.join("PKGBUILD")).unwrap();
    assert!(pkgbuild.contains(&format!(
        "commonui-sdk>={sdk_version}: shared QML runtime for SDK-backed Plasma widgets"
    )));
    let depends = pkgbuild
        .lines()
        .find(|line| line.starts_with("depends=("))
        .unwrap();
    assert!(!depends.contains("commonui-sdk"));
    assert!(pkgbuild.contains("install_payload.py"));
    assert!(pkgbuild.contains("10-commonui-resilience.conf"));
    assert!(pkgbuild.contains("commonui-installer.service"));
    assert!(pkgbuild.contains("bash-completion/completions/commonui-installer"));
    assert!(pkgbuild.contains("dotfiles-sync-gate"));
    assert!(!pkgbuild.contains("'pyside6'"));

    let unit = fs::read_to_string(root.join("systemd/commonui-installer.service")).unwrap();
    assert!(unit.contains("ExecStart=%h/.local/bin/commonui-installer daemon"));
    assert!(unit.contains("Restart=on-failure"));
    let makefile = fs::read_to_string(root.join("Makefile")).unwrap();
    assert!(makefile.contains("install-payload"));
    assert!(makefile.contains("install_payload.py"));
    assert!(makefile.contains("install-completion"));
    assert!(makefile.contains("bash-completion/completions"));

    let workflow = fs::read_to_string(app_root.join(".github/workflows/installer-rs.yml")).unwrap();
    for required in [
        "\"release-components.json\"",
        "\"installer-rs/install_payload.py\"",
        "\"plasmoids/**\"",
        "\"plasmoids\"",
        "\"*/*.svg\"",
        "\"*/*.png\"",
        ":(glob)*/*.svg",
        ":(glob)*/*.png",
        "install_payload.py",
        "commonui-installer-latest",
    ] {
        assert!(workflow.contains(required), "installer workflow missing {required}");
    }
}

#[test]
fn installer_payload_script_copies_all_runtime_assets_without_symlinks() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let app_root = root.parent().unwrap().to_path_buf();
    let tmp = TempDir::new("payload-script");
    let dest = tmp.0.join("payload");
    let output = Command::new("python3")
        .arg(root.join("install_payload.py"))
        .arg(&app_root)
        .arg(&dest)
        .output()
        .unwrap();
    assert!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );

    for rel in [
        "release-components.json",
        "commonui-sdk.required",
        "mime/audioeditor-mue.xml",
        "scripts/app_release.py",
        "scripts/app_build.py",
        "scripts/dotfiles_sync_gate.py",
        "scripts/setup_symlinks.py",
        "scripts/check_commonui_sdk.py",
        "scripts/plasma_crash_guard.py",
        "scripts/ram-build-reaper.sh",
        "systemd/commonui-installer.service",
        "systemd/watchlistd.service",
        "systemd/watchers.service",
        "systemd/mytoolbox.service",
        "systemd/everything-search-hdd-indexer.service",
        "systemd/everything-search-hdd-indexer.timer",
        "systemd/plasma-plasmashell.service.d/10-commonui-resilience.conf",
    ] {
        let meta = fs::symlink_metadata(dest.join(rel))
            .unwrap_or_else(|err| panic!("missing payload file {rel}: {err}"));
        assert!(meta.file_type().is_file(), "{rel} must be a regular file");
    }
    assert_eq!(
        fs::read_to_string(dest.join("commonui-sdk.required"))
            .unwrap()
            .trim(),
        sdk_version(&app_root)
    );
    for script in [
        "app_release.py",
        "dotfiles_sync_gate.py",
        "setup_symlinks.py",
        "plasma_crash_guard.py",
        "ram-build-reaper.sh",
    ] {
        let mode = fs::metadata(dest.join("scripts").join(script))
            .unwrap()
            .permissions()
            .mode();
        assert_ne!(mode & 0o111, 0, "{script} must be executable");
    }
    for app in [
        "mymedia/mymedia.desktop",
        "mymedia/mpv-browser.desktop",
        "mymedia/television.svg",
        "musicplayer/musicplayer.desktop",
        "musicplayer/musicplayer.svg",
        "plasmoids/org.kde.plasma.eventcalendarfork/metadata.json",
        "plasmoids/org.kde.plasma.eventcalendarfork/contents/ui/main.qml",
    ] {
        assert!(dest.join(app).is_file(), "missing payload asset {app}");
    }
    assert!(
        fs::symlink_metadata(dest.join("plasmoids/org.kde.plasma.eventcalendarfork/tests"))
            .is_err(),
        "plasmoid tests must not be packaged into the installer payload"
    );
    assert!(fs::symlink_metadata(dest.join("plasmoids/common-ui")).is_err());

    let manifest: Value = serde_json::from_slice(
        &fs::read(dest.join("payload-manifest.json")).expect("payload manifest"),
    )
    .expect("payload manifest JSON");
    assert_eq!(manifest.get("schema_version").and_then(Value::as_i64), Some(1));
    let entries = manifest
        .get("files")
        .and_then(Value::as_array)
        .expect("payload manifest files");
    for rel in [
        "scripts/app_release.py",
        "systemd/watchlistd.service",
        "mymedia/mymedia.desktop",
        "plasmoids/org.kde.plasma.eventcalendarfork/metadata.json",
    ] {
        let entry = entries
            .iter()
            .find(|entry| entry.get("path").and_then(Value::as_str) == Some(rel))
            .unwrap_or_else(|| panic!("payload manifest missing {rel}"));
        let bytes = fs::read(dest.join(rel)).unwrap();
        assert_eq!(
            entry.get("size").and_then(Value::as_u64),
            Some(bytes.len() as u64),
            "payload manifest size for {rel}"
        );
        let expected_sha = commonui_installer::sha256_hex(&bytes);
        assert_eq!(
            entry.get("sha256").and_then(Value::as_str),
            Some(expected_sha.as_str()),
            "payload manifest sha256 for {rel}"
        );
    }
    assert!(
        !entries.iter().any(|entry| {
            matches!(
                entry.get("path").and_then(Value::as_str),
                Some("payload-manifest.json" | "BUILD_REVISION")
            )
        }),
        "generated payload metadata must not be part of the manifest itself"
    );

    fn assert_no_symlinks(dir: &Path) {
        for entry in fs::read_dir(dir).unwrap().flatten() {
            let path = entry.path();
            let meta = fs::symlink_metadata(&path).unwrap();
            assert!(
                !meta.file_type().is_symlink(),
                "unexpected payload symlink {}",
                path.display()
            );
            if meta.is_dir() {
                assert_no_symlinks(&path);
            }
        }
    }
    assert_no_symlinks(&dest);
}

fn sdk_version(app_root: &Path) -> String {
    fs::read_to_string(app_root.join("commonui-sdk/VERSION"))
        .unwrap()
        .trim()
        .to_owned()
}

#[test]
fn pkgver_includes_recipe_fingerprint_and_repository_revision() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let version = fs::read_to_string(root.join("VERSION")).unwrap().trim().to_owned();
    let tmp = TempDir::new("pkgver");
    let package_dir = tmp.0.join("package");
    fs::create_dir_all(&package_dir).unwrap();
    let pkgbuild = package_dir.join("PKGBUILD");
    fs::copy(root.join("PKGBUILD"), &pkgbuild).unwrap();

    let source_root = tmp.0.join("src");
    let checkout = source_root.join("commonui-installer");
    fs::create_dir_all(&checkout).unwrap();
    fs::write(checkout.join("source.txt"), "source\n").unwrap();
    let run = |program: &str, args: &[&str], cwd: &Path| {
        let out = Command::new(program).args(args).current_dir(cwd).output().unwrap();
        assert!(
            out.status.success(),
            "{program} {args:?}: {}",
            String::from_utf8_lossy(&out.stderr)
        );
        out
    };
    run("git", &["init", "-q"], &checkout);
    run("git", &["add", "source.txt"], &checkout);
    run(
        "git",
        &[
            "-c",
            "user.name=Installer Test",
            "-c",
            "user.email=installer-test@example.invalid",
            "-c",
            "commit.gpgsign=false",
            "commit",
            "-q",
            "-m",
            "fixture",
        ],
        &checkout,
    );

    let package_version = || {
        let out = Command::new("bash")
            .args(["-c", "source \"$PKGBUILD_FILE\"; pkgver"])
            .current_dir(&package_dir)
            .env("PKGBUILD_FILE", &pkgbuild)
            .env("srcdir", &source_root)
            .output()
            .unwrap();
        assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
        String::from_utf8(out.stdout).unwrap().trim().to_owned()
    };
    let is_recipe_fingerprint = |value: &str| {
        let Some((_, fingerprint)) = value.rsplit_once(".p") else {
            return false;
        };
        fingerprint.len() == 8 && fingerprint.chars().all(|c| c.is_ascii_hexdigit())
    };

    let first = package_version();
    assert!(first.starts_with(&format!("{version}.r1.g")), "{first}");
    assert!(is_recipe_fingerprint(&first), "{first}");
    fs::OpenOptions::new()
        .append(true)
        .open(&pkgbuild)
        .unwrap()
        .write_all(b"\n# recipe-only change\n")
        .unwrap();
    let second = package_version();
    assert_ne!(first, second);
    assert!(second.starts_with(&format!("{version}.r1.g")), "{second}");
    assert!(is_recipe_fingerprint(&second), "{second}");
}

