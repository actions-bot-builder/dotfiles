use crate::config::{CONFIG_DIRECTORY, DEFAULT_REPO, SUDO_SECRET_SCHEMA};
use crate::github::GitHubClient;
use crate::manifest::safe_relative_path;
use crate::systemd::{
    CmdOutput, restart_service_unit, run_command_with_timeout, run_command_with_timeout_env,
};
use crate::{
    BUILD_REVISION, BUILD_VERSION, FileLock, ParsedUrl, atomic_write, create_temp_file_in,
    is_full_revision, is_sha256_hex, is_valid_repo, parse_semver, parse_unpadded_u64, set_mode,
    sha256_file, which,
};
use serde_json::Value;
use std::fs::{self, File};
use std::os::unix::fs::PermissionsExt;
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

pub const DEFAULT_GITHUB_API_ROOT: &str = "https://api.github.com";

/// Validate a configurable GitHub API base URL. Plain HTTP is accepted only
/// for loopback addresses so local mock servers work in tests.
pub fn normalize_github_api_base(raw: &str) -> Result<String, String> {
    let trimmed = raw.trim().trim_end_matches('/');
    let Some(parsed) = ParsedUrl::parse(trimmed) else {
        return Err("GitHub API base URL must be an absolute URL".to_owned());
    };
    if parsed.has_userinfo || !parsed.path.is_empty() || parsed.query.is_some() || parsed.fragment.is_some() {
        return Err(
            "GitHub API base URL must not include credentials, a path, a query, or a fragment"
                .to_owned(),
        );
    }
    let loopback_http = parsed.scheme == "http"
        && matches!(parsed.host.as_str(), "127.0.0.1" | "localhost" | "::1");
    if parsed.scheme != "https" && !loopback_http {
        return Err(
            "GitHub API base URL must use https (http is allowed only for loopback test servers)"
                .to_owned(),
        );
    }
    let host = if parsed.host.contains(':') {
        format!("[{}]", parsed.host)
    } else {
        parsed.host.clone()
    };
    let port = match (parsed.scheme.as_str(), parsed.port) {
        ("http", Some(80)) | ("https", Some(443)) | (_, None) => String::new(),
        (_, Some(port)) => format!(":{port}"),
    };
    Ok(format!("{}://{host}{port}", parsed.scheme))
}

pub fn github_api_base_https_only(base: &str) -> bool {
    ParsedUrl::parse(base.trim_end_matches('/')).is_none_or(|parsed| parsed.scheme != "http")
}
pub const RELEASE_TAG_PREFIX: &str = "commonui-installer-v";
pub const DEFAULT_ASSET_NAME: &str = "commonui-installer-x86_64-unknown-linux-gnu";
pub const DEFAULT_PAYLOAD_ASSET_NAME: &str = "commonui-installer-payload.tar.gz";
pub const SDK_RELEASE_TAG_PREFIX: &str = "commonui-sdk-v";
pub const EMBEDDED_SERVICE_UNIT: &str = include_str!("../systemd/commonui-installer.service");
pub const SDK_QML_ROOT: &str = "/usr/lib/qt6/qml";
const SDK_SHADOW_MESSAGE: &str = "earlier QML import paths shadow the installed SDK: ";
const SDK_SHADOW_MODULES: [&str; 4] = [
    "CommonUi",
    "CommonUi/ThemeBridge",
    "CommonUi/Helpers",
    "Watchers/Native",
];
static SDK_SHADOW_BACKUP_COUNTER: AtomicU64 = AtomicU64::new(0);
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
pub struct PayloadAsset {
    pub asset_name: String,
    pub asset_id: u64,
    pub download_url: String,
    pub sha256_digest: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SdkRelease {
    pub tag_name: String,
    pub version: (u64, u64, u64),
    pub version_str: String,
    pub asset_name: String,
    pub asset_id: u64,
    pub download_url: String,
    pub sha256_digest: String,
}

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
    pub payload: Option<PayloadAsset>,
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
        let raw_payload = assets.iter().find(|a| {
            a.get("name").and_then(Value::as_str) == Some(DEFAULT_PAYLOAD_ASSET_NAME)
                && a.get("state").and_then(Value::as_str).unwrap_or("uploaded") == "uploaded"
        });
        let payload = if let Some(p_asset) = raw_payload {
            let Some(pid) = p_asset.get("id").and_then(Value::as_u64).filter(|&id| id > 0) else {
                continue;
            };
            let Some(pdigest) = p_asset
                .get("digest")
                .and_then(Value::as_str)
                .and_then(|d| d.strip_prefix("sha256:"))
                .filter(|h| is_sha256_hex(h))
            else {
                continue;
            };
            if let Some(browser_url) = p_asset.get("browser_download_url").and_then(Value::as_str) {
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
            Some(PayloadAsset {
                asset_name: DEFAULT_PAYLOAD_ASSET_NAME.to_owned(),
                asset_id: pid,
                download_url: format!("{api_trimmed}/repos/{repo}/releases/assets/{pid}"),
                sha256_digest: pdigest.to_owned(),
            })
        } else {
            None
        };
        let candidate = SelfUpdateRelease {
            tag_name: tag.to_owned(),
            version: ver,
            version_str: ver_str.to_owned(),
            asset_name: asset_name.to_owned(),
            asset_id,
            download_url: format!("{api_trimmed}/repos/{repo}/releases/assets/{asset_id}"),
            sha256_digest: sha256_hex.to_owned(),
            commit_sha: obj.get("body").and_then(Value::as_str).and_then(extract_built_from_sha),
            payload,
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

pub fn decode_latest_sdk_release_with_base(
    payload: &[u8],
    repo: &str,
    api_root: &str,
) -> Result<Option<SdkRelease>, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    let val: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode CommonUI SDK releases".to_owned())?;
    let list = val
        .as_array()
        .ok_or_else(|| "GitHub returned an invalid CommonUI SDK release list".to_owned())?;
    let api_trimmed = api_root.trim_end_matches('/');
    let mut best: Option<SdkRelease> = None;
    for release in list {
        let Some(obj) = release.as_object() else { continue };
        if obj.get("draft").and_then(Value::as_bool) == Some(true)
            || obj.get("prerelease").and_then(Value::as_bool) == Some(true)
        {
            continue;
        }
        let Some(tag) = obj.get("tag_name").and_then(Value::as_str) else { continue };
        let Some(ver_str) = tag.strip_prefix(SDK_RELEASE_TAG_PREFIX) else { continue };
        let Some(ver) = parse_semver(ver_str) else { continue };
        let asset_name = format!("commonui-sdk-{ver_str}-1-x86_64.pkg.tar.zst");
        let Some(assets) = obj.get("assets").and_then(Value::as_array) else { continue };
        let Some(asset) = assets.iter().find(|a| {
            a.get("name").and_then(Value::as_str) == Some(asset_name.as_str())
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
        let candidate = SdkRelease {
            tag_name: tag.to_owned(),
            version: ver,
            version_str: ver_str.to_owned(),
            asset_name,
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

pub fn decode_latest_sdk_release(payload: &[u8], repo: &str) -> Result<Option<SdkRelease>, String> {
    decode_latest_sdk_release_with_base(payload, repo, DEFAULT_GITHUB_API_ROOT)
}

pub fn fetch_latest_sdk_release_with_api_root(
    client: &GitHubClient,
    repo: &str,
    api_root: &str,
    allow_any_link_host: bool,
) -> Result<Option<SdkRelease>, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    let api_trimmed = api_root.trim_end_matches('/');
    let mut url = format!("{api_trimmed}/repos/{repo}/releases?per_page=100&page=1");
    let mut best: Option<SdkRelease> = None;
    let mut visited = std::collections::HashSet::new();
    visited.insert(url.clone());
    for _ in 0..100 {
        let (body, link) = client.get_json(&url)?;
        if let Some(candidate) =
            decode_latest_sdk_release_with_base(&body, repo, api_trimmed)?
            && best.as_ref().is_none_or(|current| candidate.version > current.version)
        {
            best = Some(candidate);
        }
        let next = if allow_any_link_host {
            extract_any_next_link(&link)
        } else {
            crate::manifest::github_next_page_url_with_base(&link, Some(repo), api_trimmed)?
        };
        let Some(next_url) = next else { break };
        if !visited.insert(next_url.clone()) {
            break;
        }
        url = next_url;
    }
    Ok(best)
}

pub fn sdk_release_satisfies(release: &SdkRelease, required_version: &str) -> Result<(), String> {
    let required = parse_semver(required_version)
        .ok_or_else(|| "the requested CommonUI SDK version is invalid".to_owned())?;
    if release.version < required {
        return Err(format!(
            "latest available CommonUI SDK {} does not satisfy required {required_version}",
            release.version_str
        ));
    }
    Ok(())
}

pub fn resolve_sdk_release(
    client: &GitHubClient,
    repo: &str,
    api_root: &str,
    required_version: &str,
    latest_known: Option<&SdkRelease>,
    allow_any_link_host: bool,
) -> Result<SdkRelease, String> {
    let required = parse_semver(required_version)
        .ok_or_else(|| "the requested CommonUI SDK version is invalid".to_owned())?;
    let release = match latest_known {
        Some(release) if release.version >= required => release.clone(),
        _ => fetch_latest_sdk_release_with_api_root(
            client,
            repo,
            api_root,
            allow_any_link_host,
        )?
        .ok_or_else(|| {
            format!("no published CommonUI SDK release is available for >= {required_version}")
        })?,
    };
    sdk_release_satisfies(&release, required_version)?;
    Ok(release)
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
            crate::manifest::github_next_page_url_with_base(&link, Some(repo), api_trimmed)?
        };
        let Some(next_url) = next else { break };
        if !visited.insert(next_url.clone()) {
            break;
        }
        url = next_url;
    }
    Ok(best.filter(|rel| if force { rel.version >= cur } else { rel.version > cur }))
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
        return Ok(best.filter(|rel| if force { rel.version >= cur } else { rel.version > cur }));
    }
    check_for_self_update_with_api_root(client, repo, DEFAULT_GITHUB_API_ROOT, false, asset_name, current_version, force)
}

pub fn verify_candidate_binary(path: &Path, expected_version: &str) -> Result<(), String> {
    let mut out = run_command_with_timeout(&path.to_string_lossy(), &["--version"], Duration::from_secs(10));
    for _ in 0..20 {
        if out.code == 127 && out.stderr.contains("Text file busy") {
            std::thread::sleep(Duration::from_millis(50));
            out = run_command_with_timeout(&path.to_string_lossy(), &["--version"], Duration::from_secs(10));
        } else {
            break;
        }
    }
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

#[derive(Clone, Copy)]
pub struct SelfUpdateRequest<'a> {
    pub repo: &'a str,
    pub data_home: &'a Path,
    pub target_exe: &'a Path,
    pub asset_name: &'a str,
    pub current_version: &'a str,
    pub api_root: &'a str,
    pub allow_any_link_host: bool,
    pub force: bool,
}

pub fn perform_self_update_with_api_root(
    client: &GitHubClient,
    request: SelfUpdateRequest<'_>,
) -> Result<UpdateOutcome, String> {
    let SelfUpdateRequest {
        repo,
        data_home,
        target_exe,
        asset_name,
        current_version,
        api_root,
        allow_any_link_host,
        force,
    } = request;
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
    if let Some(payload) = &release.payload
        && let Err(err) = download_and_install_payload(client, payload, data_home)
    {
        let _ = fs::remove_file(&staged);
        return Err(err);
    }
    if let Err(err) = atomic_replace_executable(target_exe, &staged) {
        let _ = fs::remove_file(&staged);
        return Err(err);
    }
    Ok(UpdateOutcome::Updated(release))
}

#[derive(Clone, Copy)]
pub struct SelfUpdateOverride<'a> {
    pub repo: &'a str,
    pub data_home: &'a Path,
    pub target_exe: &'a Path,
    pub asset_name: &'a str,
    pub current_version: &'a str,
    pub releases_url_override: Option<&'a str>,
    pub force: bool,
}

pub fn perform_self_update(
    client: &GitHubClient,
    request: SelfUpdateOverride<'_>,
) -> Result<UpdateOutcome, String> {
    let SelfUpdateOverride {
        repo,
        data_home,
        target_exe,
        asset_name,
        current_version,
        releases_url_override,
        force,
    } = request;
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
        if let Some(payload) = &release.payload
            && let Err(err) = download_and_install_payload(client, payload, data_home)
        {
            let _ = fs::remove_file(&staged);
            return Err(err);
        }
        if let Err(err) = atomic_replace_executable(target_exe, &staged) {
            let _ = fs::remove_file(&staged);
            return Err(err);
        }
        return Ok(UpdateOutcome::Updated(release));
    }
    perform_self_update_with_api_root(
        client,
        SelfUpdateRequest {
            repo,
            data_home,
            target_exe,
            asset_name,
            current_version,
            api_root: DEFAULT_GITHUB_API_ROOT,
            allow_any_link_host: false,
            force,
        },
    )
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

pub fn required_sdk_version_for_roots(apps_root: &Path, roots: &[PathBuf]) -> Option<String> {
    let mut best: Option<((u64, u64, u64), String)> = None;
    for root in roots {
        let marker = root.join("commonui-sdk.required");
        let Ok(meta) = fs::symlink_metadata(&marker) else { continue };
        if meta.file_type().is_symlink() || !meta.is_file() {
            continue;
        }
        let Ok(text) = fs::read_to_string(&marker) else { continue };
        let trimmed = text.trim();
        let Some(version) = parse_semver(trimmed) else { continue };
        if best.as_ref().is_none_or(|(current, _)| version > *current) {
            best = Some((version, trimmed.to_owned()));
        }
    }
    best.map(|(_, version)| version)
        .or_else(|| required_sdk_version(apps_root))
}

fn pacman_package_integrity_issue(out: &CmdOutput) -> Option<String> {
    let combined = format!("{}\n{}", out.stdout, out.stderr);
    let lower = combined.to_ascii_lowercase();
    let altered = lower.lines().any(|line| {
        line.split_once(" altered file")
            .and_then(|(prefix, _)| prefix.split_whitespace().last())
            .and_then(|count| count.parse::<u64>().ok())
            .is_some_and(|count| count > 0)
    }) || lower.contains("no such file or directory")
        || lower.contains("missing file");
    if out.code != 0 || altered {
        let mut detail = String::from("commonui-sdk package files are missing or modified");
        if out.code != 0 {
            detail.push_str(&format!(" (pacman -Qkk exited {})", out.code));
        }
        return Some(detail);
    }
    None
}

/// Testable implementation of the SDK health probe. The runner executes every
/// package-manager and Python probe command so tests can inject failures
/// without depending on host packages.
pub fn sdk_health_issue_with_runner<F>(
    apps_root: &Path,
    qml_root: Option<&Path>,
    version: Option<&str>,
    pacman: Option<&Path>,
    runner: &mut F,
) -> Option<String>
where
    F: FnMut(&str, &[&str]) -> CmdOutput,
{
    if !sdk_runtime_present(qml_root) {
        return Some("CommonUI SDK QML runtime files are missing".to_owned());
    }
    let version = version?;
    let pacman = pacman?;
    let pacman_str = pacman.to_string_lossy().into_owned();
    let min_out = runner(&pacman_str, &["-T", &format!("commonui-sdk>={version}")]);
    if min_out.code != 0 {
        return Some(format!("commonui-sdk >= {version} is not installed"));
    }
    let files_out = runner(&pacman_str, &["-Qkk", "commonui-sdk"]);
    if let Some(issue) = pacman_package_integrity_issue(&files_out) {
        return Some(issue);
    }
    let probe = apps_root.join("scripts/check_commonui_sdk.py");
    if !probe.is_file() {
        return Some("CommonUI SDK probe helper is missing".to_owned());
    }
    let res = runner("python3", &[&probe.to_string_lossy(), version]);
    if res.code != 0 {
        let detail = if !res.stderr.trim().is_empty() {
            res.stderr.trim()
        } else if !res.stdout.trim().is_empty() {
            res.stdout.trim()
        } else {
            "CommonUI SDK probe failed"
        };
        return Some(detail.to_owned());
    }
    None
}

pub fn sdk_health_issue_for_requirement(
    apps_root: &Path,
    qml_root: Option<&Path>,
    version: Option<&str>,
) -> Option<String> {
    let pacman = which("pacman");
    let mut runner = |program: &str, args: &[&str]| {
        run_command_with_timeout_env(program, args, &[("LC_ALL", "C")], Duration::from_secs(30))
    };
    if version.is_none() && pacman.is_some() && sdk_runtime_present(qml_root) {
        let Some(installed) = installed_sdk_version() else {
            return Some("commonui-sdk is not installed".to_owned());
        };
        return sdk_health_issue_with_runner(
            apps_root,
            qml_root,
            Some(&installed),
            pacman.as_deref(),
            &mut runner,
        );
    }
    sdk_health_issue_with_runner(
        apps_root,
        qml_root,
        version,
        pacman.as_deref(),
        &mut runner,
    )
}

pub fn sdk_health_issue(apps_root: &Path, qml_root: Option<&Path>) -> Option<String> {
    let version = required_sdk_version(apps_root);
    sdk_health_issue_for_requirement(apps_root, qml_root, version.as_deref())
}

pub fn installed_sdk_version() -> Option<String> {
    let pacman = which("pacman")?;
    let out = run_command_with_timeout(
        &pacman.to_string_lossy(),
        &["-Q", "commonui-sdk"],
        Duration::from_secs(30),
    );
    if out.code != 0 {
        return None;
    }
    let line = out.stdout.lines().next()?.trim();
    let mut parts = line.split_whitespace();
    if parts.next()? != "commonui-sdk" {
        return None;
    }
    let raw_version = parts.next()?;
    let version = raw_version.split_once(':').map_or(raw_version, |(_, v)| v);
    let version = version.split('-').next().unwrap_or(version);
    parse_semver(version)?;
    Some(version.to_owned())
}

pub fn sdk_version_is_older(installed_version: &str, latest_version: &str) -> bool {
    match (parse_semver(installed_version), parse_semver(latest_version)) {
        (Some(installed), Some(latest)) => installed < latest,
        _ => false,
    }
}

pub fn sdk_version_meets_requirement(
    installed_version: Option<&str>,
    required_version: Option<&str>,
) -> bool {
    let Some(required_version) = required_version else {
        return true;
    };
    let Some(required) = parse_semver(required_version) else {
        return false;
    };
    installed_version
        .and_then(parse_semver)
        .is_some_and(|installed| installed >= required)
}

fn safe_sdk_shadow_path(raw: &str) -> Option<PathBuf> {
    if raw.is_empty() || raw.contains('\0') {
        return None;
    }
    let path = Path::new(raw);
    if !path.is_absolute()
        || path.starts_with(SDK_QML_ROOT)
        || path.starts_with("/usr")
        || path.starts_with("/lib")
        || path.starts_with("/lib64")
    {
        return None;
    }
    let components: Vec<_> = path.components().collect();
    if !components.iter().all(|component| {
        matches!(
            component,
            std::path::Component::RootDir | std::path::Component::Normal(_)
        )
    }) {
        return None;
    }
    let mut qml_end = None;
    for index in 0..components.len().saturating_sub(1) {
        if components[index].as_os_str() == "qt6"
            && components[index + 1].as_os_str() == "qml"
        {
            qml_end = Some(index + 1);
        }
    }
    let qml_end = qml_end?;
    let mut relative = PathBuf::new();
    for component in &components[qml_end + 1..] {
        relative.push(component.as_os_str());
    }
    if SDK_SHADOW_MODULES
        .iter()
        .any(|module| Path::new(module) == relative)
    {
        Some(path.to_path_buf())
    } else {
        None
    }
}

pub fn sdk_shadowed_module_paths(issue: &str) -> Vec<PathBuf> {
    let Some(index) = issue.find(SDK_SHADOW_MESSAGE) else {
        return Vec::new();
    };
    let rest = &issue[index + SDK_SHADOW_MESSAGE.len()..];
    let list = rest.split(';').next().unwrap_or(rest);
    let mut paths = Vec::new();
    for raw in list.split(',') {
        if let Some(path) = safe_sdk_shadow_path(raw.trim())
            && !paths.contains(&path)
        {
            paths.push(path);
        }
    }
    paths
}

fn sdk_shadow_backup_root(data_home: &Path) -> Result<PathBuf, String> {
    let launcher_dir = data_home.join(CONFIG_DIRECTORY);
    let backups = launcher_dir.join("backups");
    let backup_root = backups.join("sdk-qml-shadow");
    let safe_directory = |path: &Path| match fs::symlink_metadata(path) {
        Ok(meta) => !meta.file_type().is_symlink() && meta.is_dir(),
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => true,
        Err(_) => false,
    };
    for path in [&launcher_dir, &backups, &backup_root] {
        if !safe_directory(path) {
            return Err(format!(
                "CommonUI SDK backup path is not a real directory: {}",
                path.display()
            ));
        }
    }
    fs::create_dir_all(&backup_root)
        .map_err(|err| format!("could not create SDK shadow backup dir: {err}"))?;
    let _ = fs::set_permissions(&backup_root, fs::Permissions::from_mode(0o700));
    Ok(backup_root)
}

/// Move user-level QML module directories that shadow the installed SDK into
/// the installer's recovery directory, returning human-readable move notes.
pub fn quarantine_sdk_shadowing(issue: &str, data_home: &Path) -> Result<Vec<String>, String> {
    if !issue.contains("earlier QML import paths shadow the installed SDK") {
        return Ok(Vec::new());
    }
    let paths = sdk_shadowed_module_paths(issue);
    if paths.is_empty() {
        return Err("could not identify a safe conflicting QML module path".to_owned());
    }
    let backup_root = sdk_shadow_backup_root(data_home)?;
    let pid = std::process::id();
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_nanos())
        .unwrap_or(0);
    let mut moved = Vec::new();
    for path in paths {
        match fs::symlink_metadata(&path) {
            Err(err) if err.kind() == std::io::ErrorKind::NotFound => continue,
            Err(err) => return Err(format!("could not inspect {}: {err}", path.display())),
            Ok(_) => {}
        }
        let components: Vec<_> = path.components().collect();
        let mut qml_end = None;
        for index in 0..components.len().saturating_sub(1) {
            if components[index].as_os_str() == "qt6"
                && components[index + 1].as_os_str() == "qml"
            {
                qml_end = Some(index + 1);
            }
        }
        let qml_end = qml_end.ok_or_else(|| {
            format!("{} is not under a qt6/qml import path", path.display())
        })?;
        let mut ancestor = PathBuf::new();
        for component in &components[..=qml_end] {
            ancestor.push(component.as_os_str());
        }
        if fs::symlink_metadata(&ancestor)
            .is_ok_and(|meta| meta.file_type().is_symlink() || !meta.is_dir())
        {
            return Err(format!(
                "refusing to move {} through non-directory QML import root {}",
                path.display(),
                ancestor.display()
            ));
        }
        for component in &components[qml_end + 1..components.len().saturating_sub(1)] {
            ancestor.push(component.as_os_str());
            match fs::symlink_metadata(&ancestor) {
                Ok(meta) if meta.file_type().is_symlink() || !meta.is_dir() => {
                    return Err(format!(
                        "refusing to move {} through symlinked or non-directory parent {}",
                        path.display(),
                        ancestor.display()
                    ));
                }
                Ok(_) => {}
                Err(err) => {
                    return Err(format!(
                        "could not inspect {}: {err}",
                        ancestor.display()
                    ));
                }
            }
        }
        let parts: Vec<String> = path
            .components()
            .filter_map(|component| match component {
                std::path::Component::Normal(name) => name.to_str().map(str::to_owned),
                _ => None,
            })
            .collect();
        let label = parts
            .iter()
            .rev()
            .take(2)
            .rev()
            .cloned()
            .collect::<Vec<_>>()
            .join("-");
        let label = if label.is_empty() {
            "qml-module".to_owned()
        } else {
            label
        };
        let mut backup = None;
        for _ in 0..64 {
            let seq = SDK_SHADOW_BACKUP_COUNTER.fetch_add(1, Ordering::Relaxed);
            let candidate = backup_root.join(format!("{label}-{pid}-{nanos}-{seq}"));
            if fs::symlink_metadata(&candidate).is_ok() {
                continue;
            }
            match fs::rename(&path, &candidate) {
                Ok(()) => {
                    backup = Some(candidate);
                    break;
                }
                Err(err) if err.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(err) => return Err(format!("could not move {}: {err}", path.display())),
            }
        }
        let Some(backup) = backup else {
            return Err(format!(
                "could not allocate a backup path for {}",
                path.display()
            ));
        };
        let _ = crate::sync_dir(&backup_root);
        moved.push(format!("{} -> {}", path.display(), backup.display()));
    }
    Ok(moved)
}

pub fn sdk_health_issue_is_repairable(issue: &str) -> bool {
    if issue.contains("earlier QML import paths shadow the installed SDK") {
        return !sdk_shadowed_module_paths(issue).is_empty();
    }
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

pub fn install_sdk_release(
    client: &GitHubClient,
    release: &SdkRelease,
    data_home: &Path,
) -> Result<(), String> {
    if release.asset_name.is_empty()
        || release.asset_name.contains('/')
        || release.asset_name.contains('\\')
        || release.asset_name.contains('\0')
    {
        return Err("invalid CommonUI SDK package name".to_owned());
    }
    if parse_semver(&release.version_str).is_none() || !is_sha256_hex(&release.sha256_digest) {
        return Err("invalid CommonUI SDK release metadata".to_owned());
    }
    let pacman = which("pacman").ok_or_else(|| "pacman is unavailable".to_owned())?;
    let version = release.version_str.as_str();
    let sdk_dir = data_home.join(CONFIG_DIRECTORY).join("sdk-cache");
    if fs::symlink_metadata(&sdk_dir).is_ok_and(|m| m.file_type().is_symlink()) {
        return Err("CommonUI SDK cache directory must not be a symlink".to_owned());
    }
    fs::create_dir_all(&sdk_dir).map_err(|e| format!("could not create SDK cache dir: {e}"))?;
    let _ = fs::set_permissions(&sdk_dir, fs::Permissions::from_mode(0o700));
    let downloaded = client.download_verified_to_dir(
        &release.download_url,
        &release.sha256_digest,
        &sdk_dir,
        "commonui-sdk",
        0o600,
        "application/octet-stream",
    )?;
    let pkg = sdk_dir.join(&release.asset_name);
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
    Ok(())
}

pub fn repair_sdk_package(client: &GitHubClient, version: &str, data_home: &Path) -> Result<(), String> {
    let release = resolve_sdk_release(
        client,
        DEFAULT_REPO,
        DEFAULT_GITHUB_API_ROOT,
        version,
        None,
        false,
    )?;
    install_sdk_release(client, &release, data_home)?;
    let installed = installed_sdk_version();
    if !sdk_version_meets_requirement(installed.as_deref(), Some(version)) {
        return Err(format!(
            "CommonUI SDK {version} was installed but its package version check failed"
        ));
    }
    Ok(())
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

fn validate_tar_entries(tar_bin: &Path, tarball: &Path) -> Result<(), String> {
    let tar_str = tar_bin.to_string_lossy();
    let tarball_str = tarball.to_string_lossy();
    let list_detail = run_command_with_timeout_env(
        &tar_str,
        &["-tvzf", &tarball_str],
        &[("LC_ALL", "C")],
        Duration::from_secs(60),
    );
    if list_detail.code != 0 {
        return Err(format!("payload archive listing failed: {}", list_detail.stderr.trim()));
    }
    let mut any_entry = false;
    for line in list_detail.stdout.lines() {
        if line.trim().is_empty() {
            continue;
        }
        any_entry = true;
        let first = line.as_bytes().first().copied().unwrap_or(b'?');
        if !matches!(first, b'd' | b'-') {
            return Err(format!("payload archive contains unsupported entry type: {line}"));
        }
    }
    if !any_entry {
        return Err("payload archive is empty".to_owned());
    }
    let list_names = run_command_with_timeout_env(
        &tar_str,
        &["-tzf", &tarball_str],
        &[("LC_ALL", "C")],
        Duration::from_secs(60),
    );
    if list_names.code != 0 {
        return Err(format!("payload archive name listing failed: {}", list_names.stderr.trim()));
    }
    let mut has_manifest = false;
    for raw in list_names.stdout.lines() {
        let trimmed = raw.trim_end_matches('/');
        if trimmed.is_empty() {
            continue;
        }
        if trimmed.starts_with('/') || trimmed.contains('\\') || trimmed.contains('\0') {
            return Err(format!("payload archive contains unsafe path: {raw}"));
        }
        let clean = trimmed.strip_prefix("./").unwrap_or(trimmed);
        if clean.is_empty() || clean == "." {
            continue;
        }
        if clean.split('/').any(|p| p == "..")
            || clean.split('/').next().is_some_and(|first| first.contains(':'))
        {
            return Err(format!("payload archive contains unsafe path: {raw}"));
        }
        if clean == "release-components.json" {
            has_manifest = true;
        }
    }
    if !has_manifest {
        return Err("payload archive is missing release-components.json".to_owned());
    }
    Ok(())
}

fn verify_and_chmod_payload_tree(root: &Path, dir: &Path) -> Result<(), String> {
    let entries = fs::read_dir(dir).map_err(|e| format!("could not inspect extracted payload: {e}"))?;
    for entry in entries.flatten() {
        let path = entry.path();
        let meta = fs::symlink_metadata(&path)
            .map_err(|e| format!("could not stat payload entry {}: {e}", path.display()))?;
        if meta.file_type().is_symlink() {
            return Err(format!("payload archive created a symlink: {}", path.display()));
        }
        if meta.is_dir() {
            let _ = fs::set_permissions(&path, fs::Permissions::from_mode(0o755));
            verify_and_chmod_payload_tree(root, &path)?;
        } else if meta.is_file() {
            let rel = path.strip_prefix(root).unwrap_or(&path);
            let mode = if rel.starts_with("scripts") {
                0o755
            } else {
                0o644
            };
            let _ = fs::set_permissions(&path, fs::Permissions::from_mode(mode));
        } else {
            return Err(format!("payload archive created a non-regular entry: {}", path.display()));
        }
    }
    Ok(())
}

pub fn install_payload_tarball(tarball: &Path, payload_dir: &Path) -> Result<(), String> {
    if fs::symlink_metadata(payload_dir).is_ok_and(|m| m.file_type().is_symlink()) {
        return Err(format!("installer payload directory must not be a symlink: {}", payload_dir.display()));
    }
    if payload_dir.exists() && !payload_dir.is_dir() {
        return Err(format!("installer payload path is not a directory: {}", payload_dir.display()));
    }
    let tar_bin = which("tar").ok_or_else(|| "tar is required to install the installer payload".to_owned())?;
    validate_tar_entries(&tar_bin, tarball)?;
    let parent = payload_dir
        .parent()
        .ok_or_else(|| "installer payload directory has no parent".to_owned())?;
    let stage = create_temp_dir_in(parent, "commonui-installer-payload-stage", 0o755)?;
    struct RmDirOnDrop(PathBuf);
    impl Drop for RmDirOnDrop {
        fn drop(&mut self) {
            if self.0.exists() {
                let _ = fs::remove_dir_all(&self.0);
            }
        }
    }
    let stage_guard = RmDirOnDrop(stage.clone());
    let out = run_command_with_timeout(
        &tar_bin.to_string_lossy(),
        &["-xzf", &tarball.to_string_lossy(), "--no-same-owner", "--no-same-permissions", "-C", &stage.to_string_lossy()],
        Duration::from_secs(120),
    );
    if out.code != 0 {
        return Err(format!("could not extract installer payload: {}", out.stderr.trim()));
    }
    verify_and_chmod_payload_tree(&stage, &stage)?;
    let manifest_file = stage.join("release-components.json");
    if fs::symlink_metadata(&manifest_file).is_err() || !manifest_file.is_file() {
        return Err("extracted payload is missing release-components.json".to_owned());
    }
    crate::manifest::load_manifest(&manifest_file)?;

    let backup = if payload_dir.exists() {
        let bak = create_temp_dir_in(parent, "commonui-installer-payload-bak", 0o755)?;
        let _ = fs::remove_dir(&bak);
        fs::rename(payload_dir, &bak)
            .map_err(|e| format!("could not back up existing payload: {e}"))?;
        Some(bak)
    } else {
        None
    };
    if let Err(err) = fs::rename(&stage, payload_dir) {
        if let Some(bak) = &backup {
            let _ = fs::rename(bak, payload_dir);
        }
        return Err(format!("could not activate installer payload: {err}"));
    }
    let _ = crate::sync_dir(parent);
    drop(stage_guard);
    if let Some(bak) = backup {
        let _ = fs::remove_dir_all(bak);
    }
    Ok(())
}

fn download_and_install_payload(
    client: &GitHubClient,
    payload: &PayloadAsset,
    data_home: &Path,
) -> Result<(), String> {
    let cache_dir = data_home.join(CONFIG_DIRECTORY).join("payload-cache");
    if fs::symlink_metadata(&cache_dir).is_ok_and(|m| m.file_type().is_symlink()) {
        return Err("installer payload cache directory must not be a symlink".to_owned());
    }
    let staged_tar = client.download_verified_to_dir(
        &payload.download_url,
        &payload.sha256_digest,
        &cache_dir,
        "commonui-installer-payload",
        0o600,
        "application/octet-stream",
    )?;
    let _tar_guard = RemoveOnDrop(staged_tar.clone());
    let payload_dir = data_home.join("commonui-installer");
    install_payload_tarball(&staged_tar, &payload_dir)
}

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct ReconcileReport {
    pub systemd_changed: bool,
    pub changed_units: Vec<String>,
    pub mime_changed: bool,
}

fn is_live_symlink(path: &Path) -> bool {
    fs::symlink_metadata(path).is_ok_and(|m| m.file_type().is_symlink()) && path.exists()
}

fn write_asset_if_not_live_symlink(
    destination: &Path,
    contents: &[u8],
    mode: u32,
) -> Result<bool, String> {
    if is_live_symlink(destination) {
        return Ok(false);
    }
    if let Ok(meta) = fs::symlink_metadata(destination)
        && !meta.file_type().is_symlink()
        && meta.is_file()
        && (meta.permissions().mode() & 0o777) == (mode & 0o777)
        && fs::read(destination).is_ok_and(|existing| existing == contents)
    {
        return Ok(false);
    }
    rust_common::fs_util::atomic_write_replace(destination, contents, mode)
        .map_err(|e| format!("could not install {}: {e}", destination.display()))?;
    Ok(true)
}

pub const REQUIRED_PAYLOAD_FILES: [&str; 18] = [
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
    "completions/commonui-installer.bash",
];
const REQUIRED_PAYLOAD_DIRECTORIES: [&str; 1] = ["plasmoids"];
const MAX_PAYLOAD_MANIFEST_BYTES: u64 = 4 * 1024 * 1024;

fn required_payload_file_issue(payload_dir: &Path, relative: &str) -> Option<String> {
    let path = payload_dir.join(relative);
    match fs::symlink_metadata(&path) {
        Ok(meta) if meta.file_type().is_symlink() => {
            Some(format!("payload file is a symlink: {}", path.display()))
        }
        Ok(meta) if !meta.is_file() => {
            Some(format!("payload path is not a regular file: {}", path.display()))
        }
        Ok(meta) if meta.len() == 0 => Some(format!("payload file is empty: {}", path.display())),
        Ok(_) => None,
        Err(err) => Some(format!(
            "payload file is missing or unreadable ({}): {err}",
            path.display()
        )),
    }
}

fn payload_manifest_issue(payload_dir: &Path) -> Option<String> {
    let manifest_path = payload_dir.join("payload-manifest.json");
    let meta = match fs::symlink_metadata(&manifest_path) {
        Ok(meta) => meta,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => return None,
        Err(err) => {
            return Some(format!(
                "payload manifest is unreadable ({}): {err}",
                manifest_path.display()
            ));
        }
    };
    if meta.file_type().is_symlink() {
        return Some(format!("payload manifest is a symlink: {}", manifest_path.display()));
    }
    if !meta.is_file() {
        return Some(format!(
            "payload manifest is not a regular file: {}",
            manifest_path.display()
        ));
    }
    if meta.len() == 0 || meta.len() > MAX_PAYLOAD_MANIFEST_BYTES {
        return Some(format!(
            "payload manifest is empty or too large: {}",
            manifest_path.display()
        ));
    }
    let bytes = match fs::read(&manifest_path) {
        Ok(bytes) => bytes,
        Err(err) => {
            return Some(format!(
                "payload manifest is unreadable ({}): {err}",
                manifest_path.display()
            ));
        }
    };
    let value: Value = match serde_json::from_slice(&bytes) {
        Ok(value) => value,
        Err(err) => {
            return Some(format!(
                "payload manifest is invalid JSON ({}): {err}",
                manifest_path.display()
            ));
        }
    };
    let Some(object) = value.as_object() else {
        return Some("payload manifest must be a JSON object".to_owned());
    };
    match object.get("schema_version").and_then(Value::as_i64) {
        Some(1) => {}
        Some(revision) if revision > 1 => return None,
        _ => return Some("payload manifest has an invalid schema_version".to_owned()),
    }
    let Some(entries) = object.get("files").and_then(Value::as_array) else {
        return Some("payload manifest is missing its files list".to_owned());
    };
    if entries.is_empty() {
        return Some("payload manifest lists no files".to_owned());
    }
    for entry in entries {
        let Some(entry) = entry.as_object() else {
            return Some("payload manifest contains an invalid file entry".to_owned());
        };
        let Some(relative) = entry.get("path").and_then(Value::as_str) else {
            return Some("payload manifest file entry is missing a path".to_owned());
        };
        let Some(expected_sha) = entry
            .get("sha256")
            .and_then(Value::as_str)
            .filter(|sha| is_sha256_hex(sha))
        else {
            return Some(format!("payload manifest entry has an invalid sha256: {relative}"));
        };
        let Some(expected_size) = entry.get("size").and_then(Value::as_u64) else {
            return Some(format!("payload manifest entry has an invalid size: {relative}"));
        };
        let relative_path = match safe_relative_path(relative, "payload manifest") {
            Ok(path) => path,
            Err(err) => return Some(err),
        };
        let path = payload_dir.join(&relative_path);
        let meta = match fs::symlink_metadata(&path) {
            Ok(meta) => meta,
            Err(err) => {
                return Some(format!(
                    "payload file is missing or unreadable ({}): {err}",
                    path.display()
                ));
            }
        };
        if meta.file_type().is_symlink() {
            return Some(format!("payload file is a symlink: {}", path.display()));
        }
        if !meta.is_file() {
            return Some(format!("payload path is not a regular file: {}", path.display()));
        }
        if meta.len() != expected_size {
            return Some(format!("payload file size changed: {}", path.display()));
        }
        match sha256_file(&path) {
            Ok(actual) if actual != expected_sha => {
                return Some(format!("payload file is modified: {}", path.display()));
            }
            Ok(_) => {}
            Err(err) => {
                return Some(format!(
                    "payload file is unreadable ({}): {err}",
                    path.display()
                ));
            }
        }
    }
    None
}

/// Report a missing or corrupted runtime payload file that prevents self-healing
/// or app installation from working. Development checkouts are never flagged.
pub fn installed_payload_issue(payload_dir: &Path) -> Option<String> {
    if payload_dir.join(".git").exists() {
        return None;
    }
    for relative in REQUIRED_PAYLOAD_FILES {
        if let Some(issue) = required_payload_file_issue(payload_dir, relative) {
            return Some(issue);
        }
    }
    for relative in REQUIRED_PAYLOAD_DIRECTORIES {
        let path = payload_dir.join(relative);
        match fs::symlink_metadata(&path) {
            Ok(meta) if meta.file_type().is_symlink() => {
                return Some(format!("payload directory is a symlink: {}", path.display()));
            }
            Ok(meta) if !meta.is_dir() => {
                return Some(format!("payload path is not a directory: {}", path.display()));
            }
            Ok(_) => {}
            Err(err) => {
                return Some(format!(
                    "payload directory is missing or unreadable ({}): {err}",
                    path.display()
                ));
            }
        }
    }
    payload_manifest_issue(payload_dir)
}

pub fn reconcile_payload_assets(
    payload_dir: &Path,
    data_home: &Path,
    config_home: &Path,
    install_dir: &Path,
    isolated_data_home: bool,
    include_embedded_fallbacks: bool,
) -> Result<ReconcileReport, String> {
    if payload_dir.join(".git").exists() && !include_embedded_fallbacks {
        return Ok(ReconcileReport::default());
    }
    let mut report = ReconcileReport::default();

    let completion_src = payload_dir.join("completions/commonui-installer.bash");
    let completion_bytes = if completion_src.is_file() {
        fs::read(&completion_src).ok()
    } else if include_embedded_fallbacks {
        Some(crate::completions::bash_completion().as_bytes().to_vec())
    } else {
        None
    };
    if let Some(bytes) = completion_bytes {
        let dest = data_home.join("bash-completion/completions/commonui-installer");
        write_asset_if_not_live_symlink(&dest, &bytes, 0o644)?;
    }

    let gate_src = payload_dir.join("scripts/dotfiles_sync_gate.py");
    if gate_src.is_file() && !gate_src.is_symlink() {
        let bytes = fs::read(&gate_src)
            .map_err(|e| format!("could not read {}: {e}", gate_src.display()))?;
        write_asset_if_not_live_symlink(&install_dir.join("dotfiles-sync-gate"), &bytes, 0o755)?;
    }

    let crash_src = payload_dir.join("scripts/plasma_crash_guard.py");
    if crash_src.is_file() && !crash_src.is_symlink() {
        let bytes = fs::read(&crash_src)
            .map_err(|e| format!("could not read {}: {e}", crash_src.display()))?;
        write_asset_if_not_live_symlink(&install_dir.join("plasma-crash-guard"), &bytes, 0o755)?;
    }

    let mime_src = payload_dir.join("mime/audioeditor-mue.xml");
    if mime_src.is_file() && !mime_src.is_symlink() {
        let bytes = fs::read(&mime_src)
            .map_err(|e| format!("could not read {}: {e}", mime_src.display()))?;
        let dest = data_home.join("mime/packages/audioeditor-mue.xml");
        if write_asset_if_not_live_symlink(&dest, &bytes, 0o644)? {
            report.mime_changed = true;
            if let Some(update_mime) = which("update-mime-database") {
                let _ = run_command_with_timeout(
                    &update_mime.to_string_lossy(),
                    &[&data_home.join("mime").to_string_lossy()],
                    Duration::from_secs(30),
                );
            }
        }
    }

    if !isolated_data_home {
        let service_src = payload_dir.join("systemd/commonui-installer.service");
        let service_raw = if service_src.is_file() && !service_src.is_symlink() {
            Some(
                fs::read_to_string(&service_src)
                    .map_err(|e| format!("could not read {}: {e}", service_src.display()))?,
            )
        } else if include_embedded_fallbacks {
            Some(EMBEDDED_SERVICE_UNIT.to_owned())
        } else {
            None
        };
        if let Some(raw) = service_raw {
            let default_bin = std::env::var_os("HOME")
                .map(PathBuf::from)
                .map(|h| h.join(".local/bin"));
            let rendered = if default_bin.as_deref() == Some(install_dir) {
                raw
            } else {
                let exe_path = install_dir.join("commonui-installer");
                raw.replace("%h/.local/bin/commonui-installer", &exe_path.to_string_lossy())
            };
            let dest = config_home.join("systemd/user/commonui-installer.service");
            if write_asset_if_not_live_symlink(&dest, rendered.as_bytes(), 0o644)? {
                report.systemd_changed = true;
            }
        }

        let unit_relatives = [
            ("watchlistd.service", Some("watchlistd.service")),
            ("watchers.service", Some("watchers.service")),
            ("mytoolbox.service", Some("mytoolbox.service")),
            ("everything-search-hdd-indexer.service", None),
            ("everything-search-hdd-indexer.timer", Some("everything-search-hdd-indexer.timer")),
            ("plasma-plasmashell.service.d/10-commonui-resilience.conf", None),
        ];
        for (rel, restart_unit) in unit_relatives {
            let src = payload_dir.join("systemd").join(rel);
            if !src.is_file() || src.is_symlink() {
                continue;
            }
            let bytes = fs::read(&src)
                .map_err(|e| format!("could not read {}: {e}", src.display()))?;
            let dest = config_home.join("systemd/user").join(rel);
            if write_asset_if_not_live_symlink(&dest, &bytes, 0o644)? {
                report.systemd_changed = true;
                if let Some(unit) = restart_unit
                    && !report.changed_units.iter().any(|u| u == unit)
                {
                    report.changed_units.push(unit.to_owned());
                }
            }
        }
    }
    Ok(report)
}

pub fn apply_systemd_reconcile(
    report: &ReconcileReport,
    enable_daemon: bool,
    restart_daemon: bool,
) -> Result<(), String> {
    let Some(ctl) = which("systemctl") else {
        if enable_daemon || restart_daemon {
            return Err("systemctl is unavailable to enable commonui-installer.service".to_owned());
        }
        return Ok(());
    };
    let ctl_str = ctl.to_string_lossy().into_owned();
    if report.systemd_changed || enable_daemon || restart_daemon {
        let reload = run_command_with_timeout(&ctl_str, &["--user", "daemon-reload"], Duration::from_secs(30));
        if reload.code != 0 && (enable_daemon || restart_daemon) {
            return Err(format!("systemctl --user daemon-reload failed: {}", reload.stderr.trim()));
        }
    }
    if enable_daemon {
        let enabled = run_command_with_timeout(
            &ctl_str,
            &["--user", "is-enabled", "--quiet", "commonui-installer.service"],
            Duration::from_secs(15),
        );
        if enabled.code != 0 {
            let en = run_command_with_timeout(
                &ctl_str,
                &["--user", "enable", "commonui-installer.service"],
                Duration::from_secs(30),
            );
            if en.code != 0 {
                return Err(format!("could not enable commonui-installer.service: {}", en.stderr.trim()));
            }
        }
    }
    if restart_daemon {
        restart_service_unit(&ctl_str, "commonui-installer.service")
            .map_err(|err| format!("could not start commonui-installer.service: {err}"))?;
    }
    for unit in &report.changed_units {
        let active = run_command_with_timeout(&ctl_str, &["--user", "is-active", unit.as_str()], Duration::from_secs(15));
        let (should_restart, was_failed, inspect_failed) = crate::systemd::service_needs_restart(&active);
        if inspect_failed {
            return Err(format!("could not inspect {unit}: {}", active.stderr.trim()));
        }
        if should_restart {
            if was_failed {
                let _ = run_command_with_timeout(&ctl_str, &["--user", "reset-failed", unit.as_str()], Duration::from_secs(15));
            }
            restart_service_unit(&ctl_str, unit)
                .map_err(|err| format!("could not restart {unit}: {err}"))?;
        }
    }
    Ok(())
}

fn installed_revision(payload_dir: &Path) -> Option<String> {
    fs::read_to_string(payload_dir.join("BUILD_REVISION"))
        .ok()
        .map(|revision| revision.trim().to_owned())
}

#[derive(Clone, Copy)]
pub struct InstallSelfRequest<'a> {
    pub repo: &'a str,
    pub data_home: &'a Path,
    pub config_home: &'a Path,
    pub install_dir: &'a Path,
    pub api_root: &'a str,
    pub allow_any_link_host: bool,
    pub asset_name: &'a str,
    pub isolated_data_home: bool,
    pub run_systemd: bool,
    pub force: bool,
}

pub fn install_self_with_api_root(
    client: &GitHubClient,
    request: InstallSelfRequest<'_>,
) -> Result<String, String> {
    let InstallSelfRequest {
        repo,
        data_home,
        config_home,
        install_dir,
        api_root,
        allow_any_link_host,
        asset_name,
        isolated_data_home,
        run_systemd,
        force,
    } = request;
    if !data_home.is_absolute() || !install_dir.is_absolute() || !config_home.is_absolute() {
        return Err("install-self paths must be absolute".to_owned());
    }
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    let target_exe = install_dir.join("commonui-installer");
    let current_exe = resolve_self_binary_path()?;
    let same_target = crate::canonical_lexical(&current_exe) == crate::canonical_lexical(&target_exe);
    if !same_target {
        if !current_exe.is_file() {
            return Err(format!("current executable is not a regular file: {}", current_exe.display()));
        }
        let bytes = fs::read(&current_exe)
            .map_err(|e| format!("could not read current executable {}: {e}", current_exe.display()))?;
        atomic_write(&target_exe, &bytes, 0o755)
            .map_err(|e| format!("could not install binary to {}: {e}", target_exe.display()))?;
    }

    let payload_dir = data_home.join("commonui-installer");
    let payload_manifest = payload_dir.join("release-components.json");
    let had_damaged_payload = payload_dir.exists() && installed_payload_issue(&payload_dir).is_some();
    let mut summary_ver = BUILD_VERSION.to_owned();
    let mut remote_err: Option<String> = None;

    match perform_self_update_with_api_root(
        client,
        SelfUpdateRequest {
            repo,
            data_home,
            target_exe: &target_exe,
            asset_name,
            current_version: BUILD_VERSION,
            api_root,
            allow_any_link_host,
            force,
        },
    ) {
        Ok(UpdateOutcome::Updated(rel)) => {
            summary_ver = rel.version_str;
        }
        Ok(UpdateOutcome::NotWritable(rel)) => {
            return Err(format!("{} is not writable for version {}", target_exe.display(), rel.version_str));
        }
        Ok(UpdateOutcome::UpToDate) => {
            let need_payload = force
                || !payload_manifest.is_file()
                || installed_payload_issue(&payload_dir).is_some()
                || (!BUILD_REVISION.is_empty()
                    && installed_revision(&payload_dir).as_deref() != Some(BUILD_REVISION));
            if need_payload {
                let lock_path = data_home.join(CONFIG_DIRECTORY).join("self-update.lock");
                let _lock = FileLock::acquire_exclusive(&lock_path, "self-update lock")?;
                match check_for_self_update_with_api_root(
                    client,
                    repo,
                    api_root,
                    allow_any_link_host,
                    asset_name,
                    BUILD_VERSION,
                    true,
                ) {
                    Ok(Some(rel)) => {
                        summary_ver = rel.version_str;
                        if let Some(payload) = &rel.payload {
                            download_and_install_payload(client, payload, data_home)?;
                        }
                    }
                    Ok(None) => {}
                    Err(err) => remote_err = Some(err),
                }
            }
        }
        Err(err) => {
            remote_err = Some(err);
        }
    }

    if !payload_manifest.is_file() {
        let detail = remote_err.take().unwrap_or_else(|| "no payload release archive found on GitHub".to_owned());
        return Err(format!(
            "could not install CommonUI Installer payload into {}: {detail}",
            payload_dir.display()
        ));
    }
    if had_damaged_payload
        && let Some(issue) = installed_payload_issue(&payload_dir)
    {
        let detail = remote_err.take().unwrap_or(issue);
        return Err(format!(
            "could not repair CommonUI Installer payload in {}: {detail}",
            payload_dir.display()
        ));
    }

    let report = reconcile_payload_assets(
        &payload_dir,
        data_home,
        config_home,
        install_dir,
        isolated_data_home,
        true,
    )?;
    if !isolated_data_home && run_systemd {
        apply_systemd_reconcile(&report, true, true)?;
    }
    let state_path = crate::config::installed_state_path(data_home);
    if state_path.is_file()
        && let Ok(manifest) = crate::manifest::load_manifest(&payload_manifest)
        && let Ok(installed) = crate::manifest::read_installed_state(&state_path)
        && !installed.is_empty()
    {
        let _ = crate::desktop::sync_desktop_entries(
            &manifest,
            &payload_dir,
            data_home,
            install_dir,
            &installed,
            &target_exe,
        );
    }
    Ok(format!(
        "Installed CommonUI Installer {summary_ver} ({}, payload {}).",
        target_exe.display(),
        payload_dir.display()
    ))
}

#[derive(Clone, Copy)]
pub struct InstallSelfOptions {
    pub isolated_data_home: bool,
    pub run_systemd: bool,
    pub force: bool,
}

pub fn install_self(
    client: &GitHubClient,
    repo: &str,
    data_home: &Path,
    config_home: &Path,
    install_dir: &Path,
    options: InstallSelfOptions,
) -> Result<String, String> {
    let InstallSelfOptions {
        isolated_data_home,
        run_systemd,
        force,
    } = options;
    install_self_with_api_root(
        client,
        InstallSelfRequest {
            repo,
            data_home,
            config_home,
            install_dir,
            api_root: DEFAULT_GITHUB_API_ROOT,
            allow_any_link_host: false,
            asset_name: DEFAULT_ASSET_NAME,
            isolated_data_home,
            run_systemd,
            force,
        },
    )
}
