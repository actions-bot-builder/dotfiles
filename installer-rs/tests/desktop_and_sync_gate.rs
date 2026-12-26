use commonui_installer::config::{DEFAULT_REPO, config_path, save_config};
use commonui_installer::desktop::{desktop_command, parse_desktop_exec, rewrite_desktop, sync_desktop_entries};
use commonui_installer::manifest::{InstalledEntry, component_requires_sync_repo};
use serde_json::json;
use std::collections::BTreeMap;
use std::fs;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};

static SEQ: AtomicU64 = AtomicU64::new(0);
struct TempDir(PathBuf);
impl TempDir {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!(
            "commonui-desk-test-{name}-{}-{}",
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

#[test]
fn desktop_exec_parsing_and_rewrite() {
    let (exe, args, env) = parse_desktop_exec("env FOO=bar B=\"two words\" app --flag \"%f\"").unwrap();
    assert_eq!(exe, "app");
    assert_eq!(args, vec!["--flag", "%f"]);
    assert_eq!(env, vec!["FOO=bar", "B=two words"]);
    assert!(parse_desktop_exec("app 'unterminated").is_err());
    assert!(desktop_command("dotfiles-sync-gate --bad").is_err());

    let tpl = "[Desktop Entry]\nName=Sample\nExec=env FOO=bar /usr/bin/sample --flag \"%f\"\nTryExec=/usr/bin/sample\n\n[Desktop Action Extra]\nExec=/usr/bin/other\n";
    let rewritten = rewrite_desktop(tpl, Path::new("/data/wrapper"), "sample-app", "sample.desktop", None).unwrap();
    assert!(rewritten.contains("Exec=\"/data/wrapper\" \"--flag\" %f\n"));
    assert!(rewritten.contains("X-CommonUI-Apps-Launcher=sample-app\n"));
    assert!(rewritten.contains("[Desktop Action Extra]\nExec=/usr/bin/other\n"));
}

#[test]
fn sync_desktop_entries_handles_canonical_names_icons_and_foreign_files() {
    let tmp = TempDir::new("sync");
    let apps = tmp.0.join("apps");
    let comp_dir = apps.join("mymedia");
    fs::create_dir_all(&comp_dir).unwrap();
    fs::create_dir_all(apps.join("scripts")).unwrap();
    fs::write(apps.join("scripts/dotfiles_sync_gate.py"), "# gate\n").unwrap();
    fs::write(comp_dir.join("mymedia.desktop"), "[Desktop Entry]\nName=MyMedia\nExec=dotfiles-sync-gate --app mymedia -- mymedia --tab=mpv %u\nIcon=television\n").unwrap();
    fs::write(comp_dir.join("television.svg"), "<svg/>\n").unwrap();
    let bin = tmp.0.join("bin");
    fs::create_dir_all(&bin).unwrap();
    fs::write(bin.join("mymedia"), "bin").unwrap();
    let data = tmp.0.join("data");
    fs::create_dir_all(data.join("applications")).unwrap();
    symlink(apps.join("mymedia/mymedia.desktop"), data.join("applications/mymedia.desktop")).unwrap();

    let manifest = json!({
        "components": [{
            "id": "mymedia", "release": true, "install": "binary", "path": "mymedia",
            "artifact": "mymedia",
            "env_requirements": [{"name": "DOTFILES_SYNC_REPO", "feature": "sync", "source": "installer"}],
        }]
    });
    assert!(component_requires_sync_repo(&manifest["components"][0]));
    let installed = BTreeMap::from([(
        "mymedia".to_owned(),
        InstalledEntry { version: "v0.0.2".to_owned(), cpu: "intel13".to_owned(), repo: DEFAULT_REPO.to_owned() },
    )]);
    let outputs = sync_desktop_entries(&manifest, &apps, &data, &bin, &installed, Path::new("/usr/bin/commonui-installer")).unwrap();
    assert_eq!(outputs.len(), 1);
    let desk = &outputs[0];
    assert!(!fs::symlink_metadata(desk).unwrap().file_type().is_symlink());
    assert_eq!(fs::metadata(desk).unwrap().permissions().mode() & 0o777, 0o755);
    let wrapper = fs::read_to_string(data.join("commonui-apps-launcher/wrappers/mymedia-mymedia")).unwrap();
    assert!(wrapper.contains("launch-app") && wrapper.contains("--require-sync"));
    assert!(data.join("icons/hicolor/scalable/apps/commonui-mymedia-television.svg").is_file());

    // Foreign regular desktop file must not be overwritten.
    let foreign = data.join("applications/mymedia.desktop");
    fs::write(&foreign, "[Desktop Entry]\nName=Custom\nExec=custom\n").unwrap();
    let outputs2 = sync_desktop_entries(&manifest, &apps, &data, &bin, &installed, Path::new("/usr/bin/commonui-installer")).unwrap();
    assert!(outputs2.is_empty());
    assert_eq!(fs::read_to_string(&foreign).unwrap(), "[Desktop Entry]\nName=Custom\nExec=custom\n");
}

#[test]
fn launch_app_fails_closed_on_sync_gate_and_passes_config_paths() {
    let tmp = TempDir::new("launch");
    let data = tmp.0.join("data");
    let cfg_dir = data.join("commonui-apps-launcher");
    fs::create_dir_all(&cfg_dir).unwrap();
    let priv_dir = tmp.0.join("dotfiles");
    let sync_dir = tmp.0.join("dotfiles-sync");
    let notes_dir = tmp.0.join("notes");
    for d in [&priv_dir, &sync_dir, &notes_dir] {
        fs::create_dir_all(d).unwrap();
    }
    save_config(
        &config_path(&data),
        &priv_dir.to_string_lossy(),
        &sync_dir.to_string_lossy(),
        &notes_dir.to_string_lossy(),
        None,
    )
    .unwrap();

    let gate = cfg_dir.join("dotfiles_sync_gate.py");
    fs::write(
        &gate,
        "import os, sys\nif os.environ.get('FAIL_GATE') == '1': raise SystemExit(3)\n",
    )
    .unwrap();
    let child_out = tmp.0.join("out.json");
    let exe = env!("CARGO_BIN_EXE_commonui-installer");

    let blocked = Command::new(exe)
        .args([
            "launch-app", "--require-sync", "--app", "mymedia",
            "--data-home", &data.to_string_lossy(),
            "--binary", "/usr/bin/python3",
            "--", "-c", &format!("open({child_out:?}, 'w').write('ran')"),
        ])
        .env("FAIL_GATE", "1")
        .env_remove("DISPLAY")
        .env_remove("WAYLAND_DISPLAY")
        .output()
        .unwrap();
    assert_eq!(blocked.status.code(), Some(3));
    assert!(!child_out.exists());

    let ok = Command::new(exe)
        .args([
            "launch-app", "--require-sync", "--app", "mymedia",
            "--data-home", &data.to_string_lossy(),
            "--binary", "/usr/bin/python3",
            "--runtime-env", "MY_RT=/tmp/x.lua",
            "--", "-c",
            &format!("import json, os, sys; open({child_out:?}, 'w').write(json.dumps({{'sync': os.environ['DOTFILES_SYNC_REPO'], 'rt': os.environ['MY_RT'], 'args': sys.argv[1:]}}))"),
            "kept",
        ])
        .env("FAIL_GATE", "0")
        .env("DOTFILES_SYNC_REPO", "/wrong")
        .output()
        .unwrap();
    assert!(ok.status.success(), "{}", String::from_utf8_lossy(&ok.stderr));
    let observed: serde_json::Value = serde_json::from_str(&fs::read_to_string(&child_out).unwrap()).unwrap();
    assert_eq!(observed["sync"], sync_dir.to_string_lossy().as_ref());
    assert_eq!(observed["rt"], "/tmp/x.lua");
    assert_eq!(observed["args"], json!(["kept"]));
}

#[test]
fn sync_desktop_entries_is_idempotent_and_cleans_legacy_entries() {
    use std::os::unix::fs::MetadataExt;
    let tmp = TempDir::new("idempotent");
    let apps = tmp.0.join("apps");
    let comp_dir = apps.join("mymedia");
    fs::create_dir_all(&comp_dir).unwrap();
    fs::create_dir_all(apps.join("scripts")).unwrap();
    fs::write(apps.join("scripts/dotfiles_sync_gate.py"), "# gate\n").unwrap();
    fs::write(comp_dir.join("mymedia.desktop"), "[Desktop Entry]\nName=MyMedia\nExec=mymedia %u\nIcon=television\n").unwrap();
    fs::write(comp_dir.join("television.svg"), "<svg/>\n").unwrap();
    let bin = tmp.0.join("bin");
    fs::create_dir_all(&bin).unwrap();
    fs::write(bin.join("mymedia"), "bin").unwrap();
    let data = tmp.0.join("data");
    let app_dir = data.join("applications");
    fs::create_dir_all(&app_dir).unwrap();
    let legacy = app_dir.join("commonui-mymedia-mymedia.desktop");
    fs::write(&legacy, "[Desktop Entry]\nName=Old\nExec=/old\nX-CommonUI-Apps-Launcher=mymedia\n").unwrap();

    let manifest = json!({
        "components": [{
            "id": "mymedia", "release": true, "install": "binary", "path": "mymedia",
            "artifact": "mymedia",
        }]
    });
    let installed = BTreeMap::from([(
        "mymedia".to_owned(),
        InstalledEntry { version: "v0.0.2".to_owned(), cpu: "intel13".to_owned(), repo: DEFAULT_REPO.to_owned() },
    )]);
    let first = sync_desktop_entries(&manifest, &apps, &data, &bin, &installed, Path::new("/usr/bin/commonui-installer")).unwrap();
    assert_eq!(first.len(), 1);
    assert!(!legacy.exists());

    let tracked = [
        first[0].clone(),
        data.join("commonui-apps-launcher/wrappers/mymedia-mymedia"),
        data.join("icons/hicolor/scalable/apps/commonui-mymedia-television.svg"),
    ];
    let before: Vec<_> = tracked.iter().map(|p| {
        let m = fs::metadata(p).unwrap();
        (m.ino(), m.mtime_nsec())
    }).collect();
    let second = sync_desktop_entries(&manifest, &apps, &data, &bin, &installed, Path::new("/usr/bin/commonui-installer")).unwrap();
    assert_eq!(second, first);
    let after: Vec<_> = tracked.iter().map(|p| {
        let m = fs::metadata(p).unwrap();
        (m.ino(), m.mtime_nsec())
    }).collect();
    assert_eq!(before, after);
}
