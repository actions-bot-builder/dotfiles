use crate::config::{CONFIG_DIRECTORY, DEFAULT_REPO, SUDO_SECRET_SCHEMA};
use crate::github::GitHubClient;
use crate::systemd::{run_command_with_timeout, run_command_with_timeout_env};
use crate::{
    BUILD_REVISION, BUILD_VERSION, FileLock, ParsedUrl, atomic_write, create_temp_file_in,
    is_full_revision, is_sha256_hex, is_valid_repo, parse_semver, parse_unpadded_u64, set_mode,
    which,
};
use serde_json::Value;
use std::fs::{self, File};
use std::os::unix::fs::PermissionsExt;
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::Duration;

pub const DEFAULT_GITHUB_API_ROOT: &str = "https://api.github.com";
pub const RELEASE_TAG_PREFIX: &str = "commonui-installer-v";
pub const DEFAULT_ASSET_NAME: &str = "commonui-installer-x86_64-unknown-linux-gnu";
pub const SDK_QML_ROOT: &str = "/usr/lib/qt6/qml";
pub const SDK_QML_FILES: [&str; 15] = [
    "CommonUi/qmldir",
    "CommonUi/Theme.qml",
    "CommonUi/ThemePalette.qml",
    "CommonUi/ThemeAliases.js",
    "CommonUi/Tokens.qml",
    "CommonUi/Services.js",
    "CommonUi/HelperAccess.qml",
    "CommonUi/TextAccess.qml",
    "CommonUi/icons/memory.svg",
    "CommonUi/ThemeBridge/qmldir",
    "CommonUi/ThemeBridge/libcommonui_theme_bridge.so",
    "CommonUi/Helpers/qmldir",
    "CommonUi/Helpers/libcommonui_helpers.so",
    "Watchers/Native/qmldir",
    "Watchers/Native/libwatchersnativeplugin.so",
];

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SelfUpdateRelease {
    pub tag_name: String,
    pub version: (u64, u64, u64),
    pub version_str: String,
    pub asset_name: String,
    pub asset_id: u64,
    pub download_url: String,
    pub sha256_digest: String,
    pub commit_sha: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum UpdateOutcome {
    UpToDate,
    Updated(SelfUpdateRelease),
    NotWritable(SelfUpdateRelease),
}

pub fn decode_revision_response(payload: &[u8]) -> Result<String, String> {
    let val: Value = serde_json::from_slice(payload).map_err(|_| "GitHub returned an invalid installer revision".to_owned())?;
    val.as_object()
        .and_then(|o| o.get("sha"))
        .and_then(Value::as_str)
        .filter(|s| is_full_revision(s))
        .map(str::to_owned)
        .ok_or_else(|| "GitHub returned an invalid installer revision".to_owned())
}

fn extract_built_from_sha(body: &str) -> Option<String> {
    let rest = body.split_once("Built from ")?.1;
    let candidate = rest.get(..40)?;
    (is_full_revision(candidate) && rest.as_bytes().get(40) == Some(&b'.')).then(|| candidate.to_owned())
}

pub fn decode_latest_installer_release_with_base(
    payload: &[u8],
    repo: &str,
    asset_name: &str,
    api_root: &str,
) -> Result<Option<SelfUpdateRelease>, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    let val: Value = serde_json::from_slice(payload).map_err(|_| "could not decode installer releases".to_owned())?;
    let list = val.as_array().ok_or_else(|| "GitHub returned an invalid installer release list".to_owned())?;
    let api_trimmed = api_root.trim_end_matches('/');
    let mut best: Option<SelfUpdateRelease> = None;
    for release in list {
        let Some(obj) = release.as_object() else { continue };
        if obj.get("draft").and_then(Value::as_bool) == Some(true)
            || obj.get("prerelease").and_then(Value::as_bool) == Some(true)
        {
            continue;
        }
        let Some(tag) = obj.get("tag_name").and_then(Value::as_str) else { continue };
        let Some(ver_str) = tag.strip_prefix(RELEASE_TAG_PREFIX) else { continue };
        let Some(ver) = parse_semver(ver_str) else { continue };
        let Some(assets) = obj.get("assets").and_then(Value::as_array) else { continue };
        let Some(asset) = assets.iter().find(|a| {
            a.get("name").and_then(Value::as_str) == Some(asset_name)
                && a.get("state").and_then(Value::as_str).unwrap_or("uploaded") == "uploaded"
        }) else {
            continue;
        };
        let Some(asset_id) = asset.get("id").and_then(Value::as_u64).filter(|&id| id > 0) else { continue };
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
        let candidate = SelfUpdateRelease {
            tag_name: tag.to_owned(),
            version: ver,
            version_str: ver_str.to_owned(),
            asset_name: asset_name.to_owned(),
            asset_id,
            download_url: format!("{api_trimmed}/repos/{repo}/releases/assets/{asset_id}"),
            sha256_digest: sha256_hex.to_owned(),
            commit_sha: obj.get("body").and_then(Value::as_str).and_then(extract_built_from_sha),
        };
        if best.as_ref().is_none_or(|b| candidate.version > b.version) {
            best = Some(candidate);
        }
    }
    Ok(best)
}

pub fn decode_latest_installer_release(
    payload: &[u8],
    repo: &str,
    asset_name: &str,
) -> Result<Option<SelfUpdateRelease>, String> {
    decode_latest_installer_release_with_base(payload, repo, asset_name, DEFAULT_GITHUB_API_ROOT)
}

pub fn check_for_self_update_with_api_root(
    client: &GitHubClient,
    repo: &str,
    api_root: &str,
    allow_any_link_host: bool,
    asset_name: &str,
    current_version: &str,
    force: bool,
) -> Result<Option<SelfUpdateRelease>, String> {
    let cur = parse_semver(current_version).ok_or_else(|| format!("invalid current version: {current_version}"))?;
    let api_trimmed = api_root.trim_end_matches('/');
    let mut url = format!("{api_trimmed}/repos/{repo}/releases?per_page=100&page=1");
    let mut best: Option<SelfUpdateRelease> = None;
    let mut visited = std::collections::HashSet::new();
    visited.insert(url.clone());

    for _ in 0..100 {
        let (body, link) = client.get_json(&url)?;
        if let Some(cand) = decode_latest_installer_release_with_base(&body, repo, asset_name, api_trimmed)?
            && best.as_ref().is_none_or(|b| cand.version > b.version)
        {
            best = Some(cand);
        }
        let next = if allow_any_link_host {
            extract_any_next_link(&link)
        } else {
            crate::manifest::github_next_page_url(&link, Some(repo))?
        };
        let Some(next_url) = next else { break };
        if !visited.insert(next_url.clone()) {
            break;
        }
        url = next_url;
    }
    Ok(best.filter(|rel| force || rel.version > cur))
}

fn extract_any_next_link(link_header: &str) -> Option<String> {
    for entry in link_header.split(',') {
        let mut parts = entry.split(';');
        let url_part = parts.next()?.trim().strip_prefix('<')?;
        let end = url_part.find('>')?;
        let has_next = parts.any(|attr| {
            attr.trim().split_once('=').is_some_and(|(k, v)| {
                k.trim().eq_ignore_ascii_case("rel")
                    && v.trim().trim_matches('"').split_whitespace().any(|r| r == "next")
            })
        });
        if has_next {
            return Some(url_part[..end].to_owned());
        }
    }
    None
}

pub fn check_for_self_update(
    client: &GitHubClient,
    repo: &str,
    releases_url_override: Option<&str>,
    asset_name: &str,
    current_version: &str,
    force: bool,
) -> Result<Option<SelfUpdateRelease>, String> {
    if let Some(raw) = releases_url_override {
        let cur = parse_semver(current_version).ok_or_else(|| format!("invalid current version: {current_version}"))?;
        let (body, _) = client.get_json(raw)?;
        let best = decode_latest_installer_release(&body, repo, asset_name)?;
        return Ok(best.filter(|rel| force || rel.version > cur));
    }
    check_for_self_update_with_api_root(client, repo, DEFAULT_GITHUB_API_ROOT, false, asset_name, current_version, force)
}

pub fn verify_candidate_binary(path: &Path, expected_version: &str) -> Result<(), String> {
    let out = run_command_with_timeout(&path.to_string_lossy(), &["--version"], Duration::from_secs(10));
    if out.code != 0 {
        return Err(format!("candidate binary failed --version check (exit {}): {}", out.code, out.stderr.trim()));
    }
    if !out.stdout.split_whitespace().any(|tok| tok == expected_version) {
        return Err(format!("candidate binary reported unexpected version '{}'; expected '{expected_version}'", out.stdout.trim()));
    }
    Ok(())
}

pub fn resolve_self_binary_path() -> Result<PathBuf, String> {
    let exe = std::env::current_exe().map_err(|e| format!("could not determine executable path: {e}"))?;
    let raw = exe.to_string_lossy();
    Ok(PathBuf::from(raw.strip_suffix(" (deleted)").unwrap_or(&raw)))
}

pub fn is_cargo_target_binary(path: &Path) -> bool {
    let Some(profile_dir) = path.parent() else {
        return false;
    };
    let Some(profile) = profile_dir.file_name().and_then(|n| n.to_str()) else {
        return false;
    };
    if !matches!(profile, "debug" | "release") {
        return false;
    }
    let mut dir = profile_dir.parent();
    for _ in 0..2 {
        let Some(candidate) = dir else {
            return false;
        };
        if candidate.file_name().and_then(|n| n.to_str()) == Some("target")
            && candidate.parent().is_some_and(|p| p.join("Cargo.toml").is_file())
        {
            return true;
        }
        dir = candidate.parent();
    }
    false
}

pub fn is_target_writable(target: &Path) -> bool {
    let Some(parent) = target.parent() else { return false };
    crate::create_temp_file_in(parent, "perm-probe", 0o600)
        .map(|(p, f)| {
            drop(f);
            let _ = fs::remove_file(p);
            true
        })
        .unwrap_or(false)
}

pub fn atomic_replace_executable(target: &Path, staged: &Path) -> Result<(), String> {
    let parent = target.parent().ok_or_else(|| "target binary has no parent directory".to_owned())?;
    let f = File::open(staged).map_err(|e| format!("could not open staged binary: {e}"))?;
    set_mode(&f, 0o755).map_err(|e| format!("could not chmod staged binary: {e}"))?;
    drop(f);

    let backup = if target.exists() && !fs::symlink_metadata(target).is_ok_and(|m| m.file_type().is_symlink()) {
        let (bak, bak_file) = create_temp_file_in(parent, "commonui-installer-bak", 0o755)
            .map_err(|e| format!("could not create backup file: {e}"))?;
        drop(bak_file);
        if let Err(err) = fs::copy(target, &bak) {
            let _ = fs::remove_file(&bak);
            return Err(format!("could not back up current binary: {err}"));
        }
        let _ = fs::set_permissions(&bak, fs::Permissions::from_mode(0o755));
        Some(bak)
    } else {
        None
    };

    if let Err(err) = fs::rename(staged, target) {
        if let Some(bak) = &backup {
            let _ = fs::remove_file(bak);
        }
        return Err(format!("could not replace executable {}: {err}", target.display()));
    }
    if let Err(err) = crate::sync_dir(parent) {
        if let Some(bak) = &backup {
            let _ = fs::rename(bak, target);
            let _ = crate::sync_dir(parent);
        }
        return Err(format!("could not fsync binary directory: {err}"));
    }
    if let Some(bak) = backup {
        let _ = fs::remove_file(bak);
    }
    Ok(())
}

pub fn perform_self_update_with_api_root(
    client: &GitHubClient,
    repo: &str,
    data_home: &Path,
    target_exe: &Path,
    asset_name: &str,
    current_version: &str,
    api_root: &str,
    allow_any_link_host: bool,
    force: bool,
) -> Result<UpdateOutcome, String> {
    let lock_path = data_home.join(CONFIG_DIRECTORY).join("self-update.lock");
    let _lock = FileLock::acquire_exclusive(&lock_path, "self-update lock")?;
    let Some(release) = check_for_self_update_with_api_root(
        client,
        repo,
        api_root,
        allow_any_link_host,
        asset_name,
        current_version,
        force,
    )?
    else {
        return Ok(UpdateOutcome::UpToDate);
    };
    if !is_target_writable(target_exe) {
        return Ok(UpdateOutcome::NotWritable(release));
    }
    let parent = target_exe.parent().ok_or_else(|| "target binary has no parent directory".to_owned())?;
    let staged = client.download_verified_to_dir(
        &release.download_url,
        &release.sha256_digest,
        parent,
        "commonui-installer-update",
        0o755,
        "application/octet-stream",
    )?;
    if let Err(err) = verify_candidate_binary(&staged, &release.version_str) {
        let _ = fs::remove_file(&staged);
        return Err(err);
    }
    if let Err(err) = atomic_replace_executable(target_exe, &staged) {
        let _ = fs::remove_file(&staged);
        return Err(err);
    }
    Ok(UpdateOutcome::Updated(release))
}

pub fn perform_self_update(
    client: &GitHubClient,
    repo: &str,
    data_home: &Path,
    target_exe: &Path,
    asset_name: &str,
    current_version: &str,
    releases_url_override: Option<&str>,
    force: bool,
) -> Result<UpdateOutcome, String> {
    if let Some(url) = releases_url_override {
        let lock_path = data_home.join(CONFIG_DIRECTORY).join("self-update.lock");
        let _lock = FileLock::acquire_exclusive(&lock_path, "self-update lock")?;
        let Some(release) = check_for_self_update(client, repo, Some(url), asset_name, current_version, force)? else {
            return Ok(UpdateOutcome::UpToDate);
        };
        if !is_target_writable(target_exe) {
            return Ok(UpdateOutcome::NotWritable(release));
        }
        let parent = target_exe.parent().ok_or_else(|| "target binary has no parent directory".to_owned())?;
        let staged = client.download_verified_to_dir(&release.download_url, &release.sha256_digest, parent, "commonui-installer-update", 0o755, "application/octet-stream")?;
        if let Err(err) = verify_candidate_binary(&staged, &release.version_str) {
            let _ = fs::remove_file(&staged);
            return Err(err);
        }
        if let Err(err) = atomic_replace_executable(target_exe, &staged) {
            let _ = fs::remove_file(&staged);
            return Err(err);
        }
        return Ok(UpdateOutcome::Updated(release));
    }
    perform_self_update_with_api_root(client, repo, data_home, target_exe, asset_name, current_version, DEFAULT_GITHUB_API_ROOT, false, force)
}

pub fn reexec_self(target_exe: &Path, args: &[String]) -> String {
    let err = Command::new(target_exe).args(args).exec();
    format!("could not re-exec updated binary {}: {err}", target_exe.display())
}

pub fn current_version_banner() -> String {
    if BUILD_REVISION.is_empty() {
        format!("commonui-installer {BUILD_VERSION}")
    } else {
        format!("commonui-installer {BUILD_VERSION} ({BUILD_REVISION})")
    }
}

pub fn process_start_time(pid: u32) -> Option<String> {
    let stat = fs::read_to_string(format!("/proc/{pid}/stat")).ok()?;
    let after = stat.rsplit_once(')')?.1;
    after.split_whitespace().nth(19).map(str::to_owned)
}

pub fn sdk_runtime_present(qml_root: Option<&Path>) -> bool {
    let root = qml_root.unwrap_or_else(|| Path::new(SDK_QML_ROOT));
    SDK_QML_FILES.iter().all(|rel| fs::metadata(root.join(rel)).is_ok_and(|m| m.is_file() && m.len() > 0))
}

pub fn required_sdk_version(apps_root: &Path) -> Option<String> {
    for rel in ["commonui-sdk.required", "commonui-sdk/VERSION"] {
        let cand = apps_root.join(rel);
        if fs::symlink_metadata(&cand).is_ok_and(|m| !m.file_type().is_symlink() && m.is_file())
            && let Ok(text) = fs::read_to_string(&cand)
        {
            let trimmed = text.trim();
            if let Some(patch) = trimmed.strip_prefix("0.0.") && parse_unpadded_u64(patch).is_some() {
                return Some(trimmed.to_owned());
            }
        }
    }
    None
}

pub fn sdk_health_issue(apps_root: &Path, qml_root: Option<&Path>) -> Option<String> {
    if !sdk_runtime_present(qml_root) {
        return Some("CommonUI SDK QML runtime files are missing".to_owned());
    }
    let version = required_sdk_version(apps_root)?;
    let pacman = which("pacman")?;
    if run_command_with_timeout(&pacman.to_string_lossy(), &["-T", &format!("commonui-sdk>={version}")], Duration::from_secs(30)).code != 0 {
        return Some(format!("commonui-sdk >= {version} is not installed"));
    }
    let probe = apps_root.join("scripts/check_commonui_sdk.py");
    if !probe.is_file() {
        return Some("CommonUI SDK probe helper is missing".to_owned());
    }
    let res = run_command_with_timeout("python3", &[&probe.to_string_lossy(), &version], Duration::from_secs(30));
    if res.code != 0 {
        let detail = if !res.stderr.trim().is_empty() { res.stderr.trim() } else if !res.stdout.trim().is_empty() { res.stdout.trim() } else { "CommonUI SDK probe failed" };
        return Some(detail.to_owned());
    }
    None
}

pub fn sdk_health_issue_is_repairable(issue: &str) -> bool {
    let lower = issue.to_ascii_lowercase();
    !lower.contains("shadow") && !lower.contains("move the conflicting")
}

pub fn package_failure_hint(detail: &str) -> &'static str {
    let lower = detail.to_ascii_lowercase();
    if lower.contains("could not get lock") || lower.contains("unable to lock database") || lower.contains("database is locked") {
        "pacman database is locked by another process"
    } else if lower.contains("could not resolve host") || lower.contains("failed retrieving file") || lower.contains("failed to synchronize") || lower.contains("mirror") {
        "package mirror or network error"
    } else if lower.contains("dismissed") || lower.contains("not authorized") || lower.contains("authentication agent") || lower.contains("polkit") || lower.contains("cancelled") {
        "authorization was cancelled or denied"
    } else {
        ""
    }
}

struct RemoveOnDrop(PathBuf);
impl Drop for RemoveOnDrop {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.0);
    }
}

pub fn repair_sdk_package(client: &GitHubClient, version: &str, data_home: &Path) -> Result<(), String> {
    let Some(patch) = version.strip_prefix("0.0.") else {
        return Err("the requested CommonUI SDK version is invalid".to_owned());
    };
    if parse_unpadded_u64(patch).is_none() {
        return Err("the requested CommonUI SDK version is invalid".to_owned());
    }
    let pacman = which("pacman").ok_or_else(|| "pacman is unavailable".to_owned())?;
    let tag = format!("commonui-sdk-v{version}");
    let asset_name = format!("commonui-sdk-{version}-1-x86_64.pkg.tar.zst");
    let (meta_bytes, _) = client.get_json(&format!("{DEFAULT_GITHUB_API_ROOT}/repos/{DEFAULT_REPO}/releases/tags/{tag}"))?;
    let meta: Value = serde_json::from_slice(&meta_bytes).map_err(|_| "invalid SDK release JSON".to_owned())?;
    let assets = meta.get("assets").and_then(Value::as_array).ok_or_else(|| "missing SDK assets".to_owned())?;
    let asset = assets
        .iter()
        .find(|a| {
            a.get("name").and_then(Value::as_str) == Some(asset_name.as_str())
                && a.get("state").and_then(Value::as_str).unwrap_or("uploaded") == "uploaded"
        })
        .ok_or_else(|| format!("SDK package {asset_name} missing from release {tag}"))?;
    let asset_id = asset
        .get("id")
        .and_then(Value::as_u64)
        .filter(|&id| id > 0)
        .ok_or_else(|| "invalid SDK asset id".to_owned())?;
    let digest = asset
        .get("digest")
        .and_then(Value::as_str)
        .and_then(|d| d.strip_prefix("sha256:"))
        .filter(|h| is_sha256_hex(h))
        .ok_or_else(|| "invalid SDK asset digest".to_owned())?;
    if let Some(browser_url) = asset.get("browser_download_url").and_then(Value::as_str) {
        let Some(parsed) = ParsedUrl::parse(browser_url) else {
            return Err("invalid SDK asset download URL".to_owned());
        };
        if parsed.scheme != "https"
            || parsed.host != "github.com"
            || parsed.has_userinfo
            || parsed.port.is_some()
        {
            return Err("invalid SDK asset download URL".to_owned());
        }
    }
    let sdk_dir = data_home.join(CONFIG_DIRECTORY).join("sdk-cache");
    if fs::symlink_metadata(&sdk_dir).is_ok_and(|m| m.file_type().is_symlink()) {
        return Err("CommonUI SDK cache directory must not be a symlink".to_owned());
    }
    fs::create_dir_all(&sdk_dir).map_err(|e| format!("could not create SDK cache dir: {e}"))?;
    let _ = fs::set_permissions(&sdk_dir, fs::Permissions::from_mode(0o700));
    let downloaded = client.download_verified_to_dir(
        &format!("{DEFAULT_GITHUB_API_ROOT}/repos/{DEFAULT_REPO}/releases/assets/{asset_id}"),
        digest,
        &sdk_dir,
        "commonui-sdk",
        0o600,
        "application/octet-stream",
    )?;
    let pkg = sdk_dir.join(&asset_name);
    if fs::symlink_metadata(&pkg).is_ok_and(|m| m.file_type().is_symlink()) {
        let _ = fs::remove_file(&downloaded);
        return Err("CommonUI SDK cache file must not be a symlink".to_owned());
    }
    if let Err(err) = fs::rename(&downloaded, &pkg) {
        let _ = fs::remove_file(&downloaded);
        return Err(format!("could not stage SDK package: {err}"));
    }
    let _pkg_guard = RemoveOnDrop(pkg.clone());

    let mut installed = false;
    if let (Some(sudo), Some(secret_tool)) = (which("sudo"), which("secret-tool"))
        && crate::config::stored_sudo_password().is_some()
    {
        let helper = sdk_dir.join("sudo-askpass.sh");
        let body = format!(
            "#!/bin/sh\nexec {} lookup {} {}\n",
            crate::desktop::shell_quote(&secret_tool.to_string_lossy()),
            SUDO_SECRET_SCHEMA[0],
            SUDO_SECRET_SCHEMA[1]
        );
        if atomic_write(&helper, body.as_bytes(), 0o700).is_ok() {
            let _helper_guard = RemoveOnDrop(helper.clone());
            let helper_str = helper.to_string_lossy().into_owned();
            let sudo_str = sudo.to_string_lossy().into_owned();
            let pacman_str = pacman.to_string_lossy().into_owned();
            let pkg_str = pkg.to_string_lossy().into_owned();
            let out = run_command_with_timeout_env(
                &sudo_str,
                &["-A", "-k", "--", &pacman_str, "-U", "--noconfirm", &pkg_str],
                &[("SUDO_ASKPASS", &helper_str)],
                Duration::from_secs(600),
            );
            installed = out.code == 0;
        }
    }
    if !installed {
        let pkexec = which("pkexec").ok_or_else(|| "pkexec is unavailable for SDK repair".to_owned())?;
        let out = run_command_with_timeout(
            &pkexec.to_string_lossy(),
            &[&pacman.to_string_lossy(), "-U", "--noconfirm", &pkg.to_string_lossy()],
            Duration::from_secs(600),
        );
        if out.code != 0 {
            let hint = package_failure_hint(&out.stderr);
            return Err(format!(
                "pacman could not install CommonUI SDK {version}{}",
                if hint.is_empty() { String::new() } else { format!(" ({hint})") }
            ));
        }
    }
    if !sdk_runtime_present(None) {
        return Err("CommonUI SDK installed but its QML modules are still missing".to_owned());
    }
    if let Some(ctl) = which("systemctl") {
        let _ = run_command_with_timeout(
            &ctl.to_string_lossy(),
            &["--user", "try-restart", "plasma-plasmashell.service"],
            Duration::from_secs(30),
        );
    }
    Ok(())
}
