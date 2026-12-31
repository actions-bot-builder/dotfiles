use crate::config::CONFIG_DIRECTORY;
use crate::github::GitHubClient;
use crate::systemd::run_command_with_timeout_env;
use crate::{ParsedUrl, is_sha256_hex, is_valid_repo, parse_semver, which};
use serde_json::{Value, json};
use std::fs;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::Duration;

pub const THEMES_RELEASE_TAG_PREFIX: &str = "commonui-themes-v";
pub const THEMES_ASSET_NAME: &str = "commonui-themes.tar.gz";
pub const THEMES_DIR_NAME: &str = "commonui-themes";

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ThemesRelease {
    pub tag_name: String,
    pub version: (u64, u64, u64),
    pub version_str: String,
    pub asset_name: String,
    pub asset_id: u64,
    pub download_url: String,
    pub sha256_digest: String,
}

#[derive(Debug, Clone)]
pub struct ThemesSetupResult {
    pub message: String,
    pub updated: bool,
}

pub fn themes_bundle_root(data_home: &Path) -> PathBuf {
    data_home.join(THEMES_DIR_NAME)
}

pub fn themes_source_roots(apps_root: &Path, data_home: &Path) -> Vec<PathBuf> {
    let mut roots = Vec::new();
    let bundle = themes_bundle_root(data_home);
    let bundle_generated = bundle.join("libs/design-tokens/generated");
    if bundle_generated.is_dir()
        && !fs::symlink_metadata(&bundle).is_ok_and(|m| m.file_type().is_symlink())
    {
        roots.push(bundle);
    }
    let apps_generated = apps_root.join("libs/design-tokens/generated");
    if apps_generated.is_dir() && !roots.contains(&apps_root.to_path_buf()) {
        roots.push(apps_root.to_path_buf());
    }
    roots
}

pub fn installed_themes_version(data_home: &Path) -> Option<String> {
    let path = themes_bundle_root(data_home).join("THEME_VERSION");
    let meta = fs::symlink_metadata(&path).ok()?;
    if meta.file_type().is_symlink() || !meta.is_file() {
        return None;
    }
    let text = fs::read_to_string(&path).ok()?;
    let trimmed = text.trim();
    parse_semver(trimmed)?;
    Some(trimmed.to_owned())
}

pub fn themes_bundle_needs_update(data_home: &Path, latest: &ThemesRelease) -> bool {
    let root = themes_bundle_root(data_home);
    if !root.join("libs/design-tokens/generated").is_dir() {
        return true;
    }
    match installed_themes_version(data_home).and_then(|v| parse_semver(&v)) {
        Some(installed) => latest.version > installed,
        None => true,
    }
}

pub fn decode_latest_themes_release_with_base(
    payload: &[u8],
    repo: &str,
    api_root: &str,
) -> Result<Option<ThemesRelease>, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    let val: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode CommonUI themes releases".to_owned())?;
    let list = val
        .as_array()
        .ok_or_else(|| "GitHub returned an invalid CommonUI themes release list".to_owned())?;
    let api_trimmed = api_root.trim_end_matches('/');
    let mut best: Option<ThemesRelease> = None;
    for release in list {
        let Some(obj) = release.as_object() else {
            continue;
        };
        if obj.get("draft").and_then(Value::as_bool) == Some(true)
            || obj.get("prerelease").and_then(Value::as_bool) == Some(true)
        {
            continue;
        }
        let Some(tag) = obj.get("tag_name").and_then(Value::as_str) else {
            continue;
        };
        let Some(ver_str) = tag.strip_prefix(THEMES_RELEASE_TAG_PREFIX) else {
            continue;
        };
        let Some(ver) = parse_semver(ver_str) else {
            continue;
        };
        let Some(assets) = obj.get("assets").and_then(Value::as_array) else {
            continue;
        };
        let Some(asset) = assets.iter().find(|a| {
            a.get("name").and_then(Value::as_str) == Some(THEMES_ASSET_NAME)
                && a.get("state").and_then(Value::as_str).unwrap_or("uploaded") == "uploaded"
        }) else {
            continue;
        };
        let Some(asset_id) = asset.get("id").and_then(Value::as_u64).filter(|&id| id > 0) else {
            continue;
        };
        let Some(sha256_hex) = asset
            .get("digest")
            .and_then(Value::as_str)
            .and_then(|d| d.strip_prefix("sha256:"))
            .filter(|h| is_sha256_hex(h))
        else {
            continue;
        };
        if let Some(browser_url) = asset.get("browser_download_url").and_then(Value::as_str) {
            let Some(parsed) = ParsedUrl::parse(browser_url) else {
                continue;
            };
            if parsed.scheme != "https"
                || parsed.host != "github.com"
                || parsed.has_userinfo
                || parsed.port.is_some()
            {
                continue;
            }
        }
        let candidate = ThemesRelease {
            tag_name: tag.to_owned(),
            version: ver,
            version_str: ver_str.to_owned(),
            asset_name: THEMES_ASSET_NAME.to_owned(),
            asset_id,
            download_url: format!("{api_trimmed}/repos/{repo}/releases/assets/{asset_id}"),
            sha256_digest: sha256_hex.to_owned(),
        };
        if best.as_ref().is_none_or(|b| candidate.version > b.version) {
            best = Some(candidate);
        }
    }
    Ok(best)
}

fn create_temp_dir_in(parent: &Path, prefix: &str, mode: u32) -> Result<PathBuf, String> {
    fs::create_dir_all(parent).map_err(|e| format!("could not create parent dir: {e}"))?;
    let pid = std::process::id();
    let nanos = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    for seq in 0..64_u32 {
        let candidate = parent.join(format!(".{prefix}.{pid}.{nanos}.{seq}"));
        match fs::create_dir(&candidate) {
            Ok(()) => {
                let _ = fs::set_permissions(&candidate, fs::Permissions::from_mode(mode));
                return Ok(candidate);
            }
            Err(err) if err.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(err) => return Err(format!("could not create staging directory: {err}")),
        }
    }
    Err("could not allocate unique staging directory".to_owned())
}

fn validate_themes_tar_entries(tar_bin: &Path, tarball: &Path) -> Result<(), String> {
    let tar_str = tar_bin.to_string_lossy();
    let tarball_str = tarball.to_string_lossy();
    let list_detail = run_command_with_timeout_env(
        &tar_str,
        &["-tvzf", &tarball_str],
        &[("LC_ALL", "C")],
        Duration::from_secs(60),
    );
    if list_detail.code != 0 {
        return Err(format!(
            "theme archive listing failed: {}",
            list_detail.stderr.trim()
        ));
    }
    let mut any_entry = false;
    for line in list_detail.stdout.lines() {
        if line.trim().is_empty() {
            continue;
        }
        any_entry = true;
        let first = line.as_bytes().first().copied().unwrap_or(b'?');
        if !matches!(first, b'd' | b'-') {
            return Err(format!(
                "theme archive contains unsupported entry type: {line}"
            ));
        }
    }
    if !any_entry {
        return Err("theme archive is empty".to_owned());
    }
    let list_names = run_command_with_timeout_env(
        &tar_str,
        &["-tzf", &tarball_str],
        &[("LC_ALL", "C")],
        Duration::from_secs(60),
    );
    if list_names.code != 0 {
        return Err(format!(
            "theme archive name listing failed: {}",
            list_names.stderr.trim()
        ));
    }
    let mut has_generated = false;
    for raw in list_names.stdout.lines() {
        let trimmed = raw.trim_end_matches('/');
        if trimmed.is_empty() {
            continue;
        }
        if trimmed.starts_with('/') || trimmed.contains('\\') || trimmed.contains('\0') {
            return Err(format!("theme archive contains unsafe path: {raw}"));
        }
        let clean = trimmed.strip_prefix("./").unwrap_or(trimmed);
        if clean.is_empty() || clean == "." {
            continue;
        }
        if clean.split('/').any(|p| p == "..")
            || clean.split('/').next().is_some_and(|first| first.contains(':'))
        {
            return Err(format!("theme archive contains unsafe path: {raw}"));
        }
        if clean.starts_with("libs/design-tokens/generated/") {
            has_generated = true;
        }
    }
    if !has_generated {
        return Err("theme archive is missing libs/design-tokens/generated".to_owned());
    }
    Ok(())
}

fn verify_and_chmod_tree(dir: &Path) -> Result<(), String> {
    let entries =
        fs::read_dir(dir).map_err(|e| format!("could not inspect extracted theme bundle: {e}"))?;
    for entry in entries.flatten() {
        let path = entry.path();
        let meta = fs::symlink_metadata(&path)
            .map_err(|e| format!("could not stat theme entry {}: {e}", path.display()))?;
        if meta.file_type().is_symlink() {
            return Err(format!(
                "theme archive created a symlink: {}",
                path.display()
            ));
        }
        if meta.is_dir() {
            let _ = fs::set_permissions(&path, fs::Permissions::from_mode(0o755));
            verify_and_chmod_tree(&path)?;
        } else if meta.is_file() {
            let _ = fs::set_permissions(&path, fs::Permissions::from_mode(0o644));
        } else {
            return Err(format!(
                "theme archive created a non-regular entry: {}",
                path.display()
            ));
        }
    }
    Ok(())
}

pub fn install_themes_tarball(
    tarball: &Path,
    themes_dir: &Path,
    version_fallback: Option<&str>,
) -> Result<(), String> {
    if fs::symlink_metadata(themes_dir).is_ok_and(|m| m.file_type().is_symlink()) {
        return Err(format!(
            "themes bundle directory must not be a symlink: {}",
            themes_dir.display()
        ));
    }
    if themes_dir.exists() && !themes_dir.is_dir() {
        return Err(format!(
            "themes bundle path is not a directory: {}",
            themes_dir.display()
        ));
    }
    let tar_bin =
        which("tar").ok_or_else(|| "tar is required to install the themes bundle".to_owned())?;
    validate_themes_tar_entries(&tar_bin, tarball)?;
    let parent = themes_dir
        .parent()
        .ok_or_else(|| "themes bundle directory has no parent".to_owned())?;
    let stage = create_temp_dir_in(parent, "commonui-themes-stage", 0o755)?;
    struct RmDirOnDrop(PathBuf);
    impl Drop for RmDirOnDrop {
        fn drop(&mut self) {
            if self.0.exists() {
                let _ = fs::remove_dir_all(&self.0);
            }
        }
    }
    let stage_guard = RmDirOnDrop(stage.clone());
    let out = run_command_with_timeout_env(
        &tar_bin.to_string_lossy(),
        &[
            "-xzf",
            &tarball.to_string_lossy(),
            "--no-same-owner",
            "--no-same-permissions",
            "-C",
            &stage.to_string_lossy(),
        ],
        &[("LC_ALL", "C")],
        Duration::from_secs(120),
    );
    if out.code != 0 {
        return Err(format!(
            "could not extract themes bundle: {}",
            out.stderr.trim()
        ));
    }
    verify_and_chmod_tree(&stage)?;
    if !stage.join("libs/design-tokens/generated").is_dir() {
        return Err("extracted themes bundle is missing libs/design-tokens/generated".to_owned());
    }
    if !stage.join("THEME_VERSION").is_file()
        && let Some(version) = version_fallback
    {
        let _ = fs::write(stage.join("THEME_VERSION"), format!("{version}\n"));
    }

    let backup = if themes_dir.exists() {
        let bak = create_temp_dir_in(parent, "commonui-themes-bak", 0o755)?;
        let _ = fs::remove_dir(&bak);
        fs::rename(themes_dir, &bak)
            .map_err(|e| format!("could not back up existing themes bundle: {e}"))?;
        Some(bak)
    } else {
        None
    };
    if let Err(err) = fs::rename(&stage, themes_dir) {
        if let Some(bak) = &backup {
            let _ = fs::rename(bak, themes_dir);
        }
        return Err(format!("could not activate themes bundle: {err}"));
    }
    let _ = crate::sync_dir(parent);
    drop(stage_guard);
    if let Some(bak) = backup {
        let _ = fs::remove_dir_all(bak);
    }
    Ok(())
}

pub fn install_themes_release(
    client: &GitHubClient,
    release: &ThemesRelease,
    data_home: &Path,
) -> Result<(), String> {
    if parse_semver(&release.version_str).is_none() || !is_sha256_hex(&release.sha256_digest) {
        return Err("invalid CommonUI themes release metadata".to_owned());
    }
    let cache_dir = data_home.join(CONFIG_DIRECTORY).join("themes-cache");
    if fs::symlink_metadata(&cache_dir).is_ok_and(|m| m.file_type().is_symlink()) {
        return Err("themes cache directory must not be a symlink".to_owned());
    }
    let staged_tar = client.download_verified_to_dir(
        &release.download_url,
        &release.sha256_digest,
        &cache_dir,
        "commonui-themes",
        0o600,
        "application/octet-stream",
    )?;
    struct RemoveOnDrop(PathBuf);
    impl Drop for RemoveOnDrop {
        fn drop(&mut self) {
            let _ = fs::remove_file(&self.0);
        }
    }
    let _tar_guard = RemoveOnDrop(staged_tar.clone());
    let dest = themes_bundle_root(data_home);
    install_themes_tarball(&staged_tar, &dest, Some(&release.version_str))
}

pub fn setup_themes(
    apps_root: &Path,
    data_home: &Path,
    config_home: &Path,
    dry_run: bool,
    replace_foreign: bool,
) -> Result<ThemesSetupResult, String> {
    let roots = themes_source_roots(apps_root, data_home);
    if roots.is_empty() {
        return Ok(ThemesSetupResult {
            message: "No generated CommonUI themes available to install.".to_owned(),
            updated: false,
        });
    }
    let script = apps_root.join("scripts/setup_symlinks.py");
    if !script.is_file() {
        return Err("setup-symlinks helper is missing from the app checkout".to_owned());
    }
    // Prefer the first root containing generated themes so release bundles take
    // priority over a stale checkout without triggering destination collisions.
    let selected_root = vec![roots[0].clone()];
    let home_dir = std::env::var_os("HOME").map(|h| PathBuf::from(h).to_string_lossy().into_owned());
    let payload = json!({
        "script": script,
        "roots": selected_root,
        "data_home": data_home,
        "config_home": config_home,
        "home_dir": home_dir,
        "dry_run": dry_run,
        "replace_foreign": replace_foreign,
    });
    let bridge = r#"
import importlib.util, json, sys
from pathlib import Path
req = json.loads(sys.stdin.read())
spec = importlib.util.spec_from_file_location("commonui_setup_symlinks", req["script"])
mod = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = mod
spec.loader.exec_module(mod)
kwargs = {
    "data_home": Path(req["data_home"]),
    "config_home": Path(req["config_home"]),
    "kinds": ("themes",),
    "dry_run": req["dry_run"],
    "replace_foreign": req["replace_foreign"],
    "check_sdk": False,
}
if req.get("home_dir"):
    kwargs["home_dir"] = Path(req["home_dir"])
try:
    report = mod.setup_symlinks_for_roots([Path(p) for p in req["roots"]], **kwargs)
    print(json.dumps({
        "ok": True,
        "warnings": list(report.warnings),
        "outcomes": [
            {"kind": o.kind, "dest": str(o.destination), "status": o.status, "detail": o.detail or ""}
            for o in report.outcomes
        ],
    }))
except mod.SetupSymlinkError as err:
    print(json.dumps({"ok": False, "error": str(err)}))
"#;
    let output = Command::new("python3")
        .args(["-c", bridge])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .and_then(|mut child| {
            use std::io::Write;
            if let Some(mut stdin) = child.stdin.take() {
                let _ = stdin.write_all(payload.to_string().as_bytes());
            }
            child.wait_with_output()
        })
        .map_err(|e| format!("failed to run setup_symlinks helper for themes: {e}"))?;
    if !output.status.success() {
        return Err(String::from_utf8_lossy(&output.stderr).trim().to_owned());
    }
    let res: Value = serde_json::from_slice(&output.stdout)
        .map_err(|e| format!("invalid JSON from setup_symlinks helper: {e}"))?;
    if res.get("ok").and_then(Value::as_bool) != Some(true) {
        let err = res
            .get("error")
            .and_then(Value::as_str)
            .unwrap_or("theme setup failed")
            .to_owned();
        if err.starts_with("refusing to change runtime links:") {
            return Ok(ThemesSetupResult {
                message: format!("CommonUI themes blocked: {err}"),
                updated: false,
            });
        }
        return Err(err);
    }
    let mut changed = 0usize;
    let mut unchanged = 0usize;
    if let Some(outcomes) = res.get("outcomes").and_then(Value::as_array) {
        for o in outcomes {
            let status = o.get("status").and_then(Value::as_str).unwrap_or("");
            if status == "unchanged" {
                unchanged += 1;
            } else {
                changed += 1;
            }
        }
    }
    let message = if changed > 0 && dry_run {
        format!("CommonUI themes: {changed} would update, {unchanged} unchanged.")
    } else if changed > 0 {
        format!("CommonUI themes: {changed} updated, {unchanged} unchanged.")
    } else {
        format!("CommonUI themes up to date ({unchanged} unchanged).")
    };
    Ok(ThemesSetupResult {
        message,
        updated: changed > 0 && !dry_run,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU64, Ordering};

    static SEQ: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);
    impl TempDir {
        fn new(name: &str) -> Self {
            let path = std::env::temp_dir().join(format!(
                "commonui-themes-test-{name}-{}-{}",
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
    fn decode_latest_themes_release_picks_highest_verified_stable_release() {
        let digest = format!("sha256:{}", "a".repeat(64));
        let payload = serde_json::to_vec(&json!([
            {
                "tag_name": "commonui-themes-v0.0.2",
                "draft": false,
                "assets": [{"name": THEMES_ASSET_NAME, "id": 2, "state": "uploaded", "digest": digest}]
            },
            {
                "tag_name": "commonui-themes-v0.0.5",
                "draft": false,
                "prerelease": true,
                "assets": [{"name": THEMES_ASSET_NAME, "id": 5, "state": "uploaded", "digest": digest}]
            },
            {
                "tag_name": "commonui-themes-v0.0.4",
                "draft": true,
                "assets": [{"name": THEMES_ASSET_NAME, "id": 4, "state": "uploaded", "digest": digest}]
            },
            {
                "tag_name": "commonui-themes-v0.0.3",
                "draft": false,
                "assets": [{"name": THEMES_ASSET_NAME, "id": 3, "state": "uploaded", "digest": digest}]
            },
            {
                "tag_name": "commonui-themes-v0.0.9",
                "draft": false,
                "assets": [{"name": THEMES_ASSET_NAME, "id": 9, "state": "uploaded", "digest": "sha256:bad"}]
            }
        ]))
        .unwrap();
        let rel = decode_latest_themes_release_with_base(
            &payload,
            "owner/apps",
            "https://api.github.com",
        )
        .unwrap()
        .unwrap();
        assert_eq!(rel.version, (0, 0, 3));
        assert_eq!(rel.tag_name, "commonui-themes-v0.0.3");
        assert_eq!(rel.asset_id, 3);
    }

    #[test]
    fn install_themes_tarball_validates_and_replaces_atomically() {
        let tmp = TempDir::new("tarball");
        let src = tmp.0.join("src");
        let gen_vscode = src.join("libs/design-tokens/generated/vscode");
        fs::create_dir_all(&gen_vscode).unwrap();
        fs::write(gen_vscode.join("package.json"), "{\"name\":\"t\"}\n").unwrap();
        let tar_path = tmp.0.join("themes.tar.gz");
        let ok = Command::new("tar")
            .args(["-C", src.to_str().unwrap(), "-czf", tar_path.to_str().unwrap(), "."])
            .status()
            .unwrap();
        assert!(ok.success());

        let dest = tmp.0.join("commonui-themes");
        install_themes_tarball(&tar_path, &dest, Some("0.0.2")).unwrap();
        assert!(dest.join("libs/design-tokens/generated/vscode/package.json").is_file());
        assert_eq!(fs::read_to_string(dest.join("THEME_VERSION")).unwrap().trim(), "0.0.2");

        let evil_src = tmp.0.join("evil-src");
        fs::create_dir_all(evil_src.join("libs/design-tokens/generated/vscode")).unwrap();
        std::os::unix::fs::symlink("/etc/passwd", evil_src.join("libs/design-tokens/generated/link")).unwrap();
        let evil_tar = tmp.0.join("evil.tar.gz");
        let ok = Command::new("tar")
            .args(["-C", evil_src.to_str().unwrap(), "-czf", evil_tar.to_str().unwrap(), "."])
            .status()
            .unwrap();
        assert!(ok.success());
        assert!(install_themes_tarball(&evil_tar, &dest, Some("0.0.3")).is_err());
        assert_eq!(fs::read_to_string(dest.join("THEME_VERSION")).unwrap().trim(), "0.0.2");
    }
}
