use commonui_installer::config::{
    CONFIG_DATA_REVISION, LOGIN_UPDATE_CHECK_FIELD, add_missing_env_assignments, config_path,
    dotenv_presence, environment_presence, load_config, load_config_login_update_check,
    parse_dotenv_presence, read_versioned_registry, save_config, save_login_update_check,
    validate_paths, validate_private_repo_path, write_versioned_registry,
};
use commonui_installer::manifest::{
    app_status, development_build_tooltip, read_development_builds,
};
use commonui_installer::{atomic_write, config::DEFAULT_REPO};
use serde_json::{Value, json};
use std::collections::HashMap;
use std::fs;
use std::os::unix::fs::{MetadataExt, PermissionsExt, symlink};
use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};

static DIR_SEQ: AtomicU64 = AtomicU64::new(0);

struct TempDir(PathBuf);
impl TempDir {
    fn new(name: &str) -> Self {
        let id = DIR_SEQ.fetch_add(1, Ordering::Relaxed);
        let path = std::env::temp_dir().join(format!(
            "commonui-installer-test-{name}-{}-{id}",
            std::process::id()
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
fn config_persists_only_repo_paths_with_private_mode() {
    let tmp = TempDir::new("cfg");
    let cfg = config_path(&tmp.0.join("data"));
    save_config(&cfg, "/private/dotfiles", "/sync/dotfiles-sync", "/notes/zk", None).unwrap();
    let loaded = load_config(&cfg).unwrap();
    assert_eq!(loaded["DOTFILES_PRIVATE_REPO"], "/private/dotfiles");
    assert_eq!(loaded["DOTFILES_SYNC_REPO"], "/sync/dotfiles-sync");
    assert_eq!(loaded["ZETTELKASTEN_DIR"], "/notes/zk");
    assert_eq!(fs::metadata(&cfg).unwrap().permissions().mode() & 0o777, 0o600);
    assert!(!fs::read_to_string(&cfg).unwrap().contains("API_KEY"));
}

#[test]
fn config_preserves_unknown_fields_and_rejects_symlinks_and_newer_revisions() {
    let tmp = TempDir::new("cfg-rev");
    let cfg = tmp.0.join("config.json");
    let future = json!({
        "data_revision": 1,
        "future_settings": {"theme": "future", "enabled": true},
        "DOTFILES_PRIVATE_REPO": "/repo",
    });
    fs::write(&cfg, future.to_string()).unwrap();
    assert_eq!(load_config(&cfg).unwrap()["DOTFILES_PRIVATE_REPO"], "/repo");
    save_config(&cfg, "/repo", "/sync", "/notes", None).unwrap();
    let saved: Value = serde_json::from_str(&fs::read_to_string(&cfg).unwrap()).unwrap();
    assert_eq!(saved["future_settings"], future["future_settings"]);
    assert_eq!(saved["data_revision"], CONFIG_DATA_REVISION);
    assert_eq!(saved[LOGIN_UPDATE_CHECK_FIELD], false);

    for bad in [json!(3), json!("future"), json!(-1), json!(1.5), json!(true)] {
        let raw = json!({"data_revision": bad, "future": "preserve"}).to_string();
        fs::write(&cfg, &raw).unwrap();
        assert!(save_config(&cfg, "/repo", "", "", None).unwrap_err().contains("newer data revision"));
        assert_eq!(fs::read_to_string(&cfg).unwrap(), raw);
    }

    fs::remove_file(&cfg).unwrap();
    let target = tmp.0.join("target.json");
    fs::write(&target, r#"{"DOTFILES_PRIVATE_REPO":"/repo"}"#).unwrap();
    symlink(&target, &cfg).unwrap();
    assert!(load_config(&cfg).is_err());
}

#[test]
fn login_update_check_config_migrates_and_validates() {
    let tmp = TempDir::new("login-cfg");
    let cfg = tmp.0.join("config.json");
    let legacy = json!({
        "data_revision": 1,
        "DOTFILES_PRIVATE_REPO": "/private/dotfiles",
        "future_settings": {"nested": [1, 2]},
    });
    fs::write(&cfg, legacy.to_string()).unwrap();
    assert!(!load_config_login_update_check(&cfg).unwrap());

    save_login_update_check(&cfg, true).unwrap();
    let saved: Value = serde_json::from_str(&fs::read_to_string(&cfg).unwrap()).unwrap();
    assert_eq!(saved["data_revision"], CONFIG_DATA_REVISION);
    assert_eq!(saved[LOGIN_UPDATE_CHECK_FIELD], true);
    assert_eq!(saved["future_settings"], legacy["future_settings"]);

    fs::write(&cfg, json!({"data_revision": 1, LOGIN_UPDATE_CHECK_FIELD: "yes"}).to_string()).unwrap();
    assert!(load_config_login_update_check(&cfg).is_err());
    assert!(save_config(&cfg, "/repo", "", "", None).is_err());
}

#[test]
fn repo_roots_must_be_absolute_and_distinct() {
    assert!(validate_private_repo_path("/tmp/repos/dotfiles-sync").is_err());
    assert!(validate_private_repo_path("/tmp/repos/dotfiles/.env").is_err());
    assert!(validate_paths("/tmp/repos/private", "/tmp/repos/private", "/tmp/notes").is_err());
    assert!(validate_paths("/tmp/private", "/tmp/sync", "relative-notes").is_err());
    assert!(validate_private_repo_path("/private\nrepo").is_err());
    assert_eq!(
        validate_paths("/tmp/repos/dotfiles", "/tmp/repos/dotfiles-sync", "/tmp/notes").unwrap(),
        ("/tmp/repos/dotfiles".to_owned(), "/tmp/repos/dotfiles-sync".to_owned(), "/tmp/notes".to_owned())
    );
}

#[test]
fn dotenv_presence_and_override_semantics_never_leak_values() {
    let contents = "# comment\nexport OMDB_API_KEY='omdb-value'\nWATCHLISTD_JACKETT_API_KEY=\"jackett-value\"\nGH_TOKEN=github-value\nEMPTY=\nMALFORMED=\"not-closed\nBAD-NAME=ignored\n";
    let res = parse_dotenv_presence(contents);
    assert_eq!(res.get("OMDB_API_KEY"), Some(&true));
    assert_eq!(res.get("WATCHLISTD_JACKETT_API_KEY"), Some(&true));
    assert_eq!(res.get("GH_TOKEN"), Some(&true));
    assert_eq!(res.get("EMPTY"), Some(&false));
    assert!(!res.contains_key("MALFORMED"));
    assert!(!res.contains_key("BAD-NAME"));

    let tmp = TempDir::new("dotenv");
    let env_file = tmp.0.join(".env");
    fs::write(&env_file, "OMDB_API_KEY=file-value\nGH_TOKEN=file-token\n").unwrap();
    let mut proc_env = HashMap::new();
    proc_env.insert("OMDB_API_KEY".to_owned(), String::new());
    proc_env.insert("GH_TOKEN".to_owned(), "process-token".to_owned());
    let merged = environment_presence(&proc_env, Some(&env_file));
    assert_eq!(merged["OMDB_API_KEY"], false);
    assert_eq!(merged["GH_TOKEN"], true);

    let secret = tmp.0.join("outside");
    fs::write(&secret, "OMDB_API_KEY=secret\n").unwrap();
    let link = tmp.0.join("linked.env");
    symlink(&secret, &link).unwrap();
    assert!(dotenv_presence(Some(&link)).is_empty());
}

#[test]
fn env_scaffolding_is_idempotent_private_and_refuses_symlinks() {
    let tmp = TempDir::new("scaffold");
    let env_file = tmp.0.join(".env");
    let original = b"# comment\r\nGH_TOKEN=existing\r\nOMDB_API_KEY=val";
    fs::write(&env_file, original).unwrap();
    let req = vec!["GH_TOKEN".to_owned(), "OMDB_API_KEY".to_owned(), "WATCHLISTD_JACKETT_API_KEY".to_owned()];
    assert_eq!(add_missing_env_assignments(&env_file, &req).unwrap(), vec!["WATCHLISTD_JACKETT_API_KEY"]);
    assert_eq!(fs::metadata(&env_file).unwrap().permissions().mode() & 0o777, 0o600);
    assert_eq!(add_missing_env_assignments(&env_file, &req).unwrap(), Vec::<String>::new());

    let outside = tmp.0.join("elsewhere");
    fs::write(&outside, "GH_TOKEN=preserve\n").unwrap();
    fs::remove_file(&env_file).unwrap();
    symlink(&outside, &env_file).unwrap();
    assert!(add_missing_env_assignments(&env_file, &["OMDB_API_KEY".to_owned()]).is_err());
    assert_eq!(fs::read_to_string(&outside).unwrap(), "GH_TOKEN=preserve\n");
}

#[test]
fn development_builds_and_atomic_write_and_registry() {
    let tmp = TempDir::new("dev-atomic");
    let bin = tmp.0.join("bin");
    fs::create_dir_all(&bin).unwrap();
    fs::write(
        bin.join("mytoolbox.commonui-build-info.json"),
        json!({
            "app_id": "mytoolbox",
            "channel": "development",
            "commit": format!("{}-dirty", "a".repeat(40)),
            "branch": "feature/my-ui",
            "dirty": true,
        })
        .to_string(),
    )
    .unwrap();
    let builds = read_development_builds(&bin);
    assert!(builds["mytoolbox"].dirty);
    let tip = development_build_tooltip(&builds["mytoolbox"]);
    assert!(tip.contains("feature/my-ui") && tip.contains("dirty working tree"));
    let comp = json!({"id": "mytoolbox", "version": "v0.0.9"});
    assert_eq!(app_status(&comp, None, "intel13", DEFAULT_REPO, Some(&builds["mytoolbox"])), "Development build");

    let file = tmp.0.join("atomic.txt");
    atomic_write(&file, b"data", 0o600).unwrap();
    let ino1 = fs::symlink_metadata(&file).unwrap().ino();
    atomic_write(&file, b"data", 0o600).unwrap();
    assert_eq!(fs::symlink_metadata(&file).unwrap().ino(), ino1);
    atomic_write(&file, b"new", 0o640).unwrap();
    assert_ne!(fs::symlink_metadata(&file).unwrap().ino(), ino1);
    assert_eq!(fs::metadata(&file).unwrap().permissions().mode() & 0o777, 0o640);

    let reg = tmp.0.join("reg.json");
    assert!(write_versioned_registry(&reg, "icons", json!(["icons/a.svg"]), 0o600));
    fs::write(&reg, json!({"schema_version": 2, "future": true}).to_string()).unwrap();
    let (_, _, writable) = read_versioned_registry(&reg, "icons");
    assert!(!writable);
    assert!(!write_versioned_registry(&reg, "icons", json!(["icons/b.svg"]), 0o600));
}

#[test]
fn base64_round_trip_all_padding_lengths() {
    for sample in [b"".as_slice(), b"a", b"ab", b"abc", b"abcd", b"abcde", b"{\"a\":1}"] {
        let encoded = commonui_installer::base64_encode(sample);
        assert_eq!(commonui_installer::base64_decode(&encoded).unwrap(), sample, "sample={sample:?}");
    }
    assert!(commonui_installer::base64_decode("!!!").is_err());
    assert!(commonui_installer::base64_decode("YQ==\n").unwrap() == b"a");
}
