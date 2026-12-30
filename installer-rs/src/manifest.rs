use crate::config::{CONFIG_DIRECTORY, SYNC_REPO_VARIABLE, environment_presence};
use crate::self_update::DEFAULT_GITHUB_API_ROOT;
use crate::{
    ParsedUrl, atomic_write, base64_decode, is_sha256_hex, is_valid_component_id,
    is_valid_env_name, is_valid_repo, parse_v00_sequence,
};
use serde_json::{Map, Value};
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::fs::{self, OpenOptions};
use std::io::Read;
use std::os::unix::fs::OpenOptionsExt;
use std::path::{Component, Path, PathBuf};

pub const SYNC_DEPENDENT_COMPONENT_IDS: [&str; 1] = ["watchlistd"];
pub const DEVELOPMENT_BUILD_INFO_APPS: [&str; 2] = ["mytoolbox", "watchlistd"];
pub const INSTALLABLE_KINDS: [&str; 2] = ["binary", "plugin"];

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct InstalledEntry {
    pub version: String,
    pub cpu: String,
    pub repo: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ReleaseAssetDigestSet {
    pub version: String,
    pub digests: BTreeMap<String, String>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DevBuildInfo {
    pub commit: String,
    pub branch: String,
    pub dirty: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ReleaseTestStatus {
    pub result: String,
    pub url: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ReleaseRun {
    pub id: u64,
    pub status: String,
    pub conclusion: Option<String>,
    pub url: String,
    pub head_sha: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MissingRequirement {
    pub name: String,
    pub feature: String,
    pub component: String,
}

fn contains_ci(haystack: &str, needle: &str) -> bool {
    haystack.to_ascii_lowercase().contains(&needle.to_ascii_lowercase())
}

fn has_word_token(text: &str, token: &str) -> bool {
    let bytes = text.as_bytes();
    let tbytes = token.as_bytes();
    if tbytes.is_empty() || bytes.len() < tbytes.len() {
        return false;
    }
    let mut i = 0;
    while i + tbytes.len() <= bytes.len() {
        if &bytes[i..i + tbytes.len()] == tbytes {
            let before_ok = i == 0 || !bytes[i - 1].is_ascii_alphanumeric();
            let after_ok = i + tbytes.len() == bytes.len()
                || !bytes[i + tbytes.len()].is_ascii_alphanumeric();
            if before_ok && after_ok {
                return true;
            }
        }
        i += 1;
    }
    false
}

fn has_intel_gen(brand_lower: &str, prefix: &str) -> bool {
    let bytes = brand_lower.as_bytes();
    for i in 0..bytes.len() {
        if i + 3 < bytes.len()
            && bytes[i] == b'i'
            && matches!(bytes[i + 1], b'3' | b'5' | b'7' | b'9')
            && bytes[i + 2] == b'-'
            && (i == 0 || !bytes[i - 1].is_ascii_alphanumeric())
        {
            let rest = &brand_lower[i + 3..];
            if let Some(after_gen) = rest.strip_prefix(prefix) {
                let digits = after_gen
                    .bytes()
                    .take_while(|b| b.is_ascii_digit())
                    .count();
                if digits == 2 || digits == 3 {
                    return true;
                }
            }
        }
    }
    false
}

fn read_cpu_brand() -> String {
    if let Ok(cpuinfo) = fs::read_to_string("/proc/cpuinfo") {
        for line in cpuinfo.lines() {
            if let Some((key, value)) = line.split_once(':')
                && key.trim().eq_ignore_ascii_case("model name")
            {
                return value.trim().to_owned();
            }
        }
    }
    String::new()
}

pub fn detect_cpu_target(
    cpu_targets: &Map<String, Value>,
    cpu_brand: Option<&str>,
    machine: Option<&str>,
) -> String {
    if cpu_targets.is_empty() {
        return String::new();
    }
    let arch = machine
        .map(|s| s.to_ascii_lowercase())
        .unwrap_or_else(|| std::env::consts::ARCH.to_ascii_lowercase());
    if !matches!(arch.as_str(), "x86_64" | "amd64") {
        return String::new();
    }
    let owned_brand;
    let brand_raw = match cpu_brand {
        Some(b) => b,
        None => {
            owned_brand = read_cpu_brand();
            &owned_brand
        }
    };
    let brand = brand_raw.to_ascii_lowercase();
    let optimized = if brand.contains("amd") || brand.contains("ryzen") {
        has_word_token(&brand, "5700u").then_some("amd5700u")
    } else if brand.contains("intel")
        || has_intel_gen(&brand, "13")
        || has_intel_gen(&brand, "11")
    {
        if brand.contains("13th gen") || has_intel_gen(&brand, "13") {
            Some("intel13")
        } else if brand.contains("11th gen") || has_intel_gen(&brand, "11") {
            Some("intel11")
        } else {
            None
        }
    } else {
        None
    };
    if let Some(target) = optimized
        && cpu_targets.contains_key(target)
    {
        return target.to_owned();
    }
    if cpu_targets.contains_key("native") {
        return "native".to_owned();
    }
    String::new()
}

pub fn load_manifest(path: &Path) -> Result<Value, String> {
    let text = fs::read_to_string(path)
        .map_err(|_| "release manifest is unreadable or invalid".to_owned())?;
    let manifest: Value = serde_json::from_str(&text)
        .map_err(|_| "release manifest is unreadable or invalid".to_owned())?;
    validate_manifest_shape(manifest)
}

pub fn write_manifest_cache(data_home: &Path, manifest: &Value) -> Result<PathBuf, String> {
    let path = data_home.join(CONFIG_DIRECTORY).join("release-components.json");
    let mut text = serde_json::to_string_pretty(manifest)
        .map_err(|e| format!("could not serialize manifest cache: {e}"))?;
    text.push('\n');
    atomic_write(&path, text.as_bytes(), 0o644)
        .map_err(|e| format!("could not write manifest cache: {e}"))?;
    Ok(path)
}

fn parse_format_fields(template: &str) -> Result<HashSet<String>, String> {
    let bytes = template.as_bytes();
    let mut fields = HashSet::new();
    let mut i = 0;
    while i < bytes.len() {
        match bytes[i] {
            b'{' => {
                if i + 1 < bytes.len() && bytes[i + 1] == b'{' {
                    i += 2;
                    continue;
                }
                let start = i + 1;
                let Some(rel_end) = template[start..].find('}') else {
                    return Err("release manifest tag_format has invalid braces".to_owned());
                };
                let field = &template[start..start + rel_end];
                if field.is_empty() || field.contains('{') {
                    return Err("release manifest tag_format has invalid braces".to_owned());
                }
                let name = field.split([':', '!']).next().unwrap_or(field);
                fields.insert(name.to_owned());
                i = start + rel_end + 1;
            }
            b'}' => {
                if i + 1 < bytes.len() && bytes[i + 1] == b'}' {
                    i += 2;
                    continue;
                }
                return Err("release manifest tag_format has invalid braces".to_owned());
            }
            _ => i += 1,
        }
    }
    Ok(fields)
}

pub fn validate_manifest_shape(manifest: Value) -> Result<Value, String> {
    let obj = manifest
        .as_object()
        .ok_or_else(|| "release manifest has an unsupported schema".to_owned())?;
    if obj.get("schema_version").and_then(Value::as_i64) != Some(1) {
        return Err("release manifest has an unsupported schema".to_owned());
    }
    let components = obj
        .get("components")
        .and_then(Value::as_array)
        .filter(|a| !a.is_empty())
        .ok_or_else(|| "release manifest must contain components and cpu_targets".to_owned())?;
    let cpu_targets = obj
        .get("cpu_targets")
        .and_then(Value::as_object)
        .filter(|m| !m.is_empty())
        .ok_or_else(|| "release manifest must contain components and cpu_targets".to_owned())?;
    let _ = cpu_targets;
    let tag_format = obj
        .get("tag_format")
        .and_then(Value::as_str)
        .ok_or_else(|| "release manifest must contain a tag format".to_owned())?;
    let tag_fields = parse_format_fields(tag_format)?;
    if !tag_fields.contains("component") || !tag_fields.contains("sequence") {
        return Err("release manifest tag_format must include {component} and {sequence}".to_owned());
    }
    if tag_fields
        .iter()
        .any(|f| !matches!(f.as_str(), "component" | "version" | "sequence"))
    {
        return Err("release manifest tag_format has unsupported placeholders".to_owned());
    }

    let mut ids = HashSet::new();
    for item in components {
        let component = item
            .as_object()
            .ok_or_else(|| "release manifest components must be objects".to_owned())?;
        let identifier = component
            .get("id")
            .and_then(Value::as_str)
            .filter(|id| is_valid_component_id(id))
            .ok_or_else(|| "release manifest contains an invalid component id".to_owned())?;
        if !ids.insert(identifier.to_owned()) {
            return Err(format!("release manifest repeats component {identifier}"));
        }
        let version = component
            .get("version")
            .and_then(Value::as_str)
            .ok_or_else(|| format!("release manifest has an invalid version for {identifier}"))?;
        let sequence = parse_v00_sequence(version)
            .ok_or_else(|| format!("release manifest has an invalid version for {identifier}"))?;
        if let Some(assets) = component.get("runtime_assets").and_then(Value::as_array) {
            for asset in assets {
                if let Some(intro) = asset.as_object().and_then(|a| a.get("introduced_in")) {
                    let intro_seq = intro
                        .as_str()
                        .and_then(parse_v00_sequence)
                        .ok_or_else(|| {
                            format!(
                                "release manifest has an invalid runtime asset introduction version for {identifier}"
                            )
                        })?;
                    if intro_seq > sequence {
                        return Err(format!(
                            "release manifest has an invalid runtime asset introduction version for {identifier}"
                        ));
                    }
                }
            }
        }
        if let Some(rel) = component.get("release")
            && !rel.is_boolean()
        {
            return Err(format!(
                "release manifest has invalid release metadata for {identifier}"
            ));
        }
    }
    Ok(manifest)
}

pub fn github_repo_url(repo: &str) -> Result<String, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    Ok(format!("https://github.com/{repo}"))
}

pub fn github_manifest_url_with_base(repo: &str, api_base: &str) -> Result<String, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    Ok(format!(
        "{}/repos/{repo}/contents/release-components.json",
        api_base.trim_end_matches('/')
    ))
}

pub fn github_manifest_url(repo: &str) -> Result<String, String> {
    github_manifest_url_with_base(repo, DEFAULT_GITHUB_API_ROOT)
}

pub fn github_head_commit_url_with_base(repo: &str, api_base: &str) -> Result<String, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    Ok(format!(
        "{}/repos/{repo}/commits/main",
        api_base.trim_end_matches('/')
    ))
}

pub fn github_head_commit_url(repo: &str) -> Result<String, String> {
    github_head_commit_url_with_base(repo, DEFAULT_GITHUB_API_ROOT)
}

pub fn github_releases_url_with_base(repo: &str, api_base: &str, page: u32) -> Result<String, String> {
    if page < 1 {
        return Err("release page number must be positive".to_owned());
    }
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    Ok(format!(
        "{}/repos/{repo}/releases?per_page=100&page={page}",
        api_base.trim_end_matches('/')
    ))
}

pub fn github_releases_url(repo: &str, page: u32) -> Result<String, String> {
    github_releases_url_with_base(repo, DEFAULT_GITHUB_API_ROOT, page)
}

pub fn github_release_workflow_runs_url_with_base(
    repo: &str,
    api_base: &str,
) -> Result<String, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    Ok(format!(
        "{}/repos/{repo}/actions/workflows/release.yml/runs?branch=main&per_page=20",
        api_base.trim_end_matches('/')
    ))
}

pub fn github_release_workflow_runs_url(repo: &str) -> Result<String, String> {
    github_release_workflow_runs_url_with_base(repo, DEFAULT_GITHUB_API_ROOT)
}

pub fn github_release_run_jobs_url_with_base(
    repo: &str,
    api_base: &str,
    run_id: u64,
) -> Result<String, String> {
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    if run_id == 0 {
        return Err("workflow run id must be a positive integer".to_owned());
    }
    Ok(format!(
        "{}/repos/{repo}/actions/runs/{run_id}/jobs?per_page=100",
        api_base.trim_end_matches('/')
    ))
}

pub fn github_release_run_jobs_url(repo: &str, run_id: u64) -> Result<String, String> {
    github_release_run_jobs_url_with_base(repo, DEFAULT_GITHUB_API_ROOT, run_id)
}

pub fn decode_active_release_run_ids(payload: &[u8]) -> Result<Vec<u64>, String> {
    let doc: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode App Releases workflow runs".to_owned())?;
    let runs = doc
        .as_object()
        .and_then(|o| o.get("workflow_runs"))
        .and_then(Value::as_array)
        .ok_or_else(|| "GitHub returned an invalid App Releases workflow run list".to_owned())?;
    let mut out = Vec::new();
    for run in runs {
        let Some(obj) = run.as_object() else { continue };
        if obj.get("event").and_then(Value::as_str) != Some("push")
            || obj.get("head_branch").and_then(Value::as_str) != Some("main")
        {
            continue;
        }
        let status = obj.get("status").and_then(Value::as_str).unwrap_or("");
        if !matches!(
            status,
            "queued" | "in_progress" | "waiting" | "pending" | "requested"
        ) {
            continue;
        }
        if let Some(id) = obj.get("id").and_then(Value::as_u64)
            && id > 0
            && !out.contains(&id)
        {
            out.push(id);
            if out.len() >= 10 {
                break;
            }
        }
    }
    Ok(out)
}

pub fn decode_latest_release_run(payload: &[u8], repo: &str) -> Result<Option<ReleaseRun>, String> {
    let doc: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode App Releases workflow runs".to_owned())?;
    let runs = doc
        .as_object()
        .and_then(|o| o.get("workflow_runs"))
        .and_then(Value::as_array)
        .ok_or_else(|| "GitHub returned an invalid App Releases workflow run list".to_owned())?;
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    for run in runs {
        let Some(obj) = run.as_object() else { continue };
        if obj.get("event").and_then(Value::as_str) != Some("push")
            || obj.get("head_branch").and_then(Value::as_str) != Some("main")
        {
            continue;
        }
        let Some(id) = obj.get("id").and_then(Value::as_u64).filter(|&v| v > 0) else {
            continue;
        };
        let Some(status) = obj.get("status").and_then(Value::as_str).filter(|s| !s.is_empty())
        else {
            continue;
        };
        let conclusion = match obj.get("conclusion") {
            None | Some(Value::Null) => None,
            Some(Value::String(s)) => Some(s.clone()),
            Some(_) => continue,
        };
        let Some(url) = obj.get("html_url").and_then(Value::as_str) else {
            continue;
        };
        let Some(parsed) = ParsedUrl::parse(url) else {
            continue;
        };
        let expected_path = format!("/{repo}/actions/runs/{id}");
        if parsed.scheme != "https"
            || parsed.host != "github.com"
            || parsed.has_userinfo
            || parsed.port.is_some()
            || parsed.path != expected_path
            || parsed.query.is_some()
            || parsed.fragment.is_some()
        {
            continue;
        }
        let head_sha = obj
            .get("head_sha")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_owned();
        return Ok(Some(ReleaseRun {
            id,
            status: status.to_owned(),
            conclusion,
            url: url.to_owned(),
            head_sha,
        }));
    }
    Ok(None)
}

pub fn release_run_failure_message(run: Option<&ReleaseRun>) -> Option<String> {
    let run = run?;
    if run.status != "completed" {
        return None;
    }
    let conclusion = run.conclusion.as_deref()?;
    if matches!(conclusion, "success" | "skipped" | "neutral") {
        return None;
    }
    let label = match conclusion {
        "failure" => "failed".to_owned(),
        "cancelled" => "was cancelled".to_owned(),
        "timed_out" => "timed out".to_owned(),
        "startup_failure" => "failed to start".to_owned(),
        "action_required" => "requires action".to_owned(),
        "stale" => "became stale".to_owned(),
        other => format!("ended with {}", other.replace('_', " ")),
    };
    Some(format!("Latest release workflow run {label}"))
}

fn contains_job_marker(job_name: &str, component_id: &str, version: &str) -> bool {
    let seq = version.strip_prefix("v0.0.").unwrap_or("");
    let short_marker = format!("{component_id}@{seq}");
    let full_marker = format!("{component_id}@{version}");
    [short_marker.as_str(), full_marker.as_str()]
        .iter()
        .any(|marker| {
            let bytes = job_name.as_bytes();
            let mbytes = marker.as_bytes();
            let mut i = 0;
            while i + mbytes.len() <= bytes.len() {
                if &bytes[i..i + mbytes.len()] == mbytes {
                    let prev_ok = i == 0
                        || !matches!(
                            bytes[i - 1],
                            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'_' | b'.' | b'-'
                        );
                    let next_ok = i + mbytes.len() == bytes.len()
                        || !bytes[i + mbytes.len()].is_ascii_alphanumeric();
                    if prev_ok && next_ok {
                        return true;
                    }
                }
                i += 1;
            }
            false
        })
}

pub fn decode_active_release_job_versions(
    payload: &[u8],
    pending_versions: &BTreeMap<String, String>,
) -> Result<BTreeMap<String, String>, String> {
    let doc: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode App Releases workflow jobs".to_owned())?;
    let jobs = doc
        .as_object()
        .and_then(|o| o.get("jobs"))
        .and_then(Value::as_array)
        .ok_or_else(|| "GitHub returned an invalid App Releases job list".to_owned())?;
    let mut result = BTreeMap::new();
    for job in jobs {
        let Some(obj) = job.as_object() else { continue };
        let status = obj.get("status").and_then(Value::as_str).unwrap_or("");
        if !matches!(
            status,
            "queued" | "in_progress" | "waiting" | "pending" | "requested"
        ) {
            continue;
        }
        let Some(name) = obj.get("name").and_then(Value::as_str) else {
            continue;
        };
        for (component_id, version) in pending_versions {
            if !is_valid_component_id(component_id) || parse_v00_sequence(version).is_none() {
                continue;
            }
            if contains_job_marker(name, component_id, version) {
                result.insert(component_id.clone(), version.clone());
            }
        }
    }
    Ok(result)
}

fn default_url_port(scheme: &str) -> Option<u16> {
    match scheme {
        "http" => Some(80),
        "https" => Some(443),
        _ => None,
    }
}

pub fn github_next_page_url_with_base(
    link_header: &str,
    repo: Option<&str>,
    api_base: &str,
) -> Result<Option<String>, String> {
    let Some(base) = ParsedUrl::parse(api_base.trim_end_matches('/')) else {
        return Ok(None);
    };
    let base_port = base.port.or_else(|| default_url_port(&base.scheme));
    let expected_repo = repo.and_then(|r| r.split_once('/'));
    for entry in link_header.split(',') {
        let mut parts = entry.split(';');
        let Some(url_part_raw) = parts.next() else {
            continue;
        };
        let url_part = url_part_raw.trim();
        let Some(after_lt) = url_part.strip_prefix('<') else {
            continue;
        };
        let Some(end) = after_lt.find('>') else {
            continue;
        };
        if end < 1 {
            continue;
        }
        let candidate = &after_lt[..end];
        let mut has_next = false;
        for attr in parts {
            if let Some((name, value)) = attr.trim().split_once('=')
                && name.trim().eq_ignore_ascii_case("rel")
                && value
                    .trim()
                    .trim_matches('"')
                    .split_whitespace()
                    .any(|rel| rel == "next")
            {
                has_next = true;
            }
        }
        if !has_next {
            continue;
        }
        let Some(parsed) = ParsedUrl::parse(candidate) else {
            return Ok(None);
        };
        let repo_match = parsed
            .path
            .strip_prefix("/repos/")
            .and_then(|rest| rest.strip_suffix("/releases"))
            .and_then(|inner| inner.split_once('/'))
            .filter(|(owner, name)| {
                !owner.is_empty()
                    && !name.is_empty()
                    && !name.contains('/')
                    && is_valid_repo(&format!("{owner}/{name}"))
            });
        let repo_id_match = parsed
            .path
            .strip_prefix("/repositories/")
            .and_then(|rest| rest.strip_suffix("/releases"))
            .is_some_and(|id| {
                !id.is_empty()
                    && !id.starts_with('0')
                    && id.bytes().all(|b| b.is_ascii_digit())
            });
        if let (Some((exp_owner, exp_name)), Some((got_owner, got_name))) =
            (expected_repo, repo_match)
            && (!got_owner.eq_ignore_ascii_case(exp_owner)
                || !got_name.eq_ignore_ascii_case(exp_name))
        {
            return Err("GitHub returned a release page for a different repository".to_owned());
        }
        let parsed_port = parsed.port.or_else(|| default_url_port(&parsed.scheme));
        if parsed.scheme == base.scheme
            && parsed.host == base.host
            && parsed_port == base_port
            && !parsed.has_userinfo
            && (repo_match.is_some() || repo_id_match)
            && parsed.fragment.is_none()
        {
            return Ok(Some(candidate.to_owned()));
        }
        return Ok(None);
    }
    Ok(None)
}

pub fn github_next_page_url(
    link_header: &str,
    repo: Option<&str>,
) -> Result<Option<String>, String> {
    github_next_page_url_with_base(link_header, repo, DEFAULT_GITHUB_API_ROOT)
}

pub fn decode_github_manifest_response(payload: &[u8]) -> Result<Value, String> {
    let response: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode the latest release manifest".to_owned())?;
    let obj = response
        .as_object()
        .ok_or_else(|| "could not decode the latest release manifest".to_owned())?;
    if obj.get("encoding").and_then(Value::as_str) != Some("base64") {
        return Err("could not decode the latest release manifest".to_owned());
    }
    let encoded = obj
        .get("content")
        .and_then(Value::as_str)
        .ok_or_else(|| "could not decode the latest release manifest".to_owned())?;
    let decoded = base64_decode(encoded)
        .map_err(|_| "could not decode the latest release manifest".to_owned())?;
    let manifest: Value = serde_json::from_slice(&decoded)
        .map_err(|_| "could not decode the latest release manifest".to_owned())?;
    validate_manifest_shape(manifest)
}

pub fn component_index(manifest: &Value) -> BTreeMap<String, Value> {
    let mut map = BTreeMap::new();
    if let Some(components) = manifest.get("components").and_then(Value::as_array) {
        for component in components {
            if let Some(id) = component.get("id").and_then(Value::as_str) {
                map.insert(id.to_owned(), component.clone());
            }
        }
    }
    map
}

pub fn installable_components(manifest: &Value) -> Vec<Value> {
    let mut list: Vec<Value> = manifest
        .get("components")
        .and_then(Value::as_array)
        .map(|arr| {
            arr.iter()
                .filter(|c| {
                    c.get("release").and_then(Value::as_bool) == Some(true)
                        && c.get("install")
                            .and_then(Value::as_str)
                            .is_some_and(|k| INSTALLABLE_KINDS.contains(&k))
                })
                .cloned()
                .collect()
        })
        .unwrap_or_default();
    list.sort_by(|a, b| {
        let aid = a.get("id").and_then(Value::as_str).unwrap_or("").to_ascii_lowercase();
        let bid = b.get("id").and_then(Value::as_str).unwrap_or("").to_ascii_lowercase();
        aid.cmp(&bid)
    });
    list
}

pub fn release_tag(component: &Value, manifest: &Value) -> Result<String, String> {
    let id = component.get("id").and_then(Value::as_str).unwrap_or("app");
    let version = component
        .get("version")
        .and_then(Value::as_str)
        .ok_or_else(|| format!("release manifest has an invalid version for {id}"))?;
    let seq = version
        .strip_prefix("v0.0.")
        .filter(|_| parse_v00_sequence(version).is_some())
        .ok_or_else(|| format!("release manifest has an invalid version for {id}"))?;
    let template = manifest
        .get("tag_format")
        .and_then(Value::as_str)
        .ok_or_else(|| "release manifest has an invalid tag format".to_owned())?;
    Ok(template
        .replace("{{", "\x00")
        .replace("}}", "\x01")
        .replace("{component}", id)
        .replace("{version}", version)
        .replace("{sequence}", seq)
        .replace('\x00', "{")
        .replace('\x01', "}"))
}

pub fn expected_release_assets(
    component: &Value,
    cpu: &str,
    version_override: Option<&str>,
) -> Result<BTreeSet<String>, String> {
    let identifier = component
        .get("id")
        .and_then(Value::as_str)
        .ok_or_else(|| "release manifest component missing id".to_owned())?;
    let selected_version = version_override
        .or_else(|| component.get("version").and_then(Value::as_str))
        .ok_or_else(|| format!("release manifest has an invalid version for {identifier}"))?;
    let selected_seq = parse_v00_sequence(selected_version)
        .ok_or_else(|| format!("release manifest has an invalid version for {identifier}"))?;

    let mut names = BTreeSet::new();
    let artifacts: Vec<&str> = match component.get("artifacts").and_then(Value::as_array) {
        Some(arr) => arr.iter().filter_map(Value::as_str).collect(),
        None => component
            .get("artifact")
            .and_then(Value::as_str)
            .into_iter()
            .collect(),
    };
    for value in artifacts {
        if !value.is_empty()
            && let Some(base) = Path::new(value).file_name().and_then(|n| n.to_str())
        {
            names.insert(format!("{identifier}-{cpu}-{base}"));
        }
    }
    if let Some(raw_runtime) = component.get("runtime_assets") {
        let runtime_assets = raw_runtime
            .as_array()
            .ok_or_else(|| format!("release manifest has invalid runtime assets for {identifier}"))?;
        for asset in runtime_assets {
            let Some(obj) = asset.as_object() else { continue };
            if let Some(intro) = obj.get("introduced_in").and_then(Value::as_str)
                && let Some(intro_seq) = parse_v00_sequence(intro)
                && selected_seq < intro_seq
            {
                continue;
            }
            let asset_name = if obj.get("archive").and_then(Value::as_bool) == Some(true) {
                obj.get("source")
                    .and_then(Value::as_str)
                    .filter(|s| !s.is_empty())
                    .and_then(|s| Path::new(s).file_name().and_then(|n| n.to_str()))
                    .map(str::to_owned)
            } else {
                obj.get("install")
                    .and_then(Value::as_str)
                    .filter(|s| !s.is_empty())
                    .map(|s| s.replace('/', "-"))
            };
            if let Some(name) = asset_name {
                names.insert(format!("{identifier}-{cpu}-runtime-{name}"));
            }
        }
    }
    if let Some(bundle) = component.get("plasmoid_bundle")
        && !bundle.is_null()
    {
        if !bundle.is_object() {
            return Err(format!(
                "release manifest has an invalid plasmoid bundle for {identifier}"
            ));
        }
        names.insert(format!("{identifier}-{cpu}-runtime-plasmoids.zip"));
    }
    if names.is_empty() {
        return Err(format!(
            "release manifest has no installable assets for {identifier}"
        ));
    }
    Ok(names)
}

fn release_version_from_tag(tag: &str, component: &Value, manifest: &Value) -> Result<Option<String>, String> {
    let current_version = component
        .get("version")
        .and_then(Value::as_str)
        .ok_or_else(|| "release manifest has an invalid version".to_owned())?;
    let current_seq = parse_v00_sequence(current_version)
        .ok_or_else(|| "release manifest has an invalid version".to_owned())?;
    let mut i = 0;
    let bytes = tag.as_bytes();
    while i < bytes.len() {
        if bytes[i].is_ascii_digit() {
            let start = i;
            while i < bytes.len() && bytes[i].is_ascii_digit() {
                i += 1;
            }
            let num_str = &tag[start..i];
            if num_str.len() <= 20
                && let Ok(seq) = num_str.parse::<u64>()
                && seq <= current_seq
            {
                let candidate = format!("v0.0.{seq}");
                let mut cloned = component.clone();
                if let Some(map) = cloned.as_object_mut() {
                    map.insert("version".to_owned(), Value::String(candidate.clone()));
                }
                if release_tag(&cloned, manifest)? == tag {
                    return Ok(Some(candidate));
                }
            }
        } else {
            i += 1;
        }
    }
    Ok(None)
}

pub fn decode_github_release_versions(
    payload: &[u8],
    manifest: &Value,
) -> Result<BTreeMap<String, BTreeMap<String, String>>, String> {
    let releases: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode the published release list".to_owned())?;
    let list = releases
        .as_array()
        .ok_or_else(|| "GitHub returned an invalid release list".to_owned())?;
    let mut by_tag: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
    for release in list {
        let Some(obj) = release.as_object() else { continue };
        if obj.get("draft").and_then(Value::as_bool) == Some(true)
            || obj.get("prerelease").and_then(Value::as_bool) == Some(true)
        {
            continue;
        }
        let Some(tag) = obj.get("tag_name").and_then(Value::as_str) else {
            continue;
        };
        let Some(assets) = obj.get("assets").and_then(Value::as_array) else {
            continue;
        };
        let entry = by_tag.entry(tag.to_owned()).or_default();
        for asset in assets {
            let Some(aobj) = asset.as_object() else { continue };
            let state = aobj.get("state").and_then(Value::as_str).unwrap_or("uploaded");
            if state == "uploaded"
                && let Some(name) = aobj.get("name").and_then(Value::as_str)
            {
                entry.insert(name.to_owned());
            }
        }
    }
    let cpus: Vec<String> = manifest
        .get("cpu_targets")
        .and_then(Value::as_object)
        .map(|m| m.keys().cloned().collect())
        .unwrap_or_default();
    let mut available = BTreeMap::new();
    for component in installable_components(manifest) {
        let id = component.get("id").and_then(Value::as_str).unwrap_or("").to_owned();
        let mut present: BTreeMap<String, String> = BTreeMap::new();
        for (tag, names) in &by_tag {
            let Some(version) = release_version_from_tag(tag, &component, manifest)? else {
                continue;
            };
            let version_seq = parse_v00_sequence(&version).unwrap_or(0);
            for cpu in &cpus {
                let expected = expected_release_assets(&component, cpu, Some(&version))?;
                if !expected.is_subset(names) {
                    continue;
                }
                let replace = match present.get(cpu) {
                    None => true,
                    Some(prev) => version_seq > parse_v00_sequence(prev).unwrap_or(0),
                };
                if replace {
                    present.insert(cpu.clone(), version.clone());
                }
            }
        }
        available.insert(id, present);
    }
    Ok(available)
}

pub fn decode_github_release_asset_digests(
    payload: &[u8],
    manifest: &Value,
    cpu: &str,
    versions: &BTreeMap<String, BTreeMap<String, String>>,
) -> Result<BTreeMap<String, ReleaseAssetDigestSet>, String> {
    let releases: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode the published release list".to_owned())?;
    let list = releases
        .as_array()
        .ok_or_else(|| "GitHub returned an invalid release list".to_owned())?;
    let mut out = BTreeMap::new();
    for component in installable_components(manifest) {
        let Some(id) = component.get("id").and_then(Value::as_str) else {
            continue;
        };
        let Some(version) = versions.get(id).and_then(|m| m.get(cpu)) else {
            continue;
        };
        let mut selected = component.clone();
        if let Some(obj) = selected.as_object_mut() {
            obj.insert("version".to_owned(), Value::String(version.clone()));
        }
        let tag = release_tag(&selected, manifest)?;
        let expected = expected_release_assets(&component, cpu, Some(version))?;
        let mut digests = BTreeMap::new();
        for release in list {
            let Some(obj) = release.as_object() else {
                continue;
            };
            if obj.get("draft").and_then(Value::as_bool) == Some(true)
                || obj.get("prerelease").and_then(Value::as_bool) == Some(true)
                || obj.get("tag_name").and_then(Value::as_str) != Some(tag.as_str())
            {
                continue;
            }
            let Some(assets) = obj.get("assets").and_then(Value::as_array) else {
                continue;
            };
            for asset in assets {
                let Some(aobj) = asset.as_object() else {
                    continue;
                };
                let state = aobj.get("state").and_then(Value::as_str).unwrap_or("uploaded");
                if state != "uploaded" {
                    continue;
                }
                let Some(name) = aobj.get("name").and_then(Value::as_str) else {
                    continue;
                };
                if !expected.contains(name) {
                    continue;
                }
                let Some(digest) = aobj.get("digest").and_then(Value::as_str) else {
                    continue;
                };
                let Some(hex) = digest.strip_prefix("sha256:") else {
                    continue;
                };
                if is_sha256_hex(hex) {
                    digests.insert(name.to_owned(), hex.to_owned());
                }
            }
        }
        if !digests.is_empty() {
            out.insert(
                id.to_owned(),
                ReleaseAssetDigestSet {
                    version: version.clone(),
                    digests,
                },
            );
        }
    }
    Ok(out)
}

pub fn decode_github_releases_response(
    payload: &[u8],
    manifest: &Value,
) -> Result<BTreeMap<String, BTreeSet<String>>, String> {
    let versions = decode_github_release_versions(payload, manifest)?;
    Ok(versions
        .into_iter()
        .map(|(id, cpus)| (id, cpus.into_keys().collect()))
        .collect())
}

pub fn decode_github_release_test_statuses_by_version(
    payload: &[u8],
    manifest: &Value,
    repo: &str,
) -> Result<BTreeMap<String, BTreeMap<String, ReleaseTestStatus>>, String> {
    let releases: Value = serde_json::from_slice(payload)
        .map_err(|_| "could not decode the published release list".to_owned())?;
    let list = releases
        .as_array()
        .ok_or_else(|| "GitHub returned an invalid release list".to_owned())?;
    if !is_valid_repo(repo) {
        return Err("repository must use owner/name form".to_owned());
    }
    let expected_prefix = format!("/{repo}/actions/runs/");
    let mut by_tag: BTreeMap<String, &str> = BTreeMap::new();
    for release in list {
        let Some(obj) = release.as_object() else { continue };
        if obj.get("draft").and_then(Value::as_bool) == Some(true)
            || obj.get("prerelease").and_then(Value::as_bool) == Some(true)
        {
            continue;
        }
        if let (Some(tag), Some(body)) = (
            obj.get("tag_name").and_then(Value::as_str),
            obj.get("body").and_then(Value::as_str),
        ) {
            by_tag.entry(tag.to_owned()).or_insert(body);
        }
    }

    let mut result: BTreeMap<String, BTreeMap<String, ReleaseTestStatus>> = BTreeMap::new();
    for component in installable_components(manifest) {
        let id = component.get("id").and_then(Value::as_str).unwrap_or("");
        for (tag, body) in &by_tag {
            let Some(version) = release_version_from_tag(tag, &component, manifest)? else {
                continue;
            };
            let Some(start) = body.find("<!-- commonui-ci-tests:") else {
                continue;
            };
            let rest = &body[start + "<!-- commonui-ci-tests:".len()..];
            let Some(end) = rest.find("-->") else {
                continue;
            };
            let Ok(Value::Object(meta)) = serde_json::from_str::<Value>(rest[..end].trim()) else {
                continue;
            };
            if meta.get("schema_version").and_then(Value::as_i64) != Some(1)
                || meta.get("component").and_then(Value::as_str) != Some(id)
                || meta.get("version").and_then(Value::as_str) != Some(version.as_str())
            {
                continue;
            }
            let Some(res) = meta.get("result").and_then(Value::as_str) else {
                continue;
            };
            if !matches!(res, "pending" | "success" | "failure" | "skipped") {
                continue;
            }
            let Some(url_str) = meta.get("url").and_then(Value::as_str) else {
                continue;
            };
            let Some(parsed) = ParsedUrl::parse(url_str) else {
                continue;
            };
            let Some(run_id_str) = parsed.path.strip_prefix(&expected_prefix) else {
                continue;
            };
            if parsed.scheme != "https"
                || parsed.host != "github.com"
                || parsed.has_userinfo
                || parsed.port.is_some()
                || run_id_str.is_empty()
                || !run_id_str.bytes().all(|b| b.is_ascii_digit())
                || parsed.query.is_some()
                || parsed.fragment.is_some()
            {
                continue;
            }
            result.entry(id.to_owned()).or_default().insert(
                version,
                ReleaseTestStatus {
                    result: res.to_owned(),
                    url: url_str.to_owned(),
                },
            );
        }
    }
    Ok(result)
}

pub fn decode_github_release_test_statuses(
    payload: &[u8],
    manifest: &Value,
    repo: &str,
) -> Result<BTreeMap<String, ReleaseTestStatus>, String> {
    let by_ver = decode_github_release_test_statuses_by_version(payload, manifest, repo)?;
    let mut out = BTreeMap::new();
    for component in installable_components(manifest) {
        let id = component.get("id").and_then(Value::as_str).unwrap_or("");
        let version = component.get("version").and_then(Value::as_str).unwrap_or("");
        if let Some(status) = by_ver.get(id).and_then(|m| m.get(version)) {
            out.insert(id.to_owned(), status.clone());
        }
    }
    Ok(out)
}

pub fn install_order(identifier: &str, manifest: &Value) -> Result<Vec<String>, String> {
    let components = component_index(manifest);
    if !components.contains_key(identifier) {
        return Err(format!("unknown component '{identifier}'"));
    }
    let mut ordered = Vec::new();
    let mut visiting = HashSet::new();

    fn visit(
        current: &str,
        components: &BTreeMap<String, Value>,
        visiting: &mut HashSet<String>,
        ordered: &mut Vec<String>,
    ) -> Result<(), String> {
        if visiting.contains(current) {
            return Err(format!("install dependency cycle includes {current}"));
        }
        if ordered.iter().any(|x| x == current) {
            return Ok(());
        }
        visiting.insert(current.to_owned());
        if let Some(deps) = components[current]
            .get("install_requires")
            .and_then(Value::as_array)
        {
            for dep_val in deps {
                let Some(dep) = dep_val.as_str() else { continue };
                if !components.contains_key(dep) {
                    return Err(format!("{current} requires unknown component {dep}"));
                }
                visit(dep, components, visiting, ordered)?;
            }
        }
        visiting.remove(current);
        ordered.push(current.to_owned());
        Ok(())
    }

    visit(identifier, &components, &mut visiting, &mut ordered)?;
    Ok(ordered)
}

pub fn env_requirement_names(manifest: &Value) -> Result<Vec<String>, String> {
    let mut names = BTreeSet::new();
    let components = manifest
        .get("components")
        .and_then(Value::as_array)
        .ok_or_else(|| "release manifest missing components".to_owned())?;
    for component in components {
        let id = component.get("id").and_then(Value::as_str).unwrap_or("app");
        let Some(reqs) = component.get("env_requirements").and_then(Value::as_array) else {
            continue;
        };
        for req in reqs {
            let obj = req
                .as_object()
                .ok_or_else(|| format!("{id} has invalid environment metadata"))?;
            let source = obj
                .get("source")
                .and_then(Value::as_str)
                .unwrap_or("private-env");
            if !matches!(source, "private-env" | "installer") {
                return Err(format!("{id} has an invalid environment requirement source"));
            }
            if source == "installer" {
                continue;
            }
            let name = obj
                .get("name")
                .and_then(Value::as_str)
                .filter(|n| is_valid_env_name(n))
                .ok_or_else(|| format!("{id} has an invalid environment variable name"))?;
            names.insert(name.to_owned());
        }
    }
    Ok(names.into_iter().collect())
}

pub fn missing_requirements(
    identifier: &str,
    manifest: &Value,
    environ: &HashMap<String, String>,
    dotenv_path: Option<&Path>,
    configured_roots: Option<&BTreeMap<String, String>>,
    presence_override: Option<&BTreeMap<String, bool>>,
) -> Result<Vec<MissingRequirement>, String> {
    let components = component_index(manifest);
    let computed;
    let presence = match presence_override {
        Some(p) => p,
        None => {
            computed = environment_presence(environ, dotenv_path);
            &computed
        }
    };
    let mut missing = Vec::new();
    let mut seen = HashSet::new();
    for component_id in install_order(identifier, manifest)? {
        let component = &components[&component_id];
        let Some(raw_reqs) = component.get("env_requirements") else {
            continue;
        };
        let reqs = raw_reqs
            .as_array()
            .ok_or_else(|| format!("{component_id} env_requirements must be a list"))?;
        for req in reqs {
            let obj = req
                .as_object()
                .ok_or_else(|| format!("{component_id} has invalid environment metadata"))?;
            let name = obj
                .get("name")
                .and_then(Value::as_str)
                .filter(|n| is_valid_env_name(n))
                .ok_or_else(|| format!("{component_id} has an invalid environment variable name"))?;
            let feature = obj
                .get("feature")
                .and_then(Value::as_str)
                .filter(|f| !f.is_empty())
                .ok_or_else(|| {
                    format!("{component_id} has an invalid environment feature description")
                })?;
            let source = obj
                .get("source")
                .and_then(Value::as_str)
                .unwrap_or("private-env");
            if !matches!(source, "private-env" | "installer") {
                return Err(format!(
                    "{component_id} has an invalid environment requirement source"
                ));
            }
            let available = if source == "installer" {
                configured_roots
                    .and_then(|m| m.get(name))
                    .is_some_and(|v| !v.trim().is_empty())
            } else {
                presence.get(name).copied().unwrap_or(false)
            };
            let key = (name.to_owned(), feature.to_owned(), component_id.clone());
            if !available && seen.insert(key) {
                missing.push(MissingRequirement {
                    name: name.to_owned(),
                    feature: feature.to_owned(),
                    component: component_id.clone(),
                });
            }
        }
    }
    Ok(missing)
}

pub fn read_installed_state(path: &Path) -> Result<BTreeMap<String, InstalledEntry>, String> {
    let meta = match fs::symlink_metadata(path) {
        Ok(m) => m,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => return Ok(BTreeMap::new()),
        Err(_) => return Err("installed release state is unreadable or invalid".to_owned()),
    };
    if meta.file_type().is_symlink() || !meta.is_file() {
        return Err("installed release state must be a regular file".to_owned());
    }
    let text = fs::read_to_string(path)
        .map_err(|_| "installed release state is unreadable or invalid".to_owned())?;
    let Value::Object(state) = serde_json::from_str::<Value>(&text)
        .map_err(|_| "installed release state is unreadable or invalid".to_owned())?
    else {
        return Err("installed release state must be an object".to_owned());
    };
    let mut result = BTreeMap::new();
    for (id, entry) in state {
        let Some(obj) = entry.as_object() else { continue };
        if let (Some(version), Some(cpu), Some(repo)) = (
            obj.get("version").and_then(Value::as_str),
            obj.get("cpu").and_then(Value::as_str),
            obj.get("repo").and_then(Value::as_str),
        ) {
            result.insert(
                id,
                InstalledEntry {
                    version: version.to_owned(),
                    cpu: cpu.to_owned(),
                    repo: repo.to_owned(),
                },
            );
        }
    }
    Ok(result)
}

pub fn read_development_builds(install_dir: &Path) -> BTreeMap<String, DevBuildInfo> {
    let mut result = BTreeMap::new();
    for id in DEVELOPMENT_BUILD_INFO_APPS {
        let metadata_path = install_dir.join(format!("{id}.commonui-build-info.json"));
        let Ok(mut file) = OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW)
            .open(&metadata_path)
        else {
            continue;
        };
        if !file.metadata().is_ok_and(|m| m.file_type().is_file()) {
            continue;
        }
        let mut buf = Vec::new();
        if file.by_ref().take(8193).read_to_end(&mut buf).is_err() || buf.len() > 8192 {
            continue;
        }
        let Ok(Value::Object(info)) = serde_json::from_slice::<Value>(&buf) else {
            continue;
        };
        if info.get("app_id").and_then(Value::as_str) != Some(id)
            || info.get("channel").and_then(Value::as_str) != Some("development")
        {
            continue;
        }
        let (Some(commit), Some(branch), Some(dirty)) = (
            info.get("commit").and_then(Value::as_str),
            info.get("branch").and_then(Value::as_str),
            info.get("dirty").and_then(Value::as_bool),
        ) else {
            continue;
        };
        if commit.is_empty() || commit.len() > 80 || branch.len() > 120 {
            continue;
        }
        result.insert(
            id.to_owned(),
            DevBuildInfo {
                commit: commit.to_owned(),
                branch: branch.to_owned(),
                dirty,
            },
        );
    }
    result
}

pub fn development_build_tooltip(info: &DevBuildInfo) -> String {
    let branch_clean = info
        .branch
        .split_whitespace()
        .collect::<Vec<_>>()
        .join(" ");
    let branch = if branch_clean.is_empty() {
        "unknown branch"
    } else {
        branch_clean.as_str()
    };
    let commit = info.commit.strip_suffix("-dirty").unwrap_or(&info.commit);
    let short_commit = if commit.is_empty() {
        "unknown commit"
    } else {
        &commit[..commit.len().min(12)]
    };
    let tree = if info.dirty {
        "dirty working tree"
    } else {
        "clean source tree"
    };
    format!(
        "Development build from {branch} ({short_commit}, {tree}). Published releases are checked separately."
    )
}

pub fn app_status(
    component: &Value,
    installed: Option<&InstalledEntry>,
    selected_cpu: &str,
    repo: &str,
    dev_build: Option<&DevBuildInfo>,
) -> String {
    if dev_build.is_some() {
        return "Development build".to_owned();
    }
    let Some(inst) = installed else {
        return "Not installed".to_owned();
    };
    let target_ver = component.get("version").and_then(Value::as_str).unwrap_or("");
    if inst.version != target_ver {
        return "Update available".to_owned();
    }
    if inst.cpu != selected_cpu {
        return format!("Installed ({})", inst.cpu);
    }
    if inst.repo != repo {
        return "Installed from another repo".to_owned();
    }
    "Up to date".to_owned()
}

pub fn pending_release_message(
    component: &Value,
    published_version: Option<&str>,
    selected_cpu: &str,
    build_in_progress: bool,
) -> Option<String> {
    let declared = component.get("version").and_then(Value::as_str)?;
    let declared_seq = parse_v00_sequence(declared)?;
    let Some(published) = published_version else {
        return Some(if build_in_progress {
            format!(
                "Release build in progress: {declared} is being prepared, but no complete published release is available for the {selected_cpu} CPU target yet."
            )
        } else {
            format!(
                "Release not published: {declared} is declared, but no complete published release is available for the {selected_cpu} CPU target yet."
            )
        });
    };
    let published_seq = parse_v00_sequence(published)?;
    if declared_seq <= published_seq {
        return None;
    }
    Some(if build_in_progress {
        format!(
            "Release build in progress: {declared} is being prepared; the latest complete published release for the {selected_cpu} CPU target is {published}."
        )
    } else {
        format!(
            "New release pending: {declared} is declared; the latest complete published release for the {selected_cpu} CPU target is {published}. The newer release is not available to install yet."
        )
    })
}

pub fn safe_relative_path(value: &str, label: &str) -> Result<PathBuf, String> {
    if value.is_empty() {
        return Err(format!("unsafe {label} path in release manifest"));
    }
    let path = Path::new(value);
    if path.is_absolute() {
        return Err(format!("unsafe {label} path in release manifest"));
    }
    let mut out = PathBuf::new();
    for comp in path.components() {
        match comp {
            Component::Normal(s) => out.push(s),
            Component::CurDir => continue,
            _ => return Err(format!("unsafe {label} path in release manifest")),
        }
    }
    if out.as_os_str().is_empty() {
        return Err(format!("unsafe {label} path in release manifest"));
    }
    Ok(out)
}

pub fn component_requires_sync_repo(component: &Value) -> bool {
    if let Some(id) = component.get("id").and_then(Value::as_str)
        && SYNC_DEPENDENT_COMPONENT_IDS.contains(&id)
    {
        return true;
    }
    component
        .get("env_requirements")
        .and_then(Value::as_array)
        .is_some_and(|reqs| {
            reqs.iter()
                .any(|r| r.get("name").and_then(Value::as_str) == Some(SYNC_REPO_VARIABLE))
        })
}

pub fn runtime_environment(
    component: &Value,
    data_home: &Path,
) -> Result<Vec<(String, PathBuf)>, String> {
    let mut values = Vec::new();
    let id = component.get("id").and_then(Value::as_str).unwrap_or("app");
    let Some(assets) = component.get("runtime_assets").and_then(Value::as_array) else {
        return Ok(values);
    };
    for asset in assets {
        let Some(name) = asset.get("env").and_then(Value::as_str).filter(|s| !s.is_empty()) else {
            continue;
        };
        if !is_valid_env_name(name) {
            return Err(format!("{id} has an invalid runtime environment variable"));
        }
        let install = asset.get("install").and_then(Value::as_str).unwrap_or("");
        let relative = safe_relative_path(install, "runtime asset")?;
        values.push((name.to_owned(), data_home.join(relative)));
    }
    Ok(values)
}

pub fn component_has_plasmoid_bundle(component: &Value) -> bool {
    component
        .get("plasmoid_bundle")
        .and_then(|b| b.get("install"))
        .and_then(Value::as_str)
        .is_some_and(|s| !s.is_empty())
}

pub fn release_component_for_cpu(component: &Value, cpu: &str, available_versions: &BTreeMap<String, BTreeMap<String, String>>) -> Value {
    let id = component.get("id").and_then(Value::as_str).unwrap_or("");
    let Some(ver) = available_versions.get(id).and_then(|m| m.get(cpu)) else {
        return component.clone();
    };
    if component.get("version").and_then(Value::as_str) == Some(ver.as_str()) {
        return component.clone();
    }
    let mut cloned = component.clone();
    if let Some(map) = cloned.as_object_mut() {
        map.insert("version".to_owned(), Value::String(ver.clone()));
    }
    cloned
}

pub fn debug_check_brand_helper(brand: &str, needle: &str) -> bool {
    contains_ci(brand, needle)
}
