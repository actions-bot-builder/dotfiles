//! Startup update checks for clean release builds.
//!
//! Mirrors `libs/go-common/versioncheck`: a clean `main` release build compares
//! its stamped release version against the public `release-components.json`
//! manifest, verifies the matching GitHub release is published with uploaded
//! assets, and shows a `notify-send` action toast whose Update button opens
//! `commonui-installer --app <component>`. Dirty, non-main, development and
//! unstamped builds never contact GitHub, and every failure fails open.

use serde_json::{Map, Value};
use std::collections::HashSet;
use std::env;
use std::path::Path;
use std::process::Command;
use std::thread;
use std::time::{Duration, Instant};

const RELEASE_BRANCH: &str = "main";
const DIRTY_SUFFIX: &str = "-dirty";
const DEFAULT_GITHUB_REPO: &str = "actions-bot-builder/dotfiles";
const DEFAULT_API_ROOT: &str = "https://api.github.com";
const RELEASE_MANIFEST_PATH: &str = "release-components.json";
const DEFAULT_VERIFY_TIMEOUT: Duration = Duration::from_secs(15);
const DEFAULT_RETRY_DELAY: Duration = Duration::from_secs(5);

const UPDATE_ACTION: &str = "Update";
const UPDATE_ACTION_LABEL: &str = "Update";
const UPDATE_ICON: &str = "system-software-update";
const INSTALLER_EXECUTABLE: &str = "commonui-installer";

include!(concat!(env!("OUT_DIR"), "/build_stamp.rs"));

/// The stamped build identity compared against the published release manifest.
#[derive(Clone, Debug, Default, Eq, PartialEq)]
pub struct Build {
    /// Component id from release-components.json.
    pub component: String,
    /// Stamped v0.0.N release version.
    pub version: String,
    /// Stamped git commit; a `-dirty` suffix skips the check.
    pub commit: String,
    /// Stamped git branch; only main (or legacy empty stamps) runs.
    pub branch: String,
    /// Stamped build channel; development builds skip the check.
    pub channel: String,
}

impl Build {
    /// Creates a build stamped by the app Makefile into the shared crate.
    pub fn stamped(component: &str) -> Self {
        Self {
            component: component.trim().to_string(),
            version: STAMPED_VERSION.to_string(),
            commit: STAMPED_COMMIT.to_string(),
            branch: STAMPED_BRANCH.to_string(),
            channel: STAMPED_CHANNEL.to_string(),
        }
    }
}

/// Outcome of one startup update check.
#[derive(Clone, Debug, Default, Eq, PartialEq)]
pub struct CheckResult {
    /// True when a published release manifest was read and compared.
    pub checked: bool,
    /// True only when a newer release is published with uploaded assets.
    pub update_available: bool,
    pub local_version: String,
    pub remote_version: String,
    pub release_tag: String,
    /// Explains what was found, skipped, or why checking failed open.
    pub notice: String,
}

/// One HTTP response returned by the update-check transport.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Response {
    pub status: u16,
    pub body: Vec<u8>,
}

/// Bounded client for the public app release manifest.
#[derive(Clone, Debug)]
pub struct Client {
    pub api_root: String,
    pub github_repo: String,
    pub verify_timeout: Duration,
    pub retry_delay: Duration,
}

impl Default for Client {
    fn default() -> Self {
        Self {
            api_root: DEFAULT_API_ROOT.to_string(),
            github_repo: configured_repo(),
            verify_timeout: DEFAULT_VERIFY_TIMEOUT,
            retry_delay: DEFAULT_RETRY_DELAY,
        }
    }
}

/// Options for one startup-only update check.
#[derive(Clone, Debug)]
pub struct StartupOptions {
    /// Display name used for the notification.
    pub app_name: String,
    pub build: Build,
    pub client: Client,
}

impl StartupOptions {
    pub fn new(app_name: &str, build: Build) -> Self {
        Self {
            app_name: app_name.to_string(),
            build,
            client: Client::default(),
        }
    }
}

/// Eligible reports whether build may check for a published update. Dirty,
/// non-main, development-channel, and unstamped builds never contact GitHub.
pub fn eligible(build: &Build) -> Result<(), String> {
    if build.commit.trim().ends_with(DIRTY_SUFFIX) {
        return Err("dirty checkout".to_string());
    }
    let branch = build.branch.trim();
    if !branch.is_empty() && branch != RELEASE_BRANCH {
        return Err(format!("branch {branch}"));
    }
    let channel = build.channel.trim().to_ascii_lowercase();
    if !channel.is_empty() && channel != "release" {
        return Err(format!("build channel {channel}"));
    }
    if parse_release_version(&build.version).is_none() {
        return Err("no release version stamped at build time".to_string());
    }
    if !valid_component(build.component.trim()) {
        return Err("no release component stamped at build time".to_string());
    }
    Ok(())
}

impl Client {
    /// Compares build with the published release manifest, failing open on any
    /// transport or manifest error. Does not notify or launch the installer.
    pub fn check<F>(&self, build: &Build, mut fetch: F) -> CheckResult
    where
        F: FnMut(&str, &str) -> Result<Response, String>,
    {
        let mut result = CheckResult {
            local_version: build.version.trim().to_string(),
            ..CheckResult::default()
        };
        if let Err(reason) = eligible(build) {
            result.notice = reason;
            return result;
        }

        let repo = self.github_repo.trim().trim_matches('/');
        let repo_base = format!("{}/repos/{repo}", self.api_root.trim_end_matches('/'));
        let deadline = Instant::now() + self.verify_timeout;
        let manifest = loop {
            match fetch_manifest(&repo_base, &mut fetch) {
                Ok(manifest) => break manifest,
                Err(_) => {
                    if self.retry_delay.is_zero() {
                        result.notice = "origin unreachable; continuing unverified".to_string();
                        return result;
                    }
                    let now = Instant::now();
                    if now >= deadline {
                        result.notice = "origin unreachable; continuing unverified".to_string();
                        return result;
                    }
                    thread::sleep(
                        self.retry_delay
                            .min(deadline.saturating_duration_since(now)),
                    );
                }
            }
        };

        let component_id = build.component.trim();
        let Some(component) = manifest_component(&manifest, component_id) else {
            result.notice = format!("release manifest does not list {component_id}");
            return result;
        };
        let remote_version = component
            .get("version")
            .and_then(Value::as_str)
            .unwrap_or_default()
            .to_string();
        result.checked = true;
        result.remote_version = remote_version.clone();

        let local_sequence = parse_release_version(&build.version).unwrap_or_default();
        let remote_sequence = parse_release_version(&remote_version).unwrap_or_default();
        if remote_sequence <= local_sequence {
            result.notice = format!(
                "{component_id} {} is current (latest {remote_version})",
                build.version.trim()
            );
            return result;
        }

        let Some(tag_format) = manifest.get("tag_format").and_then(Value::as_str) else {
            result.notice = "the app release manifest has an invalid tag format".to_string();
            return result;
        };
        let Some(tag) = expand_release_tag(tag_format, component_id, &remote_version) else {
            result.notice = "the app release manifest has an invalid tag format".to_string();
            return result;
        };
        if tag.is_empty() || tag == tag_format || !valid_tag(&tag) {
            result.notice = "the app release manifest has an invalid tag format".to_string();
            return result;
        }

        let release_url = format!("{repo_base}/releases/tags/{tag}");
        let response = match fetch(&release_url, "application/vnd.github+json") {
            Ok(response) => response,
            Err(error) => {
                result.notice = format!("GitHub unreachable while checking {tag}: {error}");
                return result;
            }
        };
        if response.status == 404 {
            result.notice = format!("release {tag} is not published yet");
            return result;
        }
        if response.status != 200 {
            result.notice = format!("GitHub returned {} while checking {tag}", response.status);
            return result;
        }
        let release: Value = match serde_json::from_slice(&response.body) {
            Ok(release) => release,
            Err(error) => {
                result.notice = format!("GitHub returned invalid release JSON for {tag}: {error}");
                return result;
            }
        };
        if !release_published(&release, &tag, component, &manifest) {
            result.notice = format!("release {tag} is not published with its assets yet");
            return result;
        }

        result.update_available = true;
        result.release_tag = tag;
        result.notice = format!(
            "{component_id} {remote_version} is available (installed {})",
            build.version.trim()
        );
        result
    }

    /// Runs the check using `curl` for bounded HTTPS requests.
    pub fn check_default(&self, build: &Build) -> CheckResult {
        let token = auth_token();
        let timeout = self.verify_timeout;
        self.check(build, |url, accept| {
            curl_fetch(url, accept, &token, timeout)
        })
    }
}

/// Performs the startup update check once and, when a newer release is
/// published with assets, shows a desktop notification with an Update button
/// that opens the CommonUI Apps Installer on that component.
pub fn check_at_startup(options: StartupOptions) -> CheckResult {
    let token = auth_token();
    let timeout = options.client.verify_timeout;
    check_at_startup_with(
        options,
        |url, accept| curl_fetch(url, accept, &token, timeout),
        send_update_notification,
        open_installer,
    )
}

/// Launches the startup check in a background thread so app startup never
/// waits on GitHub or on the notification staying open.
pub fn start_startup(app_name: &str, build: Build) {
    let options = StartupOptions::new(app_name, build);
    let thread_name = format!("versioncheck-{}", options.build.component);
    if let Err(error) = thread::Builder::new().name(thread_name).spawn(move || {
        let _ = check_at_startup(options);
    }) {
        eprintln!("VersionCheck: could not start update check: {error}");
    }
}

fn check_at_startup_with<F, N, O>(
    options: StartupOptions,
    fetch: F,
    mut notify: N,
    mut open: O,
) -> CheckResult
where
    F: FnMut(&str, &str) -> Result<Response, String>,
    N: FnMut(&str, &str, &str) -> Result<String, String>,
    O: FnMut(&str) -> Result<(), String>,
{
    let build = &options.build;
    if let Err(reason) = eligible(build) {
        return CheckResult {
            local_version: build.version.trim().to_string(),
            notice: reason,
            ..CheckResult::default()
        };
    }
    let result = options.client.check(build, fetch);
    if !result.update_available {
        return result;
    }

    let mut app_name = options.app_name.trim().to_string();
    if app_name.is_empty() {
        app_name = build.component.trim().to_string();
    }
    let title = format!("Update available: {app_name}");
    let body = format!(
        "{app_name} {} is available (installed {}). Click Update to open the CommonUI Apps Installer.",
        result.remote_version, result.local_version
    );
    match notify(&app_name, &title, &body) {
        Ok(selected) if selected == UPDATE_ACTION => {
            if let Err(error) = open(build.component.trim()) {
                eprintln!(
                    "VersionCheck: could not open CommonUI Apps Installer for {}: {error}",
                    build.component.trim()
                );
            }
        }
        Ok(_) => {}
        Err(error) => {
            eprintln!("VersionCheck: could not show update notification for {app_name}: {error}");
        }
    }
    result
}

fn configured_repo() -> String {
    let repository = env::var("DOTFILES_RELEASE_REPO").unwrap_or_default();
    let repository = repository.trim();
    if valid_repository(repository) {
        repository.to_string()
    } else {
        DEFAULT_GITHUB_REPO.to_string()
    }
}

fn valid_repository(value: &str) -> bool {
    let mut parts = value.split('/');
    let (Some(owner), Some(repo), None) = (parts.next(), parts.next(), parts.next()) else {
        return false;
    };
    valid_repository_segment(owner) && valid_repository_segment(repo)
}

fn valid_repository_segment(value: &str) -> bool {
    !value.is_empty()
        && value != "."
        && value != ".."
        && value
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'.' | b'-'))
}

fn auth_token() -> String {
    for name in ["GH_TOKEN", "GITHUB_TOKEN"] {
        if let Ok(value) = env::var(name) {
            let token = value.trim();
            if !token.is_empty() {
                return token.to_string();
            }
        }
    }
    String::new()
}

fn curl_fetch(url: &str, accept: &str, token: &str, timeout: Duration) -> Result<Response, String> {
    let timeout_seconds = timeout.as_secs().max(1).to_string();
    let mut command = Command::new("curl");
    command.args([
        "--silent",
        "--show-error",
        "--location",
        "--max-time",
        &timeout_seconds,
        "--header",
        &format!("Accept: {accept}"),
    ]);
    if !token.is_empty() {
        command.args(["--header", &format!("Authorization: Bearer {token}")]);
    }
    command.args(["--write-out", "\n%{http_code}", url]);
    let output = command.output().map_err(|error| format!("curl: {error}"))?;
    if !output.status.success() {
        let detail = String::from_utf8_lossy(&output.stderr);
        let detail = detail.trim();
        if detail.is_empty() {
            return Err(format!("curl exited with {}", output.status));
        }
        return Err(format!("curl: {detail}"));
    }
    let stdout = String::from_utf8_lossy(&output.stdout);
    let (body, status_line) = stdout
        .rsplit_once('\n')
        .ok_or_else(|| "curl returned no HTTP status".to_string())?;
    let status = status_line
        .trim()
        .parse::<u16>()
        .map_err(|_| format!("curl returned an invalid HTTP status for {url}"))?;
    Ok(Response {
        status,
        body: body.as_bytes().to_vec(),
    })
}

fn send_update_notification(app_name: &str, title: &str, body: &str) -> Result<String, String> {
    send_update_notification_with(Path::new("notify-send"), app_name, title, body)
}

fn send_update_notification_with(
    program: &Path,
    app_name: &str,
    title: &str,
    body: &str,
) -> Result<String, String> {
    let output = Command::new(program)
        .args([
            "--urgency=critical",
            &format!("--app-name={app_name}"),
            &format!("--icon={UPDATE_ICON}"),
            &format!("--action={UPDATE_ACTION}={UPDATE_ACTION_LABEL}"),
            "--wait",
            title,
            body,
        ])
        .output()
        .map_err(|error| format!("notify-send: {error}"))?;
    if !output.status.success() {
        let detail = String::from_utf8_lossy(&output.stderr);
        let detail = detail.trim();
        if detail.is_empty() {
            return Err(format!("notify-send exited with {}", output.status));
        }
        return Err(format!("notify-send: {detail}"));
    }
    for line in String::from_utf8_lossy(&output.stdout).lines() {
        let selected = line.trim();
        if !selected.is_empty() {
            return Ok(selected.to_string());
        }
    }
    Ok(String::new())
}

fn open_installer(component: &str) -> Result<(), String> {
    let mut command = Command::new(INSTALLER_EXECUTABLE);
    if !component.trim().is_empty() {
        command.args(["--app", component.trim()]);
    }
    #[cfg(unix)]
    {
        use std::os::unix::process::CommandExt;
        command.process_group(0);
    }
    let mut child = command
        .spawn()
        .map_err(|error| format!("start {INSTALLER_EXECUTABLE}: {error}"))?;
    let installer_name = INSTALLER_EXECUTABLE.to_string();
    thread::Builder::new()
        .name("installer-wait".to_string())
        .spawn(move || {
            if let Err(error) = child.wait() {
                eprintln!("VersionCheck: {installer_name} wait failed: {error}");
            }
        })
        .ok();
    Ok(())
}

fn parse_release_version(value: &str) -> Option<u64> {
    let value = value.trim();
    let sequence = value.strip_prefix("v0.0.")?;
    if sequence.is_empty() || !sequence.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    if sequence.len() > 1 && sequence.starts_with('0') {
        return None;
    }
    sequence.parse().ok()
}

fn valid_component(value: &str) -> bool {
    let mut bytes = value.bytes();
    let Some(first) = bytes.next() else {
        return false;
    };
    if !first.is_ascii_lowercase() && !first.is_ascii_digit() {
        return false;
    }
    bytes.all(|byte| {
        byte.is_ascii_lowercase() || byte.is_ascii_digit() || matches!(byte, b'_' | b'-')
    })
}

fn valid_tag(value: &str) -> bool {
    let mut bytes = value.bytes();
    let Some(first) = bytes.next() else {
        return false;
    };
    if !first.is_ascii_alphanumeric() {
        return false;
    }
    bytes.all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'.' | b'_' | b'-'))
}

fn validate_tag_format(format: &str) -> bool {
    let mut has_component = false;
    let mut has_sequence = false;
    let mut index = 0;
    while index < format.len() {
        let rest = &format[index..];
        if rest.starts_with("{{") || rest.starts_with("}}") {
            index += 2;
            continue;
        }
        let Some(character) = rest.chars().next() else {
            return false;
        };
        if character == '{' {
            let Some(end) = rest[1..].find('}') else {
                return false;
            };
            let field = &rest[1..1 + end];
            match field {
                "component" => has_component = true,
                "version" => {}
                "sequence" => has_sequence = true,
                _ => return false,
            }
            index += 1 + end + 1;
        } else if character == '}' {
            return false;
        } else {
            index += character.len_utf8();
        }
    }
    has_component && has_sequence
}

fn expand_release_tag(format: &str, component: &str, version: &str) -> Option<String> {
    let mut expanded = String::new();
    let mut index = 0;
    while index < format.len() {
        let rest = &format[index..];
        if rest.starts_with("{{") {
            expanded.push('{');
            index += 2;
            continue;
        }
        if rest.starts_with("}}") {
            expanded.push('}');
            index += 2;
            continue;
        }
        let character = rest.chars().next()?;
        if character == '{' {
            let end = rest[1..].find('}')?;
            let field = &rest[1..1 + end];
            match field {
                "component" => expanded.push_str(component),
                "version" => expanded.push_str(version),
                "sequence" => expanded.push_str(version.strip_prefix("v0.0.").unwrap_or(version)),
                _ => return None,
            }
            index += 1 + end + 1;
        } else if character == '}' {
            return None;
        } else {
            expanded.push(character);
            index += character.len_utf8();
        }
    }
    Some(expanded)
}

fn validate_manifest(manifest: &Value) -> Result<(), String> {
    let Some(object) = manifest.as_object() else {
        return Err("release manifest is not an object".to_string());
    };
    if object.get("schema_version").and_then(Value::as_u64) != Some(1) {
        return Err("unsupported schema_version".to_string());
    }
    let Some(tag_format) = object.get("tag_format").and_then(Value::as_str) else {
        return Err("missing tag_format".to_string());
    };
    if tag_format.trim().is_empty() || !validate_tag_format(tag_format) {
        return Err("invalid tag_format".to_string());
    }
    let cpu_targets = object
        .get("cpu_targets")
        .and_then(Value::as_object)
        .filter(|targets| !targets.is_empty());
    if cpu_targets.is_none() {
        return Err("missing cpu_targets".to_string());
    }
    let components = object
        .get("components")
        .and_then(Value::as_array)
        .filter(|components| !components.is_empty());
    if components.is_none() {
        return Err("missing components".to_string());
    }
    Ok(())
}

fn fetch_manifest<F>(repo_base: &str, fetch: &mut F) -> Result<Value, String>
where
    F: FnMut(&str, &str) -> Result<Response, String>,
{
    let response = fetch(
        &format!("{repo_base}/contents/{RELEASE_MANIFEST_PATH}"),
        "application/vnd.github.raw",
    )?;
    if response.status != 200 {
        return Err(format!("GitHub returned {}", response.status));
    }
    let manifest: Value =
        serde_json::from_slice(&response.body).map_err(|error| error.to_string())?;
    validate_manifest(&manifest)?;
    Ok(manifest)
}

fn manifest_component<'a>(manifest: &'a Value, id: &str) -> Option<&'a Value> {
    let components = manifest.get("components")?.as_array()?;
    for component in components {
        let object = component.as_object()?;
        if object.get("id").and_then(Value::as_str) != Some(id) {
            continue;
        }
        if object.get("release").and_then(Value::as_bool) != Some(true) {
            continue;
        }
        let version = object.get("version").and_then(Value::as_str)?;
        parse_release_version(version)?;
        return Some(component);
    }
    None
}

fn expected_release_asset_groups(
    component: &Value,
    cpu_targets: &Map<String, Value>,
) -> Vec<HashSet<String>> {
    let id = component
        .get("id")
        .and_then(Value::as_str)
        .unwrap_or_default();
    let mut artifacts = Vec::new();
    if let Some(values) = component.get("artifacts").and_then(Value::as_array) {
        for value in values {
            if let Some(artifact) = value.as_str() {
                if !artifact.is_empty() {
                    artifacts.push(artifact.to_string());
                }
            }
        }
    }
    if artifacts.is_empty() {
        if let Some(artifact) = component.get("artifact").and_then(Value::as_str) {
            if !artifact.is_empty() {
                artifacts.push(artifact.to_string());
            }
        }
    }
    let runtime_assets = component.get("runtime_assets").and_then(Value::as_array);
    let has_plasmoid_bundle = matches!(
        component.get("plasmoid_bundle"),
        Some(value) if !value.is_null()
    );

    let mut groups = Vec::with_capacity(cpu_targets.len());
    for cpu in cpu_targets.keys() {
        let mut expected = HashSet::new();
        for artifact in &artifacts {
            let name = artifact.rsplit('/').next().unwrap_or_default();
            if !name.is_empty() {
                expected.insert(format!("{id}-{cpu}-{name}"));
            }
        }
        if let Some(assets) = runtime_assets {
            for asset in assets {
                let Some(object) = asset.as_object() else {
                    continue;
                };
                let archive = object
                    .get("archive")
                    .and_then(Value::as_bool)
                    .unwrap_or(false);
                let source = object
                    .get("source")
                    .and_then(Value::as_str)
                    .unwrap_or_default();
                let install = object
                    .get("install")
                    .and_then(Value::as_str)
                    .unwrap_or_default();
                let suffix = if archive {
                    source.rsplit('/').next().unwrap_or_default().to_string()
                } else {
                    install.replace('/', "-")
                };
                if !suffix.is_empty() {
                    expected.insert(format!("{id}-{cpu}-runtime-{suffix}"));
                }
            }
        }
        if has_plasmoid_bundle {
            expected.insert(format!("{id}-{cpu}-runtime-plasmoids.zip"));
        }
        if !expected.is_empty() {
            groups.push(expected);
        }
    }
    groups
}

fn release_published(release: &Value, tag: &str, component: &Value, manifest: &Value) -> bool {
    let Some(object) = release.as_object() else {
        return false;
    };
    if object.get("tag_name").and_then(Value::as_str) != Some(tag) {
        return false;
    }
    if object
        .get("draft")
        .and_then(Value::as_bool)
        .unwrap_or(false)
    {
        return false;
    }
    let Some(manifest_object) = manifest.as_object() else {
        return false;
    };
    let Some(cpu_targets) = manifest_object
        .get("cpu_targets")
        .and_then(Value::as_object)
    else {
        return false;
    };
    let groups = expected_release_asset_groups(component, cpu_targets);
    if groups.is_empty() {
        return false;
    }
    let Some(assets) = object.get("assets").and_then(Value::as_array) else {
        return false;
    };
    let mut uploaded = HashSet::new();
    for asset in assets {
        let Some(asset) = asset.as_object() else {
            continue;
        };
        let Some(name) = asset.get("name").and_then(Value::as_str) else {
            continue;
        };
        if name.is_empty() {
            continue;
        }
        let state = match asset.get("state") {
            None | Some(Value::Null) => "uploaded",
            Some(Value::String(value)) if value.is_empty() => "uploaded",
            Some(Value::String(value)) => value.as_str(),
            _ => return false,
        };
        if state == "uploaded" {
            uploaded.insert(name.to_string());
        }
    }
    groups
        .iter()
        .any(|group| group.iter().all(|name| uploaded.contains(name)))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn valid_build() -> Build {
        Build {
            component: "demo-app".to_string(),
            version: "v0.0.1".to_string(),
            commit: "a".repeat(40),
            branch: "main".to_string(),
            channel: "release".to_string(),
        }
    }

    fn client() -> Client {
        Client {
            api_root: "https://api.github.test".to_string(),
            github_repo: "actions-bot-builder/dotfiles".to_string(),
            verify_timeout: Duration::from_secs(1),
            retry_delay: Duration::ZERO,
        }
    }

    fn manifest(version: &str) -> Value {
        json!({
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}, "intel11": {}},
            "components": [{
                "id": "demo-app",
                "release": true,
                "version": version,
                "artifact": "{app}/demo-app",
                "runtime_assets": [{
                    "source": "scripts/helper.js",
                    "install": "demo-app/helper.js"
                }]
            }]
        })
    }

    fn release(tag: &str) -> Value {
        json!({
            "tag_name": tag,
            "draft": false,
            "assets": [
                {"name": "demo-app-native-demo-app", "state": "uploaded"},
                {"name": "demo-app-native-runtime-demo-app-helper.js", "state": "uploaded"}
            ]
        })
    }

    fn check_with_responses(
        build: &Build,
        manifest_version: &str,
        release_status: u16,
        release_body: Value,
    ) -> CheckResult {
        let tag = format!(
            "demo-app-v0.0.{}",
            manifest_version.trim_start_matches("v0.0.")
        );
        client().check(build, |url, _| {
            if url.ends_with("/contents/release-components.json") {
                return Ok(Response {
                    status: 200,
                    body: serde_json::to_vec(&manifest(manifest_version)).unwrap(),
                });
            }
            if url.ends_with(&format!("/releases/tags/{tag}")) {
                return Ok(Response {
                    status: release_status,
                    body: serde_json::to_vec(&release_body).unwrap(),
                });
            }
            Ok(Response {
                status: 404,
                body: b"{}".to_vec(),
            })
        })
    }

    #[test]
    fn skips_dirty_non_main_development_and_unstamped_builds() {
        let mut dirty = valid_build();
        dirty.commit.push_str("-dirty");
        assert_eq!(eligible(&dirty).unwrap_err(), "dirty checkout");

        let mut branch = valid_build();
        branch.branch = "feature/example".to_string();
        assert_eq!(eligible(&branch).unwrap_err(), "branch feature/example");

        let mut development = valid_build();
        development.channel = "development".to_string();
        assert_eq!(
            eligible(&development).unwrap_err(),
            "build channel development"
        );

        let mut unstamped = valid_build();
        unstamped.version.clear();
        assert!(eligible(&unstamped).is_err());
        unstamped = valid_build();
        unstamped.component.clear();
        assert!(eligible(&unstamped).is_err());

        assert!(eligible(&valid_build()).is_ok());
    }

    #[test]
    fn skipped_builds_never_touch_the_network() {
        let mut build = valid_build();
        build.channel = "development".to_string();
        let result = client().check(&build, |_, _| panic!("network must not be called"));
        assert!(!result.checked);
        assert!(!result.update_available);
        assert_eq!(result.notice, "build channel development");
    }

    #[test]
    fn current_release_does_not_need_a_release_lookup() {
        let mut calls = 0;
        let result = client().check(&valid_build(), |url, _| {
            calls += 1;
            assert!(url.ends_with("/contents/release-components.json"));
            Ok(Response {
                status: 200,
                body: serde_json::to_vec(&manifest("v0.0.1")).unwrap(),
            })
        });
        assert!(!result.update_available);
        assert!(result.checked);
        assert_eq!(calls, 1);
        assert_eq!(result.notice, "demo-app v0.0.1 is current (latest v0.0.1)");
    }

    #[test]
    fn published_release_requires_uploaded_assets_for_one_cpu_target() {
        let result =
            check_with_responses(&valid_build(), "v0.0.2", 200, release("demo-app-v0.0.2"));
        assert!(result.update_available, "{}", result.notice);
        assert_eq!(result.remote_version, "v0.0.2");
        assert_eq!(result.release_tag, "demo-app-v0.0.2");
        assert!(result.notice.contains("is available"));
    }

    #[test]
    fn unpublished_or_incomplete_release_does_not_report_an_update() {
        let missing = check_with_responses(&valid_build(), "v0.0.2", 404, json!({}));
        assert!(!missing.update_available);
        assert!(missing.notice.contains("not published"));

        let incomplete = check_with_responses(
            &valid_build(),
            "v0.0.2",
            200,
            json!({
                "tag_name": "demo-app-v0.0.2",
                "draft": false,
                "assets": [{"name": "demo-app-native-demo-app", "state": "uploaded"}]
            }),
        );
        assert!(!incomplete.update_available);
        assert!(incomplete.notice.contains("not published with its assets"));

        let draft = check_with_responses(
            &valid_build(),
            "v0.0.2",
            200,
            json!({
                "tag_name": "demo-app-v0.0.2",
                "draft": true,
                "assets": release("demo-app-v0.0.2")["assets"]
            }),
        );
        assert!(!draft.update_available);
    }

    #[test]
    fn manifest_and_transport_failures_fail_open() {
        let transport = client().check(&valid_build(), |_, _| Err("offline".to_string()));
        assert!(!transport.update_available);
        assert_eq!(
            transport.notice,
            "origin unreachable; continuing unverified"
        );

        let invalid = client().check(&valid_build(), |_, _| {
            Ok(Response {
                status: 200,
                body: b"not json".to_vec(),
            })
        });
        assert!(!invalid.update_available);
        assert_eq!(invalid.notice, "origin unreachable; continuing unverified");

        let malformed = client().check(&valid_build(), |_, _| {
            Ok(Response {
                status: 200,
                body: serde_json::to_vec(&json!({"schema_version": 2})).unwrap(),
            })
        });
        assert!(!malformed.update_available);
        assert_eq!(
            malformed.notice,
            "origin unreachable; continuing unverified"
        );
    }

    #[test]
    fn startup_notifies_and_opens_installer_only_on_update_action() {
        let mut notified = Vec::new();
        let mut opened = Vec::new();
        let result = check_at_startup_with(
            StartupOptions {
                app_name: "Demo App".to_string(),
                build: valid_build(),
                client: client(),
            },
            |url, _| {
                if url.ends_with("/contents/release-components.json") {
                    return Ok(Response {
                        status: 200,
                        body: serde_json::to_vec(&manifest("v0.0.2")).unwrap(),
                    });
                }
                Ok(Response {
                    status: 200,
                    body: serde_json::to_vec(&release("demo-app-v0.0.2")).unwrap(),
                })
            },
            |app_name, title, body| {
                notified.push((app_name.to_string(), title.to_string(), body.to_string()));
                Ok(UPDATE_ACTION.to_string())
            },
            |component| {
                opened.push(component.to_string());
                Ok(())
            },
        );
        assert!(result.update_available);
        assert_eq!(notified.len(), 1);
        assert_eq!(notified[0].0, "Demo App");
        assert!(notified[0].1.contains("Update available: Demo App"));
        assert!(notified[0].2.contains("v0.0.2"));
        assert_eq!(opened, vec!["demo-app".to_string()]);
    }

    #[test]
    fn startup_dismissal_does_not_open_installer() {
        let mut opened = Vec::new();
        let result = check_at_startup_with(
            StartupOptions {
                app_name: "Demo App".to_string(),
                build: valid_build(),
                client: client(),
            },
            |url, _| {
                if url.ends_with("/contents/release-components.json") {
                    return Ok(Response {
                        status: 200,
                        body: serde_json::to_vec(&manifest("v0.0.2")).unwrap(),
                    });
                }
                Ok(Response {
                    status: 200,
                    body: serde_json::to_vec(&release("demo-app-v0.0.2")).unwrap(),
                })
            },
            |_, _, _| Ok(String::new()),
            |component| {
                opened.push(component.to_string());
                Ok(())
            },
        );
        assert!(result.update_available);
        assert!(opened.is_empty());
    }

    #[cfg(unix)]
    #[test]
    fn update_notification_uses_critical_urgency_and_returns_selected_action() {
        use std::fs;
        use std::os::unix::fs::PermissionsExt;

        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|duration| duration.as_nanos())
            .unwrap_or(0);
        let directory = std::env::temp_dir().join(format!(
            "rust-common-versioncheck-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir_all(&directory).expect("create test directory");
        let capture = directory.join("args");
        let helper = directory.join("notify-send");
        let script = format!(
            "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"{}\"\nprintf 'Update\\n'\n",
            capture.display()
        );
        fs::write(&helper, script).expect("write mock notify-send");
        fs::set_permissions(&helper, fs::Permissions::from_mode(0o700))
            .expect("make mock executable");

        let selected = send_update_notification_with(
            &helper,
            "Demo App",
            "Update available: Demo App",
            "Demo App v0.0.2 is available",
        )
        .expect("send update notification");
        assert_eq!(selected, "Update");
        let arguments = fs::read_to_string(&capture).expect("read captured arguments");
        assert_eq!(
            arguments,
            "--urgency=critical\n--app-name=Demo App\n--icon=system-software-update\n--action=Update=Update\n--wait\nUpdate available: Demo App\nDemo App v0.0.2 is available\n"
        );
        let _ = fs::remove_dir_all(directory);
    }
}
