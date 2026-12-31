use commonui_installer::base64_encode;
use commonui_installer::config::{installed_state_path, login_update_state_path};
use commonui_installer::login_check::{
    fetch_github_login_update_inputs, fetch_github_login_update_inputs_with_api_base,
    login_update_notification_body, run_login_update_check,
};
use commonui_installer::plasmoids::{inspect_plasmoids, plasmoid_fingerprint, setup_plasmoids};
use serde_json::{Value, json};
use std::fs;
use std::io::{Read, Write};
use std::net::TcpListener;
use std::os::unix::fs::symlink;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;

static SEQ: AtomicU64 = AtomicU64::new(0);
struct TempDir(PathBuf);
impl TempDir {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!(
            "commonui-lp-test-{name}-{}-{}",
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

fn encode_manifest(manifest: &Value) -> Vec<u8> {
    let encoded = base64_encode(&serde_json::to_vec(manifest).unwrap());
    serde_json::to_vec(&json!({"encoding": "base64", "content": encoded})).unwrap()
}

#[test]
fn login_update_check_seeds_detects_updates_new_apps_and_preserves_future_state() {
    let tmp = TempDir::new("login");
    let data = tmp.0.join("data");
    let state_file = installed_state_path(&data);
    fs::create_dir_all(state_file.parent().unwrap()).unwrap();
    fs::write(
        &state_file,
        json!({
            "mymedia": {"version": "v0.0.4", "cpu": "native", "repo": "owner/apps"}
        })
        .to_string(),
    )
    .unwrap();

    let manifest_v1 = json!({
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {"native": {}},
        "components": [
            {"id": "mymedia", "version": "v0.0.4", "release": true, "install": "binary", "artifact": "{app}/mymedia"}
        ]
    });
    let releases_v1 = serde_json::to_vec(&json!([
        {"tag_name": "mymedia-v0.0.4", "draft": false, "assets": [{"name": "mymedia-native-mymedia", "state": "uploaded"}]}
    ]))
    .unwrap();
    let m1 = encode_manifest(&manifest_v1);
    let mut notes = Vec::new();
    let r1 = run_login_update_check(
        "owner/apps",
        &data,
        Some("native"),
        |url| {
            if url.contains("contents/release-components.json") {
                Ok((m1.clone(), String::new()))
            } else {
                Ok((releases_v1.clone(), String::new()))
            }
        },
        Some(|msg: &str| notes.push(msg.to_owned())),
    )
    .unwrap();
    assert!(r1.known_was_missing);
    assert!(!r1.notified);
    assert!(notes.is_empty());

    let manifest_v2 = json!({
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {"native": {}},
        "components": [
            {"id": "mymedia", "version": "v0.0.5", "release": true, "install": "binary", "artifact": "{app}/mymedia"},
            {"id": "new-plugin", "version": "v0.0.1", "release": true, "install": "binary", "artifact": "{app}/new-plugin"}
        ]
    });
    let releases_v2 = serde_json::to_vec(&json!([
        {"tag_name": "mymedia-v0.0.5", "draft": false, "assets": [{"name": "mymedia-native-mymedia", "state": "uploaded"}]},
        {"tag_name": "new-plugin-v0.0.1", "draft": false, "assets": [{"name": "new-plugin-native-new-plugin", "state": "uploaded"}]}
    ]))
    .unwrap();
    let m2 = encode_manifest(&manifest_v2);
    let mut notes2 = Vec::new();
    let r2 = run_login_update_check(
        "owner/apps",
        &data,
        Some("native"),
        |url| {
            if url.contains("contents/release-components.json") {
                Ok((m2.clone(), String::new()))
            } else {
                Ok((releases_v2.clone(), String::new()))
            }
        },
        Some(|msg: &str| notes2.push(msg.to_owned())),
    )
    .unwrap();
    assert!(r2.notified);
    assert_eq!(r2.updates.len(), 1);
    assert_eq!(r2.new_apps.len(), 1);
    let body = login_update_notification_body(&r2.updates, &r2.new_apps);
    assert!(body.contains("mymedia v0.0.5") && body.contains("new-plugin v0.0.1"));
    assert_eq!(notes2, vec![body]);

    let mut notes3 = Vec::new();
    let r3 = run_login_update_check(
        "owner/apps",
        &data,
        Some("native"),
        |url| {
            if url.contains("contents/release-components.json") {
                Ok((m2.clone(), String::new()))
            } else {
                Ok((releases_v2.clone(), String::new()))
            }
        },
        Some(|msg: &str| notes3.push(msg.to_owned())),
    )
    .unwrap();
    assert!(r3.new_apps.is_empty());
    assert!(r3.notified);
    assert!(!notes3[0].contains("new-plugin"));

    let state_path = login_update_state_path(&data);
    let future_raw = json!({"schema_version": 2, "known_apps": {"mymedia": "v0.0.4"}, "future": true}).to_string();
    fs::write(&state_path, &future_raw).unwrap();
    let mut notes4 = Vec::new();
    let r4 = run_login_update_check(
        "owner/apps",
        &data,
        Some("native"),
        |url| {
            if url.contains("contents/release-components.json") {
                Ok((m2.clone(), String::new()))
            } else {
                Ok((releases_v2.clone(), String::new()))
            }
        },
        Some(|msg: &str| notes4.push(msg.to_owned())),
    )
    .unwrap();
    assert!(!r4.state_writable);
    assert!(r4.new_apps.is_empty());
    assert_eq!(fs::read_to_string(&state_path).unwrap(), future_raw);

    let next_url = "https://api.github.com/repos/owner/apps/releases?per_page=100&page=2";
    let (_manifest, combined_pages) = fetch_github_login_update_inputs("owner/apps", |url| {
        if url.contains("contents/release-components.json") {
            Ok((m2.clone(), String::new()))
        } else if url.ends_with("page=1") {
            Ok((
                serde_json::to_vec(&json!([{"tag_name": "mymedia-v0.0.5", "draft": false, "assets": []}])).unwrap(),
                format!("<{next_url}>; rel=\"next\""),
            ))
        } else {
            Ok((
                serde_json::to_vec(&json!([{"tag_name": "new-plugin-v0.0.1", "draft": false, "assets": []}])).unwrap(),
                String::new(),
            ))
        }
    })
    .unwrap();
    let decoded: Vec<Value> = serde_json::from_slice(&combined_pages).unwrap();
    assert_eq!(decoded.len(), 2);

    let repeated = fetch_github_login_update_inputs("owner/apps", |url| {
        if url.contains("contents/release-components.json") {
            Ok((m2.clone(), String::new()))
        } else {
            Ok((b"[]".to_vec(), "<https://api.github.com/repos/owner/apps/releases?per_page=100&page=1>; rel=\"next\"".to_string()))
        }
    });
    assert!(repeated.unwrap_err().contains("repeated release page"));

    let local_base = "http://127.0.0.1:4321";
    let local_next = format!("{local_base}/repos/owner/apps/releases?per_page=100&page=2");
    let mut seen_urls = Vec::new();
    let (_, local_pages) = fetch_github_login_update_inputs_with_api_base(
        "owner/apps",
        local_base,
        |url| {
            seen_urls.push(url.to_owned());
            if url.contains("contents/release-components.json") {
                Ok((m2.clone(), String::new()))
            } else if url.ends_with("page=1") {
                Ok((
                    serde_json::to_vec(&json!([{"tag_name": "mymedia-v0.0.5", "draft": false, "assets": []}])).unwrap(),
                    format!("<{local_next}>; rel=\"next\""),
                ))
            } else {
                Ok((
                    serde_json::to_vec(&json!([{"tag_name": "new-plugin-v0.0.1", "draft": false, "assets": []}])).unwrap(),
                    String::new(),
                ))
            }
        },
    )
    .unwrap();
    assert_eq!(seen_urls.len(), 3);
    assert!(seen_urls.iter().all(|url| url.starts_with(local_base)));
    let local_decoded: Vec<Value> = serde_json::from_slice(&local_pages).unwrap();
    assert_eq!(local_decoded.len(), 2);
}

#[test]
fn check_updates_cli_uses_configurable_github_api_base() {
    let tmp = TempDir::new("check-updates-cli");
    let data = tmp.0.join("data");
    let config = tmp.0.join("config");
    let runtime = tmp.0.join("run");
    for dir in [&data, &config, &runtime] {
        fs::create_dir_all(dir).unwrap();
    }
    let manifest = json!({
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {"native": {}},
        "components": [{
            "id": "mymedia",
            "version": "v0.0.4",
            "release": true,
            "install": "binary",
            "artifact": "{app}/mymedia"
        }]
    });
    let manifest_body = encode_manifest(&manifest);
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    let base = format!("http://{addr}");
    let requests = Arc::new(Mutex::new(Vec::<String>::new()));
    let requests_srv = Arc::clone(&requests);
    let srv = thread::spawn(move || {
        for _ in 0..2 {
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
                .unwrap_or("/")
                .to_owned();
            requests_srv.lock().unwrap().push(path.clone());
            let body = if path.contains("contents/release-components.json") {
                manifest_body.clone()
            } else {
                b"[]".to_vec()
            };
            let head = format!(
                "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                body.len()
            );
            let _ = stream.write_all(head.as_bytes());
            let _ = stream.write_all(&body);
        }
    });

    let output = Command::new(env!("CARGO_BIN_EXE_commonui-installer"))
        .args([
            "--github-api-base",
            &base,
            "--repo",
            "owner/apps",
            "--data-home",
            data.to_str().unwrap(),
            "check-updates",
        ])
        .env("HOME", &tmp.0)
        .env("XDG_DATA_HOME", &data)
        .env("XDG_CONFIG_HOME", &config)
        .env("XDG_RUNTIME_DIR", &runtime)
        .output()
        .expect("run check-updates CLI");
    assert!(
        output.status.success(),
        "check-updates failed: {}",
        String::from_utf8_lossy(&output.stderr)
    );
    srv.join().unwrap();
    let seen = requests.lock().unwrap().clone();
    assert_eq!(
        seen,
        vec![
            "/repos/owner/apps/contents/release-components.json".to_owned(),
            "/repos/owner/apps/releases?per_page=100&page=1".to_owned(),
        ]
    );
}

#[test]
fn plasmoid_fingerprint_ignores_cache_and_tracks_edits_and_symlinks() {
    let tmp = TempDir::new("fp");
    let pkg = tmp.0.join("widget");
    let ui = pkg.join("contents/ui");
    fs::create_dir_all(&ui).unwrap();
    fs::write(pkg.join("metadata.json"), "{}").unwrap();
    fs::write(ui.join("main.qml"), "Item {}").unwrap();
    let base = plasmoid_fingerprint(&pkg).unwrap();

    fs::create_dir_all(ui.join("__pycache__")).unwrap();
    fs::write(ui.join("__pycache__/mod.cpython-314.pyc"), "bytecode").unwrap();
    fs::write(ui.join("main.qml~"), "backup").unwrap();
    fs::create_dir_all(pkg.join("tests")).unwrap();
    fs::write(pkg.join("tests/tst_widget.qml"), "TestCase {}").unwrap();
    assert_eq!(plasmoid_fingerprint(&pkg).unwrap(), base);

    fs::write(ui.join("main.qml"), "Item { property int x: 1 }").unwrap();
    let edited = plasmoid_fingerprint(&pkg).unwrap();
    assert_ne!(edited, base);

    let outside = tmp.0.join("outside.txt");
    fs::write(&outside, "secret").unwrap();
    symlink(&outside, ui.join("link")).unwrap();
    let linked = plasmoid_fingerprint(&pkg).unwrap();
    assert_ne!(linked, edited);
    fs::write(&outside, "changed-outside").unwrap();
    assert_eq!(plasmoid_fingerprint(&pkg).unwrap(), linked);
}

#[test]
fn plasmoids_inspect_and_setup_detect_missing_broken_stale_and_foreign_links() {
    let repo_root = Path::new(env!("CARGO_MANIFEST_DIR")).parent().unwrap();
    let helper = repo_root.join("scripts/setup_symlinks.py");
    assert!(helper.is_file());

    let tmp = TempDir::new("plasmoids");
    let apps = tmp.0.join("apps");
    fs::create_dir_all(apps.join("scripts")).unwrap();
    fs::copy(&helper, apps.join("scripts/setup_symlinks.py")).unwrap();
    let pkg = apps.join("plasmoids/org.example.widget");
    let ui = pkg.join("contents/ui");
    fs::create_dir_all(&ui).unwrap();
    fs::write(
        pkg.join("metadata.json"),
        json!({"KPlugin": {"Id": "org.example.widget"}}).to_string(),
    )
    .unwrap();
    let main_qml = ui.join("main.qml");
    fs::write(&main_qml, "Item { property int step: 1 }\n").unwrap();
    let data = tmp.0.join("data");
    let cfg = tmp.0.join("config");

    let initial = inspect_plasmoids(&apps, &data, &cfg, &[], None).unwrap();
    assert!(!initial.healthy && initial.auto_fixable);
    assert_eq!(initial.missing, vec!["org.example.widget"]);

    let installed = setup_plasmoids(&apps, &data, &cfg, false, &[], None).unwrap();
    assert!(installed.updated);
    let healthy = inspect_plasmoids(&apps, &data, &cfg, &[], None).unwrap();
    assert!(healthy.healthy && !healthy.auto_fixable);

    // Package-local tests are not part of the installed widget contents and must
    // not produce a restart prompt when only widget tests change.
    fs::create_dir_all(pkg.join("tests")).unwrap();
    fs::write(pkg.join("tests/tst_widget.qml"), "TestCase {}").unwrap();
    let after_tests = inspect_plasmoids(&apps, &data, &cfg, &[], None).unwrap();
    assert!(after_tests.healthy, "{}", after_tests.summary);

    fs::write(&main_qml, "Item { property int step: 2 }\n").unwrap();
    let stale = inspect_plasmoids(&apps, &data, &cfg, &[], None).unwrap();
    assert!(!stale.healthy && stale.auto_fixable);
    assert_eq!(stale.content_changed, vec!["org.example.widget"]);
    assert!(setup_plasmoids(&apps, &data, &cfg, false, &[], None).unwrap().updated);

    let link = data.join("plasma/plasmoids/org.example.widget");
    fs::remove_file(&link).unwrap();
    symlink(tmp.0.join("nonexistent"), &link).unwrap();
    let broken = inspect_plasmoids(&apps, &data, &cfg, &[], None).unwrap();
    assert!(!broken.healthy && broken.auto_fixable);
    assert_eq!(broken.broken, vec!["org.example.widget"]);
    assert!(setup_plasmoids(&apps, &data, &cfg, false, &[], None).unwrap().updated);
    assert_eq!(fs::canonicalize(&link).unwrap(), fs::canonicalize(&pkg).unwrap());

    let foreign_root = tmp.0.join("other-checkout");
    let foreign_pkg = foreign_root.join("plasmoids/org.example.widget");
    fs::create_dir_all(&foreign_pkg).unwrap();
    fs::write(
        foreign_pkg.join("metadata.json"),
        json!({"KPlugin": {"Id": "org.example.widget"}}).to_string(),
    )
    .unwrap();
    fs::remove_file(&link).unwrap();
    symlink(&foreign_pkg, &link).unwrap();
    let conflict = inspect_plasmoids(&apps, &data, &cfg, &[], None).unwrap();
    assert!(!conflict.healthy);
    assert_eq!(conflict.conflicts, vec!["org.example.widget"]);
    assert_eq!(conflict.foreign_package_roots, vec![foreign_root.clone()]);

    let blocked = setup_plasmoids(&apps, &data, &cfg, false, &[], None).unwrap();
    assert!(!blocked.updated);
    assert_eq!(fs::canonicalize(&link).unwrap(), fs::canonicalize(&foreign_pkg).unwrap());

    let repaired = setup_plasmoids(&apps, &data, &cfg, false, &conflict.foreign_package_roots, None).unwrap();
    assert!(repaired.updated);
    assert_eq!(fs::canonicalize(&link).unwrap(), fs::canonicalize(&pkg).unwrap());

    fs::remove_dir_all(&pkg).unwrap();
    let removed = inspect_plasmoids(&apps, &data, &cfg, &[], None).unwrap();
    assert!(!removed.healthy && removed.auto_fixable);
    let cleanup = setup_plasmoids(&apps, &data, &cfg, false, &[], None).unwrap();
    assert!(cleanup.updated);
    assert!(fs::symlink_metadata(&link).is_err());
    assert!(inspect_plasmoids(&apps, &data, &cfg, &[], None).unwrap().healthy);
}

#[test]
fn setup_plasmoids_auto_heals_qml_shadowing_once() {
    let tmp = TempDir::new("plasmoid-shadow");
    let apps = tmp.0.join("apps");
    let data = tmp.0.join("data");
    let cfg = tmp.0.join("config");
    let shadow = tmp.0.join("home/.local/lib/qt6/qml/CommonUi/Helpers");
    fs::create_dir_all(apps.join("scripts")).unwrap();
    fs::create_dir_all(&shadow).unwrap();
    fs::write(shadow.join("qmldir"), "module CommonUi.Helpers\n").unwrap();
    let script = format!(
        r#"
from pathlib import Path
from types import SimpleNamespace

class SetupSymlinkError(ValueError):
    pass

def discover_plasmoid_packages(root):
    return []

def setup_symlinks_for_roots(roots, **kwargs):
    shadow = Path(r"{}")
    if shadow.exists():
        raise SetupSymlinkError(
            f"earlier QML import paths shadow the installed SDK: {{shadow}}; move the conflicting module directories out of earlier QML import paths or put the SDK path first, then retry; this check changed no files"
        )
    return SimpleNamespace(warnings=[], outcomes=[])
"#,
        shadow.display()
    );
    fs::write(apps.join("scripts/setup_symlinks.py"), script).unwrap();

    let result = setup_plasmoids(&apps, &data, &cfg, false, &[], None).unwrap();
    assert!(result.updated);
    assert!(result.message.contains("Moved conflicting QML modules to backup"), "{}", result.message);
    assert!(fs::symlink_metadata(&shadow).is_err());
    let backups = data.join("commonui-apps-launcher/backups/sdk-qml-shadow");
    assert!(fs::read_dir(&backups).unwrap().next().is_some());

    let second = setup_plasmoids(&apps, &data, &cfg, false, &[], None).unwrap();
    assert!(!second.updated);
    assert!(!second.message.contains("Moved conflicting QML modules"));
}
