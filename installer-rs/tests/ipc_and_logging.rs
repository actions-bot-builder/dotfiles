use commonui_installer::ipc::{IpcEndpoints, SingleInstance};
use commonui_installer::logging::{InstallerLog, MAX_LOG_BYTES};
use commonui_installer::parse_iso_timestamp;
use std::fs;
use std::io::Write;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};
use std::thread;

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
fn packaging_files_match_version_and_systemd_contract() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let version = fs::read_to_string(root.join("VERSION")).unwrap().trim().to_owned();
    let cargo = fs::read_to_string(root.join("Cargo.toml")).unwrap();
    assert!(cargo.contains(&format!("version = \"{version}\"")));
    let pkgbuild = fs::read_to_string(root.join("PKGBUILD")).unwrap();
    assert!(pkgbuild.contains("commonui-installer.service"));
    assert!(pkgbuild.contains("bash-completion/completions/commonui-installer"));
    assert!(pkgbuild.contains("dotfiles-sync-gate"));
    assert!(!pkgbuild.contains("'pyside6'"));
    let unit = fs::read_to_string(root.join("systemd/commonui-installer.service")).unwrap();
    assert!(unit.contains("ExecStart=%h/.local/bin/commonui-installer daemon"));
    assert!(unit.contains("Restart=on-failure"));
    let makefile = fs::read_to_string(root.join("Makefile")).unwrap();
    assert!(makefile.contains("install-payload"));
    assert!(makefile.contains("install-completion"));
    assert!(makefile.contains("bash-completion/completions"));
}

