use crate::config::{
    installed_state_path, login_update_state_path, read_versioned_registry,
    write_versioned_registry,
};
use crate::github::GitHubClient;
use crate::manifest::{
    InstalledEntry, decode_github_manifest_response, decode_github_release_versions,
    detect_cpu_target, github_manifest_url_with_base, github_next_page_url_with_base,
    github_releases_url_with_base, read_installed_state,
};
use crate::parse_v00_sequence;
use crate::self_update::{DEFAULT_GITHUB_API_ROOT, github_api_base_https_only};
use serde_json::{Map, Value};
use std::collections::BTreeMap;
use std::path::Path;
use std::time::{Duration, Instant};

pub const LOGIN_UPDATE_CHECK_TIMEOUT_SECS: u64 = 60;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct UpdateItem {
    pub id: String,
    pub installed: String,
    pub available: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NewAppItem {
    pub id: String,
    pub version: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LoginCheckResult {
    pub available: BTreeMap<String, String>,
    pub updates: Vec<UpdateItem>,
    pub new_apps: Vec<NewAppItem>,
    pub selected_cpu: String,
    pub notification: String,
    pub known_was_missing: bool,
    pub state_writable: bool,
    pub notified: bool,
}

pub fn fetch_github_login_update_inputs<F>(repo: &str, fetch: F) -> Result<(Value, Vec<u8>), String>
where
    F: FnMut(&str) -> Result<(Vec<u8>, String), String>,
{
    fetch_github_login_update_inputs_with_api_base(repo, DEFAULT_GITHUB_API_ROOT, fetch)
}

pub fn fetch_github_login_update_inputs_with_api_base<F>(
    repo: &str,
    api_base: &str,
    mut fetch: F,
) -> Result<(Value, Vec<u8>), String>
where
    F: FnMut(&str) -> Result<(Vec<u8>, String), String>,
{
    let deadline = Instant::now() + Duration::from_secs(LOGIN_UPDATE_CHECK_TIMEOUT_SECS);
    let (manifest_payload, _) = fetch(&github_manifest_url_with_base(repo, api_base)?)?;
    let manifest = decode_github_manifest_response(&manifest_payload)?;
    let mut pages = Vec::new();
    let mut url = github_releases_url_with_base(repo, api_base, 1)?;
    let mut visited = std::collections::HashSet::new();
    visited.insert(url.clone());

    loop {
        if Instant::now() >= deadline {
            return Err("login update check timed out".to_owned());
        }
        let (payload, link) = fetch(&url)?;
        let page: Value = serde_json::from_slice(&payload)
            .map_err(|_| "could not decode the published release list".to_owned())?;
        let arr = page.as_array().ok_or_else(|| "GitHub returned an invalid release list".to_owned())?;
        for item in arr {
            if !item.is_object() {
                return Err("GitHub returned an invalid release list".to_owned());
            }
            pages.push(item.clone());
        }
        let Some(next) = github_next_page_url_with_base(&link, Some(repo), api_base)? else {
            break;
        };
        if !visited.insert(next.clone()) {
            return Err("GitHub returned a repeated release page".to_owned());
        }
        if visited.len() > 100 {
            return Err("GitHub returned too many release pages".to_owned());
        }
        url = next;
    }
    let bytes = serde_json::to_vec(&Value::Array(pages)).map_err(|e| format!("could not encode release pages: {e}"))?;
    Ok((manifest, bytes))
}

pub type LoginUpdateCheck = (BTreeMap<String, String>, Vec<UpdateItem>, Vec<NewAppItem>);

pub fn login_update_check_result(
    manifest: &Value,
    releases_payload: &[u8],
    installed: &BTreeMap<String, InstalledEntry>,
    selected_cpu: &str,
    known_apps: Option<&BTreeMap<String, String>>,
) -> Result<LoginUpdateCheck, String> {
    let versions = decode_github_release_versions(releases_payload, manifest)?;
    let mut available = BTreeMap::new();
    for (id, cpus) in versions {
        if let Some(ver) = cpus.get(selected_cpu) {
            available.insert(id, ver.clone());
        }
    }
    let mut updates = Vec::new();
    for (id, published) in &available {
        let Some(entry) = installed.get(id) else {
            continue;
        };
        if let (Some(inst_n), Some(pub_n)) = (parse_v00_sequence(&entry.version), parse_v00_sequence(published))
            && pub_n > inst_n
        {
            updates.push(UpdateItem { id: id.clone(), installed: entry.version.clone(), available: published.clone() });
        }
    }
    let mut new_apps = Vec::new();
    if let Some(known) = known_apps {
        for (id, version) in &available {
            if !known.contains_key(id) {
                new_apps.push(NewAppItem { id: id.clone(), version: version.clone() });
            }
        }
    }
    Ok((available, updates, new_apps))
}

pub fn login_update_notification_body(updates: &[UpdateItem], new_apps: &[NewAppItem]) -> String {
    let mut lines = Vec::new();
    if !updates.is_empty() {
        let details = updates.iter().map(|u| format!("{} {} (installed {})", u.id, u.available, u.installed)).collect::<Vec<_>>().join(", ");
        lines.push(format!("App updates available: {details}"));
    }
    if !new_apps.is_empty() {
        let details = new_apps.iter().map(|a| format!("{} {}", a.id, a.version)).collect::<Vec<_>>().join(", ");
        lines.push(format!("New applications released: {details}"));
    }
    lines.join("\n")
}

pub fn read_login_update_state(path: &Path) -> (Option<BTreeMap<String, String>>, bool) {
    let (doc, value, writable) = read_versioned_registry(path, "known_apps");
    if !writable {
        return (None, false);
    }
    if doc.is_empty() || !doc.contains_key("known_apps") {
        return (None, true);
    }
    let Some(Value::Object(map)) = value else {
        return (None, false);
    };
    let mut known = BTreeMap::new();
    for (k, v) in map {
        if let Some(ver) = v.as_str() && parse_v00_sequence(ver).is_some() {
            known.insert(k, ver.to_owned());
        }
    }
    (Some(known), true)
}

pub fn run_login_update_check<F, N>(
    repo: &str,
    data_home: &Path,
    selected_cpu: Option<&str>,
    fetch: F,
    notifier: Option<N>,
) -> Result<LoginCheckResult, String>
where
    F: FnMut(&str) -> Result<(Vec<u8>, String), String>,
    N: FnOnce(&str),
{
    run_login_update_check_with_api_base(
        repo,
        data_home,
        selected_cpu,
        DEFAULT_GITHUB_API_ROOT,
        fetch,
        notifier,
    )
}

pub fn run_login_update_check_with_api_base<F, N>(
    repo: &str,
    data_home: &Path,
    selected_cpu: Option<&str>,
    api_base: &str,
    fetch: F,
    notifier: Option<N>,
) -> Result<LoginCheckResult, String>
where
    F: FnMut(&str) -> Result<(Vec<u8>, String), String>,
    N: FnOnce(&str),
{
    let (manifest, releases_payload) =
        fetch_github_login_update_inputs_with_api_base(repo, api_base, fetch)?;
    let installed = read_installed_state(&installed_state_path(data_home))?;
    let empty_targets = Map::new();
    let targets = manifest.get("cpu_targets").and_then(Value::as_object).unwrap_or(&empty_targets);
    let cpu = match selected_cpu {
        Some(c) if !c.is_empty() => c.to_owned(),
        _ => detect_cpu_target(targets, None, None),
    };
    if cpu.is_empty() {
        return Err("could not determine a supported CPU target".to_owned());
    }
    let state_path = login_update_state_path(data_home);
    let (known_apps, state_writable) = read_login_update_state(&state_path);
    let (available, updates, new_apps) =
        login_update_check_result(&manifest, &releases_payload, &installed, &cpu, known_apps.as_ref())?;
    let notification = login_update_notification_body(&updates, &new_apps);
    let known_was_missing = known_apps.is_none();
    if state_writable {
        let map: Map<String, Value> = available.iter().map(|(k, v)| (k.clone(), Value::String(v.clone()))).collect();
        write_versioned_registry(&state_path, "known_apps", Value::Object(map), 0o600);
    }
    let mut notified = false;
    if !notification.is_empty() && let Some(notify_fn) = notifier {
        notify_fn(&notification);
        notified = true;
    }
    Ok(LoginCheckResult {
        available,
        updates,
        new_apps,
        selected_cpu: cpu,
        notification,
        known_was_missing,
        state_writable,
        notified,
    })
}

pub fn execute_login_update_check(repo: &str, data_home: &Path) -> i32 {
    execute_login_update_check_with_api_base(repo, data_home, DEFAULT_GITHUB_API_ROOT)
}

pub fn execute_login_update_check_with_api_base(repo: &str, data_home: &Path, api_base: &str) -> i32 {
    let client = GitHubClient::new(
        Duration::from_secs(20),
        Some(data_home),
        github_api_base_https_only(api_base),
    );
    let launch_command = crate::notify::installer_update_action_command(Some(repo), Some(data_home));
    let mut notify_succeeded = false;
    let notifier = |body: &str| {
        notify_succeeded = crate::notify::send_login_update_notification(body, Some(&launch_command));
    };
    match run_login_update_check_with_api_base(
        repo,
        data_home,
        None,
        api_base,
        |url| client.get_json(url),
        Some(notifier),
    ) {
        Ok(res) => {
            if !res.notification.is_empty() {
                println!("{}", res.notification);
                if !notify_succeeded {
                    eprintln!("commonui-installer: could not show the update notification");
                }
            }
            0
        }
        Err(err) => {
            eprintln!("commonui-installer: login update check failed: {err}");
            1
        }
    }
}
