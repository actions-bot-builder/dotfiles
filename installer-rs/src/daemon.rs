use crate::config::{
    CONFIG_DIRECTORY, DEFAULT_REPO, PRIVATE_REPO_VARIABLE, SYNC_REPO_VARIABLE, config_path,
    installed_state_path, load_config, load_config_login_update_check, xdg_config_home,
};
use crate::desktop::sync_desktop_entries_report;
use crate::github::GitHubClient;
use crate::health::{
    FileStatDigest, InstalledAppsInspection, inspect_installed_app, inspect_installed_apps_cached,
    prepare_app_repair,
};
use crate::installer::{ReleaseBackend, format_queue_summary, run_install_queue};
use crate::ipc::{IpcEndpoints, SingleInstance};
use crate::logging::InstallerLog;
use crate::manifest::{
    DevBuildInfo, InstalledEntry, ReleaseAssetDigestSet, app_status,
    component_has_plasmoid_bundle, component_index, decode_active_release_run_ids,
    decode_github_manifest_response, decode_github_release_asset_digests,
    decode_github_release_versions, decode_latest_release_run, detect_cpu_target,
    github_head_commit_url_with_base, github_manifest_url_with_base,
    github_next_page_url_with_base,
    github_release_workflow_runs_url_with_base, github_releases_url_with_base,
    installable_components, load_manifest,
    read_development_builds, read_installed_state,
    release_component_for_cpu, release_run_failure_message, write_manifest_cache,
};
use crate::notify::{
    autostart_is_managed, default_login_update_check_command, login_update_autostart_contents,
    login_update_autostart_path, remove_login_update_autostart,
    spawn_plasmashell_restart_notification, write_login_update_autostart,
    PlasmashellRestartNotification,
};
use crate::plasmoids::{
    inspect_plasmoids, plasmoid_source_roots, quarantine_plasmoid_conflicts, setup_plasmoids,
};
use crate::self_update::{
    DEFAULT_ASSET_NAME, DEFAULT_GITHUB_API_ROOT, SdkRelease, SelfUpdateRelease, UpdateOutcome,
    apply_systemd_reconcile, check_for_self_update_with_api_root,
    decode_latest_sdk_release_with_base, decode_revision_response, github_api_base_https_only,
    install_sdk_release, installed_payload_issue, installed_sdk_version, is_cargo_target_binary,
    perform_self_update_with_api_root, quarantine_sdk_shadowing, reconcile_payload_assets, reexec_self,
    required_sdk_version_for_roots, resolve_sdk_release, resolve_self_binary_path,
    sdk_health_issue_for_requirement, sdk_health_issue_is_repairable, sdk_runtime_present,
    sdk_version_is_older, sdk_version_meets_requirement,
};
use crate::systemd::{
    reconcile_user_services, repair_failed_user_services, restart_services_for_installs,
};
use crate::themes::{
    ThemesRelease, decode_latest_themes_release_with_base, install_themes_release, setup_themes,
    themes_bundle_needs_update, themes_source_roots,
};
use crate::{BUILD_REVISION, BUILD_VERSION, parse_semver, parse_v00_sequence, trim_process_heap};
use serde_json::{Value, json};
use std::collections::{BTreeMap, BTreeSet, HashSet, VecDeque};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};

pub const POLL_INTERVAL_SECS: u64 = 3600;
pub const ACTIVE_RELEASE_POLL_INTERVAL_SECS: u64 = 300;
pub const SELF_UPDATE_INTERVAL_SECS: u64 = 3600;
pub const LOCAL_HEAL_INTERVAL_SECS: u64 = 3600;
pub const FAILED_RETRY_COOLDOWN_SECS: u64 = 1800;

static STOP_REQUESTED: AtomicBool = AtomicBool::new(false);
static USER_STOP_REQUESTED: AtomicBool = AtomicBool::new(false);

extern "C" fn handle_stop_signal(_sig: libc::c_int) {
    USER_STOP_REQUESTED.store(true, Ordering::SeqCst);
    STOP_REQUESTED.store(true, Ordering::SeqCst);
}

fn install_signal_handlers() {
    STOP_REQUESTED.store(false, Ordering::SeqCst);
    USER_STOP_REQUESTED.store(false, Ordering::SeqCst);
    unsafe {
        libc::signal(libc::SIGTERM, handle_stop_signal as *const () as libc::sighandler_t);
        libc::signal(libc::SIGINT, handle_stop_signal as *const () as libc::sighandler_t);
    }
}

#[derive(Debug, Clone)]
pub struct DaemonOptions {
    pub apps_root: PathBuf,
    pub data_home: PathBuf,
    pub install_dir: PathBuf,
    pub repo: String,
    pub github_api_base: String,
    pub manifest_path: Option<PathBuf>,
    pub release_script: Option<PathBuf>,
    pub skip_release_check: bool,
    pub isolated_data_home: bool,
    pub restart_args: Vec<String>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
enum WorkerCommand {
    SyncAll,
    SyncOutdated,
    SyncApp(String),
    ReinstallAll,
    Refresh,
    SelfUpdate { force: bool },
    Shutdown,
}

impl WorkerCommand {
    fn same_kind(&self, other: &Self) -> bool {
        match (self, other) {
            (Self::SyncAll, Self::SyncAll)
            | (Self::SyncOutdated, Self::SyncOutdated)
            | (Self::ReinstallAll, Self::ReinstallAll)
            | (Self::Refresh, Self::Refresh)
            | (Self::SelfUpdate { .. }, Self::SelfUpdate { .. })
            | (Self::Shutdown, Self::Shutdown) => true,
            (Self::SyncApp(left), Self::SyncApp(right)) => left == right,
            _ => false,
        }
    }

    fn absorb(&mut self, newer: Self) {
        if let (Self::SelfUpdate { force }, Self::SelfUpdate { force: newer_force }) = (self, newer) {
            *force |= newer_force;
        }
    }
}

/// Queue for daemon worker commands. Only one pending command of each kind is
/// kept; once a command is dequeued it is considered running and no longer
/// blocks a later command of the same kind.
struct WorkerCommandQueue {
    pending: Mutex<VecDeque<WorkerCommand>>,
    ready: Condvar,
}

impl WorkerCommandQueue {
    fn new() -> Self {
        Self {
            pending: Mutex::new(VecDeque::new()),
            ready: Condvar::new(),
        }
    }

    /// Returns true when the command was enqueued, false when it was merged
    /// into an existing pending command of the same kind.
    fn enqueue(&self, command: WorkerCommand) -> bool {
        let mut pending = self.pending.lock().unwrap_or_else(|e| e.into_inner());
        if let Some(existing) = pending.iter_mut().find(|queued| queued.same_kind(&command)) {
            existing.absorb(command);
            return false;
        }
        pending.push_back(command);
        self.ready.notify_one();
        true
    }

    fn recv_timeout(&self, timeout: Duration) -> Option<WorkerCommand> {
        let mut pending = self.pending.lock().unwrap_or_else(|e| e.into_inner());
        if let Some(command) = pending.pop_front() {
            return Some(command);
        }
        let (mut pending, _) = self
            .ready
            .wait_timeout(pending, timeout)
            .unwrap_or_else(|e| e.into_inner());
        pending.pop_front()
    }
}

#[derive(Debug, Clone)]
struct DaemonStatus {
    cpu: String,
    installed_count: usize,
    available_count: usize,
    last_head: String,
    last_status: String,
    last_error: String,
    failed_backoff: Vec<String>,
    busy: bool,
    current_task: String,
    installable_ids: HashSet<String>,
    manifest: Value,
    available_versions: BTreeMap<String, BTreeMap<String, String>>,
    latest_self_update: Option<SelfUpdateRelease>,
}

struct DaemonState {
    manifest: Value,
    manifest_path: PathBuf,
    manifest_explicit: bool,
    release_script: PathBuf,
    selected_cpu: String,
    installed: BTreeMap<String, InstalledEntry>,
    available_versions: BTreeMap<String, BTreeMap<String, String>>,
    active_release_run_ids: Vec<u64>,
    last_head_sha: String,
    last_status: String,
    last_error: String,
    failed_backoff: BTreeMap<(String, String), Instant>,
    self_heal_backoff: BTreeMap<String, Instant>,
    asset_digests: BTreeMap<String, ReleaseAssetDigestSet>,
    latest_sdk_release: Option<SdkRelease>,
    latest_themes_release: Option<ThemesRelease>,
    latest_self_update: Option<SelfUpdateRelease>,
    verified_sdk_key: Option<(Option<String>, Option<String>)>,
    sdk_verified_at: Option<Instant>,
    file_digest_cache: BTreeMap<PathBuf, FileStatDigest>,
    sdk_repair_retry_at: Option<Instant>,
    themes_repair_retry_at: Option<Instant>,
    sdk_repair_error: Option<String>,
    last_not_writable_version: String,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum SdkCheckOutcome {
    Unchanged,
    Repaired,
    Failed,
}

fn sdk_release_advanced(previous: Option<&SdkRelease>, next: &SdkRelease) -> bool {
    previous.is_none_or(|prev| next.version > prev.version)
}

fn sdk_repair_retry_delay(err: &str, has_active_release_runs: bool) -> Duration {
    let awaiting_publish = err.contains("does not satisfy required")
        || err.contains("no published CommonUI SDK release is available");
    if has_active_release_runs && awaiting_publish {
        Duration::from_secs(ACTIVE_RELEASE_POLL_INTERVAL_SECS)
    } else {
        Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS)
    }
}

fn has_any_available_version(versions: &BTreeMap<String, BTreeMap<String, String>>) -> bool {
    versions.values().any(|m| !m.is_empty())
}

fn sync_status(
    state: &DaemonState,
    shared: &Arc<Mutex<DaemonStatus>>,
    busy: bool,
    current_task: &str,
) {
    let installable_ids = installable_components(&state.manifest)
        .into_iter()
        .filter_map(|c| c.get("id").and_then(Value::as_str).map(str::to_owned))
        .collect();
    let mut guard = shared.lock().unwrap_or_else(|e| e.into_inner());
    guard.cpu = state.selected_cpu.clone();
    guard.installed_count = state.installed.len();
    guard.available_count = state
        .available_versions
        .values()
        .filter(|m| m.contains_key(&state.selected_cpu))
        .count();
    guard.last_head = state.last_head_sha.clone();
    guard.last_status = state.last_status.clone();
    guard.last_error = state.last_error.clone();
    guard.failed_backoff = state
        .failed_backoff
        .keys()
        .map(|(id, ver)| format!("{id}@{ver}"))
        .collect();
    guard.busy = busy;
    guard.current_task = current_task.to_owned();
    guard.installable_ids = installable_ids;
    guard.manifest = state.manifest.clone();
    guard.available_versions = state.available_versions.clone();
    guard.latest_self_update = state.latest_self_update.clone();
}

pub fn build_updates_report(
    manifest: &Value,
    installed: &BTreeMap<String, InstalledEntry>,
    dev_builds: &BTreeMap<String, DevBuildInfo>,
    available_versions: &BTreeMap<String, BTreeMap<String, String>>,
    selected_cpu: &str,
    repo: &str,
    self_update: Option<&SelfUpdateRelease>,
) -> Value {
    let mut updates = Vec::new();
    let mut not_installed = Vec::new();
    let mut pending = Vec::new();
    let mut dev_list = Vec::new();
    let mut up_to_date_count = 0usize;

    for comp in installable_components(manifest) {
        let Some(id) = comp.get("id").and_then(Value::as_str) else {
            continue;
        };
        let avail = available_versions.get(id).and_then(|m| m.get(selected_cpu));
        if let Some(dev) = dev_builds.get(id) {
            dev_list.push(json!({
                "id": id,
                "branch": dev.branch,
                "dirty": dev.dirty,
                "available": avail,
            }));
            continue;
        }
        if let Some(entry) = installed.get(id) {
            match avail {
                Some(avail_ver) => {
                    let avail_seq = parse_v00_sequence(avail_ver);
                    let inst_seq = parse_v00_sequence(&entry.version);
                    let outdated = entry.repo != repo
                        || match (avail_seq, inst_seq) {
                            (Some(a), Some(b)) => a > b || (a == b && entry.cpu != selected_cpu),
                            _ => entry.version != *avail_ver || entry.cpu != selected_cpu,
                        };
                    if outdated {
                        updates.push(json!({
                            "id": id,
                            "installed": entry.version,
                            "available": avail_ver,
                            "installed_cpu": entry.cpu,
                            "cpu": selected_cpu,
                            "repo": entry.repo,
                        }));
                    } else {
                        up_to_date_count += 1;
                    }
                }
                None => {
                    up_to_date_count += 1;
                }
            }
        } else if let Some(avail_ver) = avail {
            not_installed.push(json!({
                "id": id,
                "available": avail_ver,
            }));
        } else if let Some(declared) = comp.get("version").and_then(Value::as_str) {
            pending.push(json!({
                "id": id,
                "declared": declared,
            }));
        }
    }

    let self_update_json = match self_update {
        Some(rel) if parse_semver(&rel.version_str) > parse_semver(BUILD_VERSION) => json!({
            "update_available": true,
            "current_version": BUILD_VERSION,
            "available_version": rel.version_str,
            "tag": rel.tag_name,
        }),
        _ => json!({
            "update_available": false,
            "current_version": BUILD_VERSION,
        }),
    };

    json!({
        "ok": true,
        "cpu": selected_cpu,
        "repo": repo,
        "self_update": self_update_json,
        "updates": updates,
        "up_to_date_count": up_to_date_count,
        "not_installed": not_installed,
        "pending": pending,
        "dev_builds": dev_list,
    })
}

pub fn fetch_updates_report(
    client: &GitHubClient,
    repo: &str,
    data_home: &Path,
    install_dir: &Path,
) -> Result<Value, String> {
    fetch_updates_report_with_api_base(
        client,
        repo,
        data_home,
        install_dir,
        DEFAULT_GITHUB_API_ROOT,
    )
}

pub fn fetch_updates_report_with_api_base(
    client: &GitHubClient,
    repo: &str,
    data_home: &Path,
    install_dir: &Path,
    api_base: &str,
) -> Result<Value, String> {
    let manifest_url = github_manifest_url_with_base(repo, api_base)?;
    let (manifest_payload, _) = client.get_json(&manifest_url)?;
    let manifest = decode_github_manifest_response(&manifest_payload)?;
    let selected_cpu = manifest
        .get("cpu_targets")
        .and_then(Value::as_object)
        .map(|targets| detect_cpu_target(targets, None, None))
        .unwrap_or_default();
    if selected_cpu.is_empty() {
        return Err("could not determine a supported CPU target".to_owned());
    }
    let pages_bytes = fetch_all_release_pages(client, repo, api_base)?;
    let available_versions = decode_github_release_versions(&pages_bytes, &manifest)?;
    drop(pages_bytes);
    let self_update = check_for_self_update_with_api_root(
        client,
        repo,
        api_base,
        false,
        DEFAULT_ASSET_NAME,
        BUILD_VERSION,
        false,
    )
    .ok()
    .flatten();
    let installed = read_installed_state(&installed_state_path(data_home))?;
    let dev_builds = read_development_builds(install_dir);
    let report = build_updates_report(
        &manifest,
        &installed,
        &dev_builds,
        &available_versions,
        &selected_cpu,
        repo,
        self_update.as_ref(),
    );
    trim_process_heap();
    Ok(report)
}

pub struct OutdatedInstalledQuery<'a> {
    pub manifest: &'a Value,
    pub installed: &'a BTreeMap<String, InstalledEntry>,
    pub dev_builds: &'a BTreeMap<String, DevBuildInfo>,
    pub available_versions: &'a BTreeMap<String, BTreeMap<String, String>>,
    pub selected_cpu: &'a str,
    pub repo: &'a str,
    pub failed_backoff: &'a BTreeMap<(String, String), Instant>,
    pub now: Instant,
}

pub fn outdated_installed_ids(query: OutdatedInstalledQuery<'_>) -> Vec<String> {
    let OutdatedInstalledQuery {
        manifest,
        installed,
        dev_builds,
        available_versions,
        selected_cpu,
        repo,
        failed_backoff,
        now,
    } = query;
    if available_versions.is_empty() || selected_cpu.is_empty() {
        return Vec::new();
    }
    let mut ids = Vec::new();
    for comp in installable_components(manifest) {
        let Some(id) = comp.get("id").and_then(Value::as_str) else { continue };
        let Some(avail_ver) = available_versions.get(id).and_then(|m| m.get(selected_cpu)) else {
            continue;
        };
        if dev_builds.contains_key(id) {
            continue;
        }
        let Some(inst) = installed.get(id) else {
            continue;
        };
        if inst.repo != repo {
            continue;
        }
        let Some(avail_seq) = parse_v00_sequence(avail_ver) else {
            continue;
        };
        let Some(inst_seq) = parse_v00_sequence(&inst.version) else {
            continue;
        };
        if avail_seq < inst_seq || (avail_seq == inst_seq && inst.cpu == selected_cpu) {
            continue;
        }
        if let Some(&retry_at) = failed_backoff.get(&(id.to_owned(), avail_ver.clone()))
            && now < retry_at
        {
            continue;
        }
        ids.push(id.to_owned());
    }
    ids
}

pub fn sync_all_ids(
    manifest: &Value,
    installed: &BTreeMap<String, InstalledEntry>,
    dev_builds: &BTreeMap<String, DevBuildInfo>,
    available_versions: &BTreeMap<String, BTreeMap<String, String>>,
    selected_cpu: &str,
    repo: &str,
) -> Vec<String> {
    if available_versions.is_empty() || selected_cpu.is_empty() {
        return Vec::new();
    }
    let mut ids = Vec::new();
    for comp in installable_components(manifest) {
        let Some(id) = comp.get("id").and_then(Value::as_str) else { continue };
        if !available_versions.get(id).is_some_and(|m| m.contains_key(selected_cpu)) {
            continue;
        }
        if dev_builds.contains_key(id) {
            continue;
        }
        let rel_comp = release_component_for_cpu(&comp, selected_cpu, available_versions);
        if app_status(&rel_comp, installed.get(id), selected_cpu, repo, None) != "Up to date" {
            ids.push(id.to_owned());
        }
    }
    ids
}

fn fetch_all_release_pages(
    client: &GitHubClient,
    repo: &str,
    api_base: &str,
) -> Result<Vec<u8>, String> {
    let mut url = github_releases_url_with_base(repo, api_base, 1)?;
    let mut visited = HashSet::new();
    visited.insert(url.clone());
    let mut all = Vec::new();
    for _ in 0..100 {
        let (body, link) = client.get_json(&url)?;
        let val: Value = serde_json::from_slice(&body)
            .map_err(|_| "GitHub returned an invalid published release page".to_owned())?;
        let arr = val.as_array().ok_or_else(|| "GitHub returned an invalid published release page".to_owned())?;
        for item in arr {
            if !item.is_object() {
                return Err("GitHub returned an invalid published release page".to_owned());
            }
            all.push(item.clone());
        }
        let Some(next) = github_next_page_url_with_base(&link, Some(repo), api_base)? else { break };
        if !visited.insert(next.clone()) {
            return Err("GitHub returned a repeated release page".to_owned());
        }
        url = next;
    }
    serde_json::to_vec(&Value::Array(all)).map_err(|e| e.to_string())
}

fn config_home_for(opts: &DaemonOptions) -> PathBuf {
    if opts.isolated_data_home {
        opts.data_home.join("isolated-config-home")
    } else {
        xdg_config_home().unwrap_or_else(|_| opts.data_home.join("config"))
    }
}

fn refresh_desktop(opts: &DaemonOptions, state: &DaemonState, launcher_exe: &Path, log: &InstallerLog) {
    match sync_desktop_entries_report(
        &state.manifest,
        &opts.apps_root,
        &opts.data_home,
        &opts.install_dir,
        &state.installed,
        launcher_exe,
    ) {
        Ok(report) if report.changed > 0 => {
            log.write("INFO", &format!("Refreshed {} desktop entries", report.changed));
        }
        Ok(_) => {}
        Err(err) => {
            log.write("WARNING", &format!("Could not refresh desktop entries: {err}"));
        }
    }
}

fn notify_plasmashell_restart(opts: &DaemonOptions, manifest: &Value, log: &InstallerLog) {
    if opts.isolated_data_home {
        return;
    }
    let roots = plasmoid_source_roots(&opts.apps_root, &opts.data_home, Some(manifest));
    let required = required_sdk_version_for_roots(&opts.apps_root, &roots);
    let installed = required.as_ref().and_then(|_| installed_sdk_version());
    if !sdk_version_meets_requirement(installed.as_deref(), required.as_deref()) {
        let detail = match (installed.as_deref(), required.as_deref()) {
            (None, Some(required)) => format!("commonui-sdk >= {required} is not installed"),
            (Some(installed), Some(required)) => {
                format!("commonui-sdk {installed} is older than required {required}")
            }
            _ => "the installed CommonUI SDK version could not be verified".to_owned(),
        };
        log.write(
            "INFO",
            &format!("Deferred Plasma Shell restart notification: {detail}"),
        );
        return;
    }
    match spawn_plasmashell_restart_notification() {
        Ok(PlasmashellRestartNotification::Sent) => {
            log.write("INFO", "Sent notification requesting Plasma Shell restart");
        }
        Ok(PlasmashellRestartNotification::AlreadyPending) => {
            log.write(
                "INFO",
                "Plasma Shell restart notification is already pending for this service session",
            );
        }
        Err(err) => {
            log.write(
                "WARNING",
                &format!("Plasma Shell restart required, but could not send notification: {err}"),
            );
        }
    }
}

fn should_restart_plasmashell(widget_updated: bool, sdk_repaired: bool) -> bool {
    widget_updated || sdk_repaired
}

fn heal_plasmoids(
    opts: &DaemonOptions,
    manifest: &Value,
    log: &InstallerLog,
    force: bool,
    sdk_repaired: bool,
) -> String {
    let cfg_home = config_home_for(opts);
    let private_repo = load_config(&config_path(&opts.data_home))
        .ok()
        .and_then(|m| m.get(PRIVATE_REPO_VARIABLE).cloned())
        .unwrap_or_default();
    let mut replace_roots = crate::config::private_checkout_roots(&private_repo);
    if force {
        if let Ok(status) = inspect_plasmoids(&opts.apps_root, &opts.data_home, &cfg_home, &replace_roots, Some(manifest)) {
            for root in status.foreign_package_roots {
                if !replace_roots.contains(&root) {
                    replace_roots.push(root);
                }
            }
        }
    } else {
        match inspect_plasmoids(&opts.apps_root, &opts.data_home, &cfg_home, &replace_roots, Some(manifest)) {
            Ok(status) if status.healthy && !sdk_repaired => {
                return "Plasma widgets are up to date.".to_owned();
            }
            Ok(status) => {
                log.write("INFO", &format!("Self-healing Plasma widgets: {}", status.summary));
                for root in status.foreign_package_roots {
                    if !replace_roots.contains(&root) {
                        replace_roots.push(root);
                    }
                }
            }
            Err(err) => {
                log.write("WARNING", &format!("Could not inspect Plasma widgets: {err}"));
                return format!("Plasma widgets failed: {err}");
            }
        }
    }
    let setup_once = |roots: &[PathBuf]| {
        setup_plasmoids(
            &opts.apps_root,
            &opts.data_home,
            &cfg_home,
            false,
            roots,
            Some(manifest),
        )
    };
    match setup_once(&replace_roots) {
        Ok(mut res) => {
            let mut should_restart = should_restart_plasmashell(res.updated, sdk_repaired);
            if res.migration_needs_plasmashell_stop && !opts.isolated_data_home {
                should_restart = true;
                log.write(
                    "INFO",
                    "Plasma Shell restart required to finish migrating applet IDs",
                );
            }
            match inspect_plasmoids(&opts.apps_root, &opts.data_home, &cfg_home, &replace_roots, Some(manifest)) {
                Ok(post) if !post.conflicts.is_empty() => {
                    let moved = quarantine_plasmoid_conflicts(&opts.data_home, &post.conflicts);
                    if !moved.is_empty() {
                        for note in &moved {
                            log.write("WARNING", &format!("Plasma widget self-heal: {note}"));
                        }
                        match setup_once(&replace_roots) {
                            Ok(again) => {
                                res = again;
                                should_restart = true;
                            }
                            Err(err) => {
                                log.write("WARNING", &format!("Plasma widget setup retry failed: {err}"));
                            }
                        }
                    }
                }
                Ok(_) => {}
                Err(err) => {
                    log.write("WARNING", &format!("Could not verify Plasma widgets after setup: {err}"));
                }
            }
            log.write("INFO", &res.message);
            if should_restart {
                notify_plasmashell_restart(opts, manifest, log);
            }
            res.message
        }
        Err(err) => {
            if sdk_repaired {
                notify_plasmashell_restart(opts, manifest, log);
            }
            log.write("ERROR", &format!("Plasma widget setup failed: {err}"));
            format!("Plasma widgets failed: {err}")
        }
    }
}

fn heal_login_update_autostart(opts: &DaemonOptions, log: &InstallerLog) -> Option<String> {
    let cfg_file = config_path(&opts.data_home);
    if !cfg_file.is_file() {
        return None;
    }
    let enabled = match load_config_login_update_check(&cfg_file) {
        Ok(value) => value,
        Err(err) => {
            log.write("WARNING", &format!("Could not read login update setting: {err}"));
            return None;
        }
    };
    let autostart = login_update_autostart_path(&config_home_for(opts));
    if !enabled {
        if autostart_is_managed(&autostart) && remove_login_update_autostart(&autostart) {
            return Some("Removed disabled login update autostart entry.".to_owned());
        }
        return None;
    }
    let missing = std::fs::symlink_metadata(&autostart).is_err();
    if !missing && !autostart_is_managed(&autostart) {
        return None;
    }
    let mut command = default_login_update_check_command();
    if opts.repo != DEFAULT_REPO {
        command.push("--repo".to_owned());
        command.push(opts.repo.clone());
    }
    if opts.isolated_data_home {
        command.push("--data-home".to_owned());
        command.push(opts.data_home.to_string_lossy().into_owned());
    }
    if opts.github_api_base != DEFAULT_GITHUB_API_ROOT {
        command.push("--github-api-base".to_owned());
        command.push(opts.github_api_base.clone());
    }
    let desired = match login_update_autostart_contents(&command) {
        Ok(contents) => contents,
        Err(err) => {
            log.write("WARNING", &format!("Could not build login update autostart entry: {err}"));
            return None;
        }
    };
    if std::fs::read_to_string(&autostart).is_ok_and(|current| current == desired) {
        return None;
    }
    match write_login_update_autostart(&autostart, &command) {
        Ok(_) => Some("Repaired login update autostart entry.".to_owned()),
        Err(err) => {
            log.write("WARNING", &format!("Could not repair login update autostart entry: {err}"));
            None
        }
    }
}

fn reconcile_configured_services(opts: &DaemonOptions) -> Result<Option<String>, String> {
    if opts.isolated_data_home {
        return Ok(None);
    }
    let cfg_file = config_path(&opts.data_home);
    if !cfg_file.is_file() {
        return Ok(None);
    }
    let cfg = load_config(&cfg_file)?;
    let message = reconcile_user_services(
        &config_home_for(opts),
        cfg.get(PRIVATE_REPO_VARIABLE).map(String::as_str).unwrap_or(""),
        cfg.get(SYNC_REPO_VARIABLE).map(String::as_str).unwrap_or(""),
        Some(&opts.data_home.join("watchers/userscripts")),
    )?;
    if message == "Service paths are already up to date." {
        Ok(None)
    } else {
        Ok(Some(message))
    }
}

fn ensure_sdk_healthy(
    client: &GitHubClient,
    opts: &DaemonOptions,
    state: &mut DaemonState,
    log: &InstallerLog,
    force_probe: bool,
) -> SdkCheckOutcome {
    if opts.isolated_data_home || BUILD_REVISION.is_empty() {
        return SdkCheckOutcome::Unchanged;
    }
    let source_roots =
        plasmoid_source_roots(&opts.apps_root, &opts.data_home, Some(&state.manifest));
    let required = required_sdk_version_for_roots(&opts.apps_root, &source_roots);
    let installed = installed_sdk_version();
    let sdk_key = (installed.clone(), required.clone());
    let need_probe = force_probe
        || !sdk_runtime_present(None)
        || installed.is_none()
        || state.verified_sdk_key.as_ref() != Some(&sdk_key)
        || state
            .sdk_verified_at
            .is_none_or(|t| t.elapsed() >= Duration::from_secs(LOCAL_HEAL_INTERVAL_SECS));
    let mut issue = if need_probe {
        sdk_health_issue_for_requirement(&opts.apps_root, None, required.as_deref())
    } else {
        None
    };
    if issue.is_none()
        && let Some(latest) = state.latest_sdk_release.as_ref()
        && let Some(installed) = installed.as_ref()
        && sdk_version_is_older(installed, &latest.version_str)
    {
        issue = Some(format!(
            "commonui-sdk {installed} is older than latest available {}",
            latest.version_str
        ));
    }
    let Some(mut issue) = issue else {
        let recovered = state.sdk_repair_error.is_some();
        state.verified_sdk_key = Some(sdk_key);
        state.sdk_verified_at = Some(Instant::now());
        state.sdk_repair_retry_at = None;
        state.sdk_repair_error = None;
        if recovered {
            state.failed_backoff.clear();
            state.self_heal_backoff.clear();
        }
        return if recovered {
            SdkCheckOutcome::Repaired
        } else {
            SdkCheckOutcome::Unchanged
        };
    };
    state.verified_sdk_key = None;
    state.sdk_verified_at = None;
    if state
        .sdk_repair_retry_at
        .is_some_and(|retry_at| Instant::now() < retry_at)
    {
        return SdkCheckOutcome::Failed;
    }
    log.write("WARNING", &format!("CommonUI SDK health issue: {issue}"));
    if issue.contains("earlier QML import paths shadow the installed SDK") {
        match quarantine_sdk_shadowing(&issue, &opts.data_home) {
            Ok(moved) => {
                for note in &moved {
                    log.write(
                        "WARNING",
                        &format!("CommonUI SDK self-heal: moved conflicting QML module {note}"),
                    );
                }
                match sdk_health_issue_for_requirement(
                    &opts.apps_root,
                    None,
                    required.as_deref(),
                ) {
                    None => {
                        log.write("INFO", "Repaired CommonUI SDK QML import shadowing");
                        state.verified_sdk_key = Some(sdk_key);
                        state.sdk_verified_at = Some(Instant::now());
                        state.sdk_repair_retry_at = None;
                        state.sdk_repair_error = None;
                        state.failed_backoff.clear();
                        state.self_heal_backoff.clear();
                        return SdkCheckOutcome::Repaired;
                    }
                    Some(remaining) => issue = remaining,
                }
            }
            Err(err) => {
                let message = format!("could not quarantine conflicting QML modules: {err}");
                state.sdk_repair_retry_at =
                    Some(Instant::now() + Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS));
                state.sdk_repair_error = Some(message);
                return SdkCheckOutcome::Failed;
            }
        }
    }
    if !sdk_health_issue_is_repairable(&issue) {
        state.sdk_repair_retry_at =
            Some(Instant::now() + Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS));
        state.sdk_repair_error = Some(issue);
        return SdkCheckOutcome::Failed;
    }
    let required_for_repair = required.as_deref().unwrap_or("0.0.0");
    let result = resolve_sdk_release(
        client,
        DEFAULT_REPO,
        &opts.github_api_base,
        required_for_repair,
        state.latest_sdk_release.as_ref(),
        false,
    )
    .and_then(|release| {
        log.write(
            "INFO",
            &format!(
                "Installing CommonUI SDK {} (required >= {required_for_repair})",
                release.version_str
            ),
        );
        install_sdk_release(client, &release, &opts.data_home)?;
        if let Some(mut post_issue) =
            sdk_health_issue_for_requirement(&opts.apps_root, None, required.as_deref())
        {
            if post_issue.contains("earlier QML import paths shadow the installed SDK") {
                let moved = quarantine_sdk_shadowing(&post_issue, &opts.data_home)?;
                if !moved.is_empty() {
                    log.write(
                        "WARNING",
                        &format!(
                            "CommonUI SDK self-heal: moved conflicting QML modules: {}",
                            moved.join(", ")
                        ),
                    );
                }
                match sdk_health_issue_for_requirement(
                    &opts.apps_root,
                    None,
                    required.as_deref(),
                ) {
                    None => return Ok(release),
                    Some(remaining) => post_issue = remaining,
                }
            }
            return Err(format!(
                "CommonUI SDK {} was installed but its health check still fails: {post_issue}",
                release.version_str
            ));
        }
        Ok(release)
    });
    match result {
        Ok(release) => {
            log.write(
                "INFO",
                &format!("Installed CommonUI SDK {}", release.version_str),
            );
            state.verified_sdk_key = Some((Some(release.version_str.clone()), required));
            state.sdk_verified_at = Some(Instant::now());
            state.latest_sdk_release = Some(release);
            state.sdk_repair_retry_at = None;
            state.sdk_repair_error = None;
            state.failed_backoff.clear();
            state.self_heal_backoff.clear();
            SdkCheckOutcome::Repaired
        }
        Err(err) => {
            log.write("WARNING", &format!("CommonUI SDK repair failed: {err}"));
            let delay = sdk_repair_retry_delay(&err, !state.active_release_run_ids.is_empty());
            state.sdk_repair_retry_at = Some(Instant::now() + delay);
            state.sdk_repair_error = Some(err);
            SdkCheckOutcome::Failed
        }
    }
}

fn ensure_themes_updated(
    client: &GitHubClient,
    opts: &DaemonOptions,
    state: &mut DaemonState,
    log: &InstallerLog,
) -> bool {
    if opts.isolated_data_home || opts.skip_release_check || opts.repo != DEFAULT_REPO {
        return false;
    }
    let Some(release) = state.latest_themes_release.clone() else {
        return false;
    };
    if !themes_bundle_needs_update(&opts.data_home, &release) {
        return false;
    }
    if state
        .themes_repair_retry_at
        .is_some_and(|retry_at| Instant::now() < retry_at)
    {
        return false;
    }
    log.write(
        "INFO",
        &format!("Installing CommonUI themes bundle {}", release.version_str),
    );
    match install_themes_release(client, &release, &opts.data_home) {
        Ok(()) => {
            log.write(
                "INFO",
                &format!("Installed CommonUI themes bundle {}", release.version_str),
            );
            state.themes_repair_retry_at = None;
            true
        }
        Err(err) => {
            log.write(
                "WARNING",
                &format!("CommonUI themes bundle update failed: {err}"),
            );
            state.themes_repair_retry_at =
                Some(Instant::now() + Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS));
            false
        }
    }
}

fn heal_themes(opts: &DaemonOptions, log: &InstallerLog) -> Option<String> {
    if themes_source_roots(&opts.apps_root, &opts.data_home).is_empty() {
        return None;
    }
    let cfg_home = config_home_for(opts);
    match setup_themes(&opts.apps_root, &opts.data_home, &cfg_home, false, false) {
        Ok(res) if res.updated => {
            log.write("INFO", &res.message);
            Some(res.message)
        }
        Ok(res) if res.message.starts_with("CommonUI themes blocked:") => {
            log.write("WARNING", &res.message);
            Some(res.message)
        }
        Ok(_) => None,
        Err(err) => {
            let message = format!("CommonUI themes setup failed: {err}");
            log.write("WARNING", &message);
            Some(message)
        }
    }
}

fn local_self_heal(
    client: Option<&GitHubClient>,
    opts: &DaemonOptions,
    state: &mut DaemonState,
    mut sdk_repaired: bool,
    launcher_exe: &Path,
    log: &InstallerLog,
) -> String {
    let mut parts: Vec<String> = Vec::new();
    if let Some(message) = heal_login_update_autostart(opts, log) {
        parts.push(message);
    }
    match reconcile_configured_services(opts) {
        Ok(Some(message)) => {
            log.write("INFO", &message);
            parts.push(message);
        }
        Ok(None) => {}
        Err(err) => {
            let message = format!("Service path self-heal failed: {err}");
            log.write("WARNING", &message);
            parts.push(message);
        }
    }
    if !opts.apps_root.join(".git").exists() {
        if let Some(issue) = installed_payload_issue(&opts.apps_root) {
            let message = format!("Installer payload needs repair: {issue}");
            log.write("WARNING", &message);
            parts.push(message);
        } else {
            let cfg_home = config_home_for(opts);
            match reconcile_payload_assets(
                &opts.apps_root,
                &opts.data_home,
                &cfg_home,
                &opts.install_dir,
                opts.isolated_data_home,
                true,
            ) {
                Ok(report) => {
                    if !opts.isolated_data_home
                        && (report.systemd_changed || !report.changed_units.is_empty())
                        && let Err(err) = apply_systemd_reconcile(&report, false, false)
                    {
                        log.write("WARNING", &format!("Could not reconcile systemd units during self-heal: {err}"));
                    }
                }
                Err(err) => {
                    log.write("WARNING", &format!("Could not reconcile payload assets during self-heal: {err}"));
                    parts.push(format!("Payload asset self-heal failed: {err}"));
                }
            }
        }
    }
    refresh_desktop(opts, state, launcher_exe, log);

    let state_path = installed_state_path(&opts.data_home);
    match read_installed_state(&state_path) {
        Ok(installed) => state.installed = installed,
        Err(err) => {
            log.write("WARNING", &format!("Could not read installed app state for self-heal: {err}"));
        }
    }
    let dev_builds: BTreeSet<String> = read_development_builds(&opts.install_dir).keys().cloned().collect();
    let components = component_index(&state.manifest);
    let issues = inspect_installed_apps_cached(
        InstalledAppsInspection {
            manifest: &state.manifest,
            installed: &state.installed,
            dev_builds: &dev_builds,
            cpu: &state.selected_cpu,
            repo: &opts.repo,
            install_dir: &opts.install_dir,
            data_home: &opts.data_home,
            asset_digests: &state.asset_digests,
        },
        Some(&mut state.file_digest_cache),
    );
    let now = Instant::now();
    let mut damaged = Vec::new();
    for issue in issues {
        if state.self_heal_backoff.get(&issue.app_id).is_some_and(|retry_at| now < *retry_at) {
            continue;
        }
        log.write(
            "WARNING",
            &format!("Self-heal detected damaged app {}: {}", issue.app_id, issue.problems.join("; ")),
        );
        let Some(component) = components.get(&issue.app_id) else {
            continue;
        };
        let Some(installed) = state.installed.get(&issue.app_id) else {
            continue;
        };
        match prepare_app_repair(
            component,
            &state.selected_cpu,
            &installed.version,
            &opts.install_dir,
            &opts.data_home,
        ) {
            Ok(moved) => {
                for backup in moved {
                    log.write(
                        "WARNING",
                        &format!(
                            "Quarantined conflicting install path for {} to {}",
                            issue.app_id,
                            backup.display()
                        ),
                    );
                }
            }
            Err(err) => {
                log.write("WARNING", &format!("Could not prepare self-heal for {}: {err}", issue.app_id));
                state.self_heal_backoff.insert(
                    issue.app_id.clone(),
                    now + Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS),
                );
                continue;
            }
        }
        damaged.push(issue.app_id);
    }
    if !damaged.is_empty() {
        log.write("INFO", &format!("Self-healing damaged apps: {}", damaged.join(", ")));
        let queue_text = run_queue_and_post_steps(
            client,
            opts,
            state,
            QueueRun {
                app_ids: &damaged,
                setup_widgets: true,
                sdk_repaired,
            },
            launcher_exe,
            log,
        );
        let retry_at = Instant::now() + Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS);
        let mut remaining = Vec::new();
        for app_id in &damaged {
            let Some(component) = components.get(app_id) else {
                remaining.push(app_id.clone());
                continue;
            };
            let Some(entry) = state.installed.get(app_id) else {
                log.write("WARNING", &format!("Self-heal did not restore install state for {app_id}"));
                state.self_heal_backoff.insert(app_id.clone(), retry_at);
                remaining.push(app_id.clone());
                continue;
            };
            let digest_set = state
                .asset_digests
                .get(app_id)
                .filter(|set| set.version == entry.version && entry.cpu == state.selected_cpu)
                .map(|set| &set.digests);
            match inspect_installed_app(
                component,
                &state.selected_cpu,
                entry,
                &opts.install_dir,
                &opts.data_home,
                digest_set,
            ) {
                Ok(health) if health.is_healthy() => {
                    state.self_heal_backoff.remove(app_id);
                }
                Ok(health) => {
                    log.write(
                        "WARNING",
                        &format!("Self-heal could not fully repair {app_id}: {}", health.problems.join("; ")),
                    );
                    state.self_heal_backoff.insert(app_id.clone(), retry_at);
                    remaining.push(app_id.clone());
                }
                Err(err) => {
                    log.write("WARNING", &format!("Could not verify repaired app {app_id}: {err}"));
                    state.self_heal_backoff.insert(app_id.clone(), retry_at);
                    remaining.push(app_id.clone());
                }
            }
        }
        if remaining.is_empty() {
            parts.push(format!("Self-healed damaged apps: {}. {queue_text}", damaged.join(", ")));
        } else {
            parts.push(format!(
                "Self-heal attempted {}; still damaged: {}. {queue_text}",
                damaged.join(", "),
                remaining.join(", ")
            ));
        }
    } else {
        if let Some(client) = client {
            sdk_repaired |=
                ensure_sdk_healthy(client, opts, state, log, false) == SdkCheckOutcome::Repaired;
        }
        let widget_msg = heal_plasmoids(opts, &state.manifest, log, false, sdk_repaired);
        if !widget_msg.contains("up to date") {
            parts.push(widget_msg);
        }
    }
    if let Some(theme_msg) = heal_themes(opts, log) {
        parts.push(theme_msg);
    }
    if let Some(message) = sdk_repair_failure_message(state)
        && !parts.iter().any(|part| part.contains(&message))
    {
        parts.push(message);
    }
    if !opts.isolated_data_home {
        match repair_failed_user_services() {
            Ok(message) if !message.is_empty() => {
                let level = if message.starts_with("Could not") {
                    "WARNING"
                } else {
                    "INFO"
                };
                log.write(level, &message);
                parts.push(message);
            }
            Ok(_) => {}
            Err(err) => {
                let message = format!("Failed service self-heal failed: {err}");
                log.write("WARNING", &message);
                parts.push(message);
            }
        }
    }
    trim_process_heap();
    if parts.is_empty() {
        "Self-heal complete: no issues found.".to_owned()
    } else {
        let summary = parts.join(" ");
        log.write("INFO", &summary);
        summary
    }
}

struct QueueRun<'a> {
    app_ids: &'a [String],
    setup_widgets: bool,
    sdk_repaired: bool,
}

fn run_queue_and_post_steps(
    client: Option<&GitHubClient>,
    opts: &DaemonOptions,
    state: &mut DaemonState,
    run: QueueRun<'_>,
    launcher_exe: &Path,
    log: &InstallerLog,
) -> String {
    let QueueRun {
        app_ids,
        setup_widgets,
        mut sdk_repaired,
    } = run;
    let queued_has_bundle = app_ids.iter().any(|id| {
        component_index(&state.manifest)
            .get(id)
            .is_some_and(component_has_plasmoid_bundle)
    });
    if queued_has_bundle && let Some(client) = client {
        sdk_repaired |=
            ensure_sdk_healthy(client, opts, state, log, false) == SdkCheckOutcome::Repaired;
    }
    let backend = ReleaseBackend::for_paths(
        state.release_script.clone(),
        state.manifest_path.clone(),
        opts.repo.clone(),
        opts.install_dir.clone(),
        opts.data_home.clone(),
    );
    let summary = match run_install_queue(
        &backend,
        &state.manifest,
        app_ids,
        &state.selected_cpu,
        &state.available_versions,
        log,
    ) {
        Ok(s) => s,
        Err(err) => {
            if sdk_repaired {
                notify_plasmashell_restart(opts, &state.manifest, log);
            }
            log.write("ERROR", &err);
            let message = sdk_repair_failure_message(state)
                .map(|sdk_error| format!("{err}; {sdk_error}"))
                .unwrap_or(err);
            state.last_error = message.clone();
            return message;
        }
    };
    let retry_at = Instant::now() + Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS);
    for id in &summary.succeeded {
        if let Some(ver) = state.available_versions.get(id).and_then(|m| m.get(&state.selected_cpu)) {
            state.failed_backoff.remove(&(id.clone(), ver.clone()));
        }
    }
    for id in summary.failed.keys() {
        if let Some(ver) = state.available_versions.get(id).and_then(|m| m.get(&state.selected_cpu)) {
            state.failed_backoff.insert((id.clone(), ver.clone()), retry_at);
        }
    }
    state.installed = read_installed_state(&installed_state_path(&opts.data_home)).unwrap_or_default();
    let mut parts = vec![format_queue_summary(&summary)];
    if !summary.succeeded.is_empty() {
        if !opts.isolated_data_home
            && let Ok(msg) = restart_services_for_installs(&summary.succeeded, &state.manifest)
        {
            parts.push(msg);
        }
        refresh_desktop(opts, state, launcher_exe, log);
    }
    let has_bundle = summary.succeeded.iter().any(|id| {
        component_index(&state.manifest)
            .get(id)
            .is_some_and(component_has_plasmoid_bundle)
    });
    if setup_widgets || has_bundle {
        if has_bundle {
            state.sdk_repair_retry_at = None;
        }
        if let Some(client) = client {
            sdk_repaired |= ensure_sdk_healthy(client, opts, state, log, has_bundle)
                == SdkCheckOutcome::Repaired;
        }
        parts.push(heal_plasmoids(
            opts,
            &state.manifest,
            log,
            has_bundle,
            sdk_repaired,
        ));
        if let Some(message) = sdk_repair_failure_message(state) {
            parts.push(message);
        }
        sdk_repaired = false;
    }
    if sdk_repaired {
        notify_plasmashell_restart(opts, &state.manifest, log);
    }
    let text = parts.join(" ");
    state.last_status = text.clone();
    log.write("INFO", &text);
    text
}

fn sdk_repair_failure_message(state: &DaemonState) -> Option<String> {
    state
        .sdk_repair_error
        .as_ref()
        .map(|error| format!("CommonUI SDK installation failed: {error}"))
}

fn poll_releases(
    client: &GitHubClient,
    opts: &DaemonOptions,
    state: &mut DaemonState,
    launcher_exe: &Path,
    log: &InstallerLog,
    force_full: bool,
) -> bool {
    let head_url = match github_head_commit_url_with_base(&opts.repo, &opts.github_api_base) {
        Ok(u) => u,
        Err(err) => {
            state.last_error = err.clone();
            log.write("ERROR", &err);
            return false;
        }
    };
    let head_sha = match client.get_json(&head_url).and_then(|(b, _)| decode_revision_response(&b)) {
        Ok(s) => s,
        Err(err) => {
            state.last_error = err.clone();
            log.write("WARNING", &format!("Remote HEAD check failed: {err}"));
            return false;
        }
    };
    let head_changed = !state.last_head_sha.is_empty() && state.last_head_sha != head_sha;
    if head_changed {
        state.failed_backoff.clear();
        state.sdk_repair_retry_at = None;
        state.themes_repair_retry_at = None;
        state.verified_sdk_key = None;
        state.sdk_verified_at = None;
    }
    let mut checked_runs_body: Option<Vec<u8>> = None;
    let mut should_fetch_full = force_full
        || head_changed
        || !has_any_available_version(&state.available_versions)
        || !state.last_error.is_empty();
    if !should_fetch_full && !state.active_release_run_ids.is_empty() {
        if let Ok(url) =
            github_release_workflow_runs_url_with_base(&opts.repo, &opts.github_api_base)
            && let Ok((body, _)) = client.get_json(&url)
        {
            let next_active = decode_active_release_run_ids(&body).unwrap_or_default();
            if next_active != state.active_release_run_ids {
                should_fetch_full = true;
            }
            checked_runs_body = Some(body);
        } else {
            should_fetch_full = true;
        }
    }
    state.last_head_sha = head_sha.clone();
    if should_fetch_full {
        let manifest_url =
            match github_manifest_url_with_base(&opts.repo, &opts.github_api_base) {
            Ok(u) => u,
            Err(err) => {
                state.last_error = err;
                return head_changed;
            }
        };
        let manifest = match client
            .get_json(&manifest_url)
            .and_then(|(b, _)| decode_github_manifest_response(&b))
        {
            Ok(m) => m,
            Err(err) => {
                state.last_error = err.clone();
                log.write("ERROR", &format!("Release manifest check failed: {err}"));
                return head_changed;
            }
        };
        if let Ok(cached_path) = write_manifest_cache(&opts.data_home, &manifest)
            && !state.manifest_explicit
        {
            state.manifest_path = cached_path;
        }
        state.manifest = manifest;
        if let Some(targets) = state.manifest.get("cpu_targets").and_then(Value::as_object)
            && (state.selected_cpu.is_empty() || !targets.contains_key(&state.selected_cpu))
        {
            state.selected_cpu = detect_cpu_target(targets, None, None);
        }

        let pages_bytes = match fetch_all_release_pages(client, &opts.repo, &opts.github_api_base) {
            Ok(b) => b,
            Err(err) => {
                state.last_error = err.clone();
                log.write("ERROR", &format!("Release asset check failed: {err}"));
                return head_changed;
            }
        };
        if opts.repo == DEFAULT_REPO {
            match decode_latest_sdk_release_with_base(
                &pages_bytes,
                DEFAULT_REPO,
                &opts.github_api_base,
            ) {
                Ok(Some(release)) => {
                    let advanced =
                        sdk_release_advanced(state.latest_sdk_release.as_ref(), &release);
                    state.latest_sdk_release = Some(release);
                    if advanced {
                        state.sdk_repair_retry_at = None;
                    }
                }
                Ok(None) => {}
                Err(err) => {
                    log.write(
                        "WARNING",
                        &format!("Could not decode published CommonUI SDK releases: {err}"),
                    );
                }
            }
            match decode_latest_themes_release_with_base(
                &pages_bytes,
                DEFAULT_REPO,
                &opts.github_api_base,
            ) {
                Ok(Some(release)) => {
                    let advanced = state
                        .latest_themes_release
                        .as_ref()
                        .is_none_or(|prev| release.version > prev.version);
                    state.latest_themes_release = Some(release);
                    if advanced {
                        state.themes_repair_retry_at = None;
                    }
                }
                Ok(None) => {}
                Err(err) => {
                    log.write(
                        "WARNING",
                        &format!("Could not decode published CommonUI themes releases: {err}"),
                    );
                }
            }
        }
        match decode_github_release_versions(&pages_bytes, &state.manifest) {
            Ok(versions) => {
                match decode_github_release_asset_digests(
                    &pages_bytes,
                    &state.manifest,
                    &state.selected_cpu,
                    &versions,
                ) {
                    Ok(digests) => state.asset_digests = digests,
                    Err(err) => {
                        log.write("WARNING", &format!("Could not cache release asset digests: {err}"));
                        state.asset_digests.clear();
                    }
                }
                state.available_versions = versions;
                state.last_error.clear();
                let count = state
                    .available_versions
                    .values()
                    .filter(|m| m.contains_key(&state.selected_cpu))
                    .count();
                log.write(
                    "INFO",
                    &format!(
                        "Verified releases for {count} apps (cpu={}, head={})",
                        state.selected_cpu,
                        &head_sha[..head_sha.len().min(12)]
                    ),
                );
            }
            Err(err) => {
                state.last_error = err.clone();
                log.write("ERROR", &err);
                return head_changed;
            }
        }
        drop(pages_bytes);

        let runs_body = if let Some(body) = checked_runs_body {
            Some(body)
        } else if let Ok(url) =
            github_release_workflow_runs_url_with_base(&opts.repo, &opts.github_api_base)
        {
            client.get_json(&url).ok().map(|(body, _)| body)
        } else {
            None
        };
        if let Some(body) = runs_body {
            state.active_release_run_ids = decode_active_release_run_ids(&body).unwrap_or_default();
            if let Ok(Some(run)) = decode_latest_release_run(&body, &opts.repo)
                && run.head_sha == head_sha
                && let Some(msg) = release_run_failure_message(Some(&run))
            {
                log.write("WARNING", &format!("{msg}: {}", run.url));
            }
        }
        let prev_installed = state.installed.clone();
        state.installed = read_installed_state(&installed_state_path(&opts.data_home)).unwrap_or_default();
        if state.installed != prev_installed {
            refresh_desktop(opts, state, launcher_exe, log);
        }
    }

    let sdk_repaired =
        ensure_sdk_healthy(client, opts, state, log, force_full) == SdkCheckOutcome::Repaired;
    if ensure_themes_updated(client, opts, state, log) {
        let _ = heal_themes(opts, log);
    }
    if !has_any_available_version(&state.available_versions) || !state.last_error.is_empty() {
        if sdk_repaired {
            heal_plasmoids(opts, &state.manifest, log, false, true);
        }
        return head_changed;
    }
    state.installed = read_installed_state(&installed_state_path(&opts.data_home)).unwrap_or_default();

    // Silently auto-update outdated installed release apps in the background (no toasts).
    let dev_builds = read_development_builds(&opts.install_dir);
    let outdated = outdated_installed_ids(OutdatedInstalledQuery {
        manifest: &state.manifest,
        installed: &state.installed,
        dev_builds: &dev_builds,
        available_versions: &state.available_versions,
        selected_cpu: &state.selected_cpu,
        repo: &opts.repo,
        failed_backoff: &state.failed_backoff,
        now: Instant::now(),
    });
    if !outdated.is_empty() {
        log.write(
            "INFO",
            &format!("Auto-updating outdated installed apps in background: {}", outdated.join(", ")),
        );
        run_queue_and_post_steps(
            Some(client),
            opts,
            state,
            QueueRun {
                app_ids: &outdated,
                setup_widgets: false,
                sdk_repaired,
            },
            launcher_exe,
            log,
        );
    } else {
        if sdk_repaired {
            heal_plasmoids(opts, &state.manifest, log, false, true);
        }
        if should_fetch_full {
            state.last_status = "up to date".to_owned();
        }
    }
    trim_process_heap();
    head_changed
}

pub fn run_daemon(opts: DaemonOptions) -> i32 {
    install_signal_handlers();
    let endpoints = IpcEndpoints::for_instance(&opts.data_home, &opts.repo, opts.isolated_data_home);
    let mut single = match SingleInstance::acquire(&endpoints) {
        Ok(s) => s,
        Err(err) => {
            eprintln!("commonui-installer: {err}");
            return 2;
        }
    };
    if !single.is_primary {
        eprintln!("commonui-installer: daemon is already running (use `commonui-installer status`).");
        return 1;
    }

    let log = InstallerLog::new(opts.data_home.join(CONFIG_DIRECTORY).join("installer.log"));
    let manifest_explicit = opts.manifest_path.is_some();
    let manifest_path = opts
        .manifest_path
        .clone()
        .unwrap_or_else(|| opts.apps_root.join("release-components.json"));
    let release_script = opts
        .release_script
        .clone()
        .unwrap_or_else(|| opts.apps_root.join("scripts/app_release.py"));
    let manifest = match load_manifest(&manifest_path) {
        Ok(m) => m,
        Err(err) => {
            log.write("ERROR", &err);
            return 2;
        }
    };
    let selected_cpu = manifest
        .get("cpu_targets")
        .and_then(Value::as_object)
        .map(|t| detect_cpu_target(t, None, None))
        .unwrap_or_default();
    let installed = read_installed_state(&installed_state_path(&opts.data_home)).unwrap_or_default();

    log.write(
        "INFO",
        &format!(
            "Daemon started; version={BUILD_VERSION}; rev={BUILD_REVISION}; apps_root={}; install_dir={}; data_home={}; repo={}",
            opts.apps_root.display(),
            opts.install_dir.display(),
            opts.data_home.display(),
            opts.repo
        ),
    );

    match reconcile_configured_services(&opts) {
        Ok(Some(msg)) => {
            log.write("INFO", &msg);
        }
        Ok(None) => {}
        Err(err) => {
            log.write("WARNING", &format!("Could not reconcile user services: {err}"));
        }
    }

    let launcher_exe = resolve_self_binary_path().unwrap_or_else(|_| PathBuf::from("commonui-installer"));
    let mut state = DaemonState {
        manifest,
        manifest_path,
        manifest_explicit,
        release_script,
        selected_cpu,
        installed,
        available_versions: BTreeMap::new(),
        active_release_run_ids: Vec::new(),
        last_head_sha: String::new(),
        last_status: "starting".to_owned(),
        last_error: String::new(),
        failed_backoff: BTreeMap::new(),
        self_heal_backoff: BTreeMap::new(),
        asset_digests: BTreeMap::new(),
        latest_sdk_release: None,
        latest_themes_release: None,
        latest_self_update: None,
        verified_sdk_key: None,
        sdk_verified_at: None,
        file_digest_cache: BTreeMap::new(),
        sdk_repair_retry_at: None,
        themes_repair_retry_at: None,
        sdk_repair_error: None,
        last_not_writable_version: String::new(),
    };
    if !opts.apps_root.join(".git").exists() {
        if let Some(issue) = installed_payload_issue(&opts.apps_root) {
            log.write(
                "WARNING",
                &format!("Installer payload needs repair: {issue}"),
            );
        } else {
            let cfg_home = config_home_for(&opts);
            match reconcile_payload_assets(
                &opts.apps_root,
                &opts.data_home,
                &cfg_home,
                &opts.install_dir,
                opts.isolated_data_home,
                true,
            ) {
                Ok(report) => {
                    if !opts.isolated_data_home && let Err(err) = apply_systemd_reconcile(&report, false, false) {
                        log.write("WARNING", &format!("Could not reconcile systemd units from payload: {err}"));
                    }
                }
                Err(err) => {
                    log.write("WARNING", &format!("Could not reconcile payload assets: {err}"));
                }
            }
        }
    }

    let shared_status = Arc::new(Mutex::new(DaemonStatus {
        cpu: state.selected_cpu.clone(),
        installed_count: state.installed.len(),
        available_count: 0,
        last_head: String::new(),
        last_status: state.last_status.clone(),
        last_error: String::new(),
        failed_backoff: Vec::new(),
        busy: false,
        current_task: String::new(),
        installable_ids: installable_components(&state.manifest)
            .into_iter()
            .filter_map(|c| c.get("id").and_then(Value::as_str).map(str::to_owned))
            .collect(),
        manifest: state.manifest.clone(),
        available_versions: BTreeMap::new(),
        latest_self_update: None,
    }));
    let reexec_requested = Arc::new(AtomicBool::new(false));
    let can_self_update = !opts.skip_release_check
        && !opts.isolated_data_home
        && opts.repo == DEFAULT_REPO
        && !is_cargo_target_binary(&launcher_exe);

    let command_queue = Arc::new(WorkerCommandQueue::new());
    let worker_queue = Arc::clone(&command_queue);
    let opts_worker = opts.clone();
    let launcher_exe_worker = launcher_exe.clone();
    let log_worker = log.clone();
    let status_worker = Arc::clone(&shared_status);
    let reexec_worker = Arc::clone(&reexec_requested);
    let worker = std::thread::spawn(move || {
        let client = GitHubClient::new(
            Duration::from_secs(20),
            Some(&opts_worker.data_home),
            github_api_base_https_only(&opts_worker.github_api_base),
        );
        let mut last_poll: Option<Instant> = None;
        let mut last_local_heal: Option<Instant> = None;
        let mut last_self_update: Option<Instant> = None;
        let mut force_self_update = false;
        let mut force_self_update_arg = false;
        let mut force_poll = false;
        let mut force_local_heal = false;

        while !STOP_REQUESTED.load(Ordering::SeqCst) {

            if can_self_update
                && (force_self_update
                    || last_self_update
                        .is_none_or(|t| t.elapsed() >= Duration::from_secs(SELF_UPDATE_INTERVAL_SECS)))
            {
                let payload_issue = installed_payload_issue(&opts_worker.apps_root);
                if let Some(issue) = &payload_issue {
                    log_worker.write("WARNING", &format!("Installer payload needs repair: {issue}"));
                }
                let force = force_self_update_arg || payload_issue.is_some();
                force_self_update = false;
                force_self_update_arg = false;
                last_self_update = Some(Instant::now());
                sync_status(&state, &status_worker, true, "self-update");
                match perform_self_update_with_api_root(
                    &client,
                    crate::self_update::SelfUpdateRequest {
                        repo: &opts_worker.repo,
                        data_home: &opts_worker.data_home,
                        target_exe: &launcher_exe_worker,
                        asset_name: DEFAULT_ASSET_NAME,
                        current_version: BUILD_VERSION,
                        api_root: &opts_worker.github_api_base,
                        allow_any_link_host: false,
                        force,
                    },
                ) {
                    Ok(UpdateOutcome::UpToDate) => {
                        state.latest_self_update = None;
                    }
                    Ok(UpdateOutcome::NotWritable(rel)) => {
                        let msg = format!(
                            "Installer update {} is available, but {} is not user-writable",
                            rel.version_str,
                            launcher_exe_worker.display()
                        );
                        if state.last_not_writable_version != rel.version_str {
                            state.last_not_writable_version = rel.version_str.clone();
                            log_worker.write("WARNING", &msg);
                        }
                        state.latest_self_update = Some(rel);
                        state.last_status = msg;
                    }
                    Ok(UpdateOutcome::Updated(rel)) => {
                        log_worker.write(
                            "INFO",
                            &format!(
                                "Self-updated commonui-installer {BUILD_VERSION} -> {}; re-execing",
                                rel.version_str
                            ),
                        );
                        if !USER_STOP_REQUESTED.load(Ordering::SeqCst) {
                            reexec_worker.store(true, Ordering::SeqCst);
                        }
                        STOP_REQUESTED.store(true, Ordering::SeqCst);
                        sync_status(&state, &status_worker, false, "");
                        break;
                    }
                    Err(err) => {
                        log_worker.write("WARNING", &format!("Self-update check failed: {err}"));
                    }
                }
                trim_process_heap();
                sync_status(&state, &status_worker, false, "");
            }

            let poll_interval = if state.active_release_run_ids.is_empty() {
                POLL_INTERVAL_SECS
            } else {
                ACTIVE_RELEASE_POLL_INTERVAL_SECS
            };
            let mut polled_this_iter = false;
            if !opts_worker.skip_release_check
                && (force_poll
                    || last_poll.is_none_or(|t| t.elapsed() >= Duration::from_secs(poll_interval)))
            {
                let full = force_poll;
                force_poll = false;
                sync_status(&state, &status_worker, true, "checking releases");
                let head_changed = poll_releases(
                    &client,
                    &opts_worker,
                    &mut state,
                    &launcher_exe_worker,
                    &log_worker,
                    full,
                );
                if head_changed && can_self_update {
                    last_self_update = None;
                }
                last_poll = Some(Instant::now());
                polled_this_iter = true;
                sync_status(&state, &status_worker, false, "");
            }

            if force_local_heal
                || last_local_heal
                    .is_none_or(|t| t.elapsed() >= Duration::from_secs(LOCAL_HEAL_INTERVAL_SECS))
            {
                let was_forced = force_local_heal;
                force_local_heal = false;
                last_local_heal = Some(Instant::now());
                sync_status(&state, &status_worker, true, "self-heal");
                let summary = local_self_heal(
                    (!opts_worker.skip_release_check).then_some(&client),
                    &opts_worker,
                    &mut state,
                    false,
                    &launcher_exe_worker,
                    &log_worker,
                );
                if was_forced
                    || !polled_this_iter
                    || summary != "Self-heal complete: no issues found."
                {
                    state.last_status = summary;
                }
                sync_status(&state, &status_worker, false, "");
            }

            match worker_queue.recv_timeout(Duration::from_millis(250)) {
                None => continue,
                Some(WorkerCommand::Shutdown) => break,
                Some(WorkerCommand::Refresh) => {
                    state.failed_backoff.clear();
                    state.self_heal_backoff.clear();
                    state.file_digest_cache.clear();
                    state.verified_sdk_key = None;
                    state.sdk_verified_at = None;
                    state.sdk_repair_retry_at = None;
                    state.themes_repair_retry_at = None;
                    force_poll = true;
                    force_self_update = true;
                    force_local_heal = true;
                }
                Some(WorkerCommand::SelfUpdate { force }) => {
                    force_self_update = true;
                    force_self_update_arg = force;
                }
                Some(WorkerCommand::SyncAll) => {
                    state.failed_backoff.clear();
                    state.sdk_repair_retry_at = None;
                    sync_status(&state, &status_worker, true, "sync all");
                    if !opts_worker.skip_release_check
                        && !has_any_available_version(&state.available_versions)
                    {
                        poll_releases(
                            &client,
                            &opts_worker,
                            &mut state,
                            &launcher_exe_worker,
                            &log_worker,
                            true,
                        );
                    }
                    if !opts_worker.skip_release_check && !state.last_error.is_empty() {
                        state.last_status = format!("Release verification failed: {}", state.last_error);
                        log_worker.write("WARNING", &state.last_status);
                    } else {
                        state.installed =
                            read_installed_state(&installed_state_path(&opts_worker.data_home))
                                .unwrap_or_default();
                        let dev_builds = read_development_builds(&opts_worker.install_dir);
                        let ids = sync_all_ids(
                            &state.manifest,
                            &state.installed,
                            &dev_builds,
                            &state.available_versions,
                            &state.selected_cpu,
                            &opts_worker.repo,
                        );
                        if ids.is_empty() {
                            let sdk_repaired = !opts_worker.skip_release_check
                                && ensure_sdk_healthy(
                                    &client,
                                    &opts_worker,
                                    &mut state,
                                    &log_worker,
                                    false,
                                ) == SdkCheckOutcome::Repaired;
                            let msg = local_self_heal(
                                (!opts_worker.skip_release_check).then_some(&client),
                                &opts_worker,
                                &mut state,
                                sdk_repaired,
                                &launcher_exe_worker,
                                &log_worker,
                            );
                            state.last_status = format!("All apps up to date. {msg}");
                            log_worker.write("INFO", &state.last_status);
                        } else {
                            run_queue_and_post_steps(
                                (!opts_worker.skip_release_check).then_some(&client),
                                &opts_worker,
                                &mut state,
                                QueueRun {
                                    app_ids: &ids,
                                    setup_widgets: true,
                                    sdk_repaired: false,
                                },
                                &launcher_exe_worker,
                                &log_worker,
                            );
                        }
                    }
                    sync_status(&state, &status_worker, false, "");
                }
                Some(WorkerCommand::SyncOutdated) => {
                    state.failed_backoff.clear();
                    state.sdk_repair_retry_at = None;
                    sync_status(&state, &status_worker, true, "sync outdated");
                    if !opts_worker.skip_release_check
                        && !has_any_available_version(&state.available_versions)
                    {
                        poll_releases(
                            &client,
                            &opts_worker,
                            &mut state,
                            &launcher_exe_worker,
                            &log_worker,
                            true,
                        );
                    }
                    if !opts_worker.skip_release_check && !state.last_error.is_empty() {
                        state.last_status = format!("Release verification failed: {}", state.last_error);
                        log_worker.write("WARNING", &state.last_status);
                    } else {
                        state.installed =
                            read_installed_state(&installed_state_path(&opts_worker.data_home))
                                .unwrap_or_default();
                        let dev_builds = read_development_builds(&opts_worker.install_dir);
                        let ids = outdated_installed_ids(OutdatedInstalledQuery {
                            manifest: &state.manifest,
                            installed: &state.installed,
                            dev_builds: &dev_builds,
                            available_versions: &state.available_versions,
                            selected_cpu: &state.selected_cpu,
                            repo: &opts_worker.repo,
                            failed_backoff: &state.failed_backoff,
                            now: Instant::now(),
                        });
                        if ids.is_empty() {
                            state.last_status = "No outdated installed apps.".to_owned();
                            log_worker.write("INFO", &state.last_status);
                        } else {
                            run_queue_and_post_steps(
                                (!opts_worker.skip_release_check).then_some(&client),
                                &opts_worker,
                                &mut state,
                                QueueRun {
                                    app_ids: &ids,
                                    setup_widgets: true,
                                    sdk_repaired: false,
                                },
                                &launcher_exe_worker,
                                &log_worker,
                            );
                        }
                    }
                    sync_status(&state, &status_worker, false, "");
                }
                Some(WorkerCommand::SyncApp(app_id)) => {
                    state.failed_backoff.retain(|(id, _), _| id != &app_id);
                    state.sdk_repair_retry_at = None;
                    sync_status(&state, &status_worker, true, &format!("sync {app_id}"));
                    if !opts_worker.skip_release_check
                        && !has_any_available_version(&state.available_versions)
                    {
                        poll_releases(
                            &client,
                            &opts_worker,
                            &mut state,
                            &launcher_exe_worker,
                            &log_worker,
                            true,
                        );
                    }
                    if !opts_worker.skip_release_check && !state.last_error.is_empty() {
                        state.last_status = format!("Release verification failed: {}", state.last_error);
                        log_worker.write("WARNING", &state.last_status);
                    } else {
                        run_queue_and_post_steps(
                            (!opts_worker.skip_release_check).then_some(&client),
                            &opts_worker,
                            &mut state,
                            QueueRun {
                                app_ids: &[app_id],
                                setup_widgets: false,
                                sdk_repaired: false,
                            },
                            &launcher_exe_worker,
                            &log_worker,
                        );
                    }
                    sync_status(&state, &status_worker, false, "");
                }
                Some(WorkerCommand::ReinstallAll) => {
                    state.failed_backoff.clear();
                    state.sdk_repair_retry_at = None;
                    sync_status(&state, &status_worker, true, "reinstall-all");
                    if !opts_worker.skip_release_check
                        && !has_any_available_version(&state.available_versions)
                    {
                        poll_releases(
                            &client,
                            &opts_worker,
                            &mut state,
                            &launcher_exe_worker,
                            &log_worker,
                            true,
                        );
                    }
                    if !opts_worker.skip_release_check && !state.last_error.is_empty() {
                        state.last_status = format!("Release verification failed: {}", state.last_error);
                        log_worker.write("WARNING", &state.last_status);
                    } else {
                        let ids: Vec<String> = installable_components(&state.manifest)
                            .into_iter()
                            .filter_map(|c| c.get("id").and_then(Value::as_str).map(str::to_owned))
                            .filter(|id| {
                                state
                                    .available_versions
                                    .get(id)
                                    .is_some_and(|m| m.contains_key(&state.selected_cpu))
                            })
                            .collect();
                        run_queue_and_post_steps(
                            (!opts_worker.skip_release_check).then_some(&client),
                            &opts_worker,
                            &mut state,
                            QueueRun {
                                app_ids: &ids,
                                setup_widgets: true,
                                sdk_repaired: false,
                            },
                            &launcher_exe_worker,
                            &log_worker,
                        );
                    }
                    sync_status(&state, &status_worker, false, "");
                }
            }
        }
    });

    while !STOP_REQUESTED.load(Ordering::SeqCst) {
        if let Some((req, arg, mut stream)) = single.poll_request() {
            let reply = match req.as_str() {
                "sync-all" => {
                    let queued = command_queue.enqueue(WorkerCommand::SyncAll);
                    Some(json!({
                        "ok": true,
                        "message": if queued { "queued sync all" } else { "sync all already queued" }
                    }))
                }
                "sync-outdated" => {
                    let queued = command_queue.enqueue(WorkerCommand::SyncOutdated);
                    Some(json!({
                        "ok": true,
                        "message": if queued { "queued sync outdated" } else { "sync outdated already queued" }
                    }))
                }
                "sync-app" | "install" => match arg {
                    Some(app) => {
                        let valid = shared_status
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .installable_ids
                            .contains(&app);
                        if valid {
                            let queued = command_queue.enqueue(WorkerCommand::SyncApp(app.clone()));
                            Some(json!({
                                "ok": true,
                                "message": if queued {
                                    format!("queued sync {app}")
                                } else {
                                    format!("sync {app} already queued")
                                }
                            }))
                        } else {
                            Some(json!({"ok": false, "error": format!("unknown installable app: {app}")}))
                        }
                    }
                    None => Some(json!({"ok": false, "error": "missing app id"})),
                },
                "reinstall-all" => {
                    let queued = command_queue.enqueue(WorkerCommand::ReinstallAll);
                    Some(json!({
                        "ok": true,
                        "message": if queued { "queued reinstall-all" } else { "reinstall-all already queued" }
                    }))
                }
                "refresh" => {
                    let queued = command_queue.enqueue(WorkerCommand::Refresh);
                    Some(json!({
                        "ok": true,
                        "message": if queued { "queued refresh" } else { "refresh already queued" }
                    }))
                }
                "update" | "self-update" => {
                    if opts.skip_release_check {
                        Some(json!({"ok": false, "error": "daemon was started with --skip-release-check"}))
                    } else if arg.as_deref() == Some("check-only") {
                        let repo_check = opts.repo.clone();
                        let data_home_check = opts.data_home.clone();
                        let api_base_check = opts.github_api_base.clone();
                        std::thread::spawn(move || {
                            let check_client = GitHubClient::new(
                                Duration::from_secs(20),
                                Some(&data_home_check),
                                github_api_base_https_only(&api_base_check),
                            );
                            let reply = match check_for_self_update_with_api_root(
                                &check_client,
                                &repo_check,
                                &api_base_check,
                                false,
                                DEFAULT_ASSET_NAME,
                                BUILD_VERSION,
                                false,
                            ) {
                                Ok(Some(rel)) => json!({
                                    "ok": true,
                                    "update_available": true,
                                    "current_version": BUILD_VERSION,
                                    "available_version": rel.version_str,
                                    "tag": rel.tag_name,
                                }),
                                Ok(None) => json!({
                                    "ok": true,
                                    "update_available": false,
                                    "current_version": BUILD_VERSION,
                                }),
                                Err(err) => json!({"ok": false, "error": err}),
                            };
                            let _ = writeln!(stream, "{reply}");
                        });
                        continue;
                    } else {
                        let force = arg.as_deref() == Some("force");
                        let queued = command_queue.enqueue(WorkerCommand::SelfUpdate { force });
                        Some(json!({
                            "ok": true,
                            "message": if queued { "queued self-update" } else { "self-update already queued" }
                        }))
                    }
                }
                "updates" | "available-updates" => {
                    let force_refresh = arg.as_deref().is_some_and(|a| a.contains("refresh"));
                    let snapshot = shared_status
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .clone();
                    if !force_refresh && has_any_available_version(&snapshot.available_versions) {
                        let installed = read_installed_state(&installed_state_path(&opts.data_home))
                            .unwrap_or_default();
                        let dev_builds = read_development_builds(&opts.install_dir);
                        Some(build_updates_report(
                            &snapshot.manifest,
                            &installed,
                            &dev_builds,
                            &snapshot.available_versions,
                            &snapshot.cpu,
                            &opts.repo,
                            snapshot.latest_self_update.as_ref(),
                        ))
                    } else if opts.skip_release_check {
                        Some(json!({"ok": false, "error": "daemon was started with --skip-release-check"}))
                    } else {
                        let repo_check = opts.repo.clone();
                        let data_home_check = opts.data_home.clone();
                        let install_dir_check = opts.install_dir.clone();
                        let api_base_check = opts.github_api_base.clone();
                        std::thread::spawn(move || {
                            let check_client = GitHubClient::new(
                                Duration::from_secs(20),
                                Some(&data_home_check),
                                github_api_base_https_only(&api_base_check),
                            );
                            let reply = match fetch_updates_report_with_api_base(
                                &check_client,
                                &repo_check,
                                &data_home_check,
                                &install_dir_check,
                                &api_base_check,
                            ) {
                                Ok(report) => report,
                                Err(err) => json!({"ok": false, "error": err}),
                            };
                            let _ = writeln!(stream, "{reply}");
                        });
                        continue;
                    }
                }
                "stop" | "quit" => {
                    USER_STOP_REQUESTED.store(true, Ordering::SeqCst);
                    STOP_REQUESTED.store(true, Ordering::SeqCst);
                    Some(json!({"ok": true, "message": "stopping"}))
                }
                "status" => {
                    let snapshot = shared_status
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .clone();
                    Some(json!({
                        "ok": true,
                        "version": BUILD_VERSION,
                        "revision": BUILD_REVISION,
                        "cpu": snapshot.cpu,
                        "repo": opts.repo,
                        "installed_count": snapshot.installed_count,
                        "available_count": snapshot.available_count,
                        "last_head": snapshot.last_head,
                        "last_status": snapshot.last_status,
                        "last_error": snapshot.last_error,
                        "failed_backoff": snapshot.failed_backoff,
                        "busy": snapshot.busy,
                        "current_task": snapshot.current_task,
                    }))
                }
                other => Some(json!({"ok": false, "error": format!("unknown request: {other}")})),
            };
            if let Some(reply) = reply {
                let _ = writeln!(stream, "{reply}");
            }
        }
        std::thread::sleep(Duration::from_millis(50));
    }

    command_queue.enqueue(WorkerCommand::Shutdown);
    let _ = worker.join();
    single.release();
    if reexec_requested.load(Ordering::SeqCst) && !USER_STOP_REQUESTED.load(Ordering::SeqCst) {
        let err = reexec_self(&launcher_exe, &opts.restart_args);
        log.write("ERROR", &err);
        return 1;
    }
    log.write("INFO", "Daemon stopping cleanly");
    0
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sdk_and_widget_changes_share_one_plasmashell_restart_request() {
        assert!(should_restart_plasmashell(true, true));
        assert!(should_restart_plasmashell(true, false));
        assert!(should_restart_plasmashell(false, true));
        assert!(!should_restart_plasmashell(false, false));
    }

    #[test]
    fn sdk_restart_gate_requires_the_installed_package_to_meet_the_widget_version() {
        assert!(sdk_version_meets_requirement(None, None));
        assert!(!sdk_version_meets_requirement(None, Some("0.0.52")));
        assert!(!sdk_version_meets_requirement(
            Some("0.0.51"),
            Some("0.0.52")
        ));
        assert!(sdk_version_meets_requirement(
            Some("0.0.52"),
            Some("0.0.52")
        ));
        assert!(sdk_version_meets_requirement(
            Some("0.0.53"),
            Some("0.0.52")
        ));
        assert!(!sdk_version_meets_requirement(
            Some("unknown"),
            Some("0.0.52")
        ));
    }

    #[test]
    fn command_queue_deduplicates_queued_commands_of_the_same_kind() {
        let queue = WorkerCommandQueue::new();
        assert!(queue.enqueue(WorkerCommand::Refresh));
        assert!(!queue.enqueue(WorkerCommand::Refresh));
        assert!(!queue.enqueue(WorkerCommand::Refresh));
        assert!(queue.enqueue(WorkerCommand::SyncOutdated));
        assert!(!queue.enqueue(WorkerCommand::SyncOutdated));
        assert!(queue.enqueue(WorkerCommand::SyncAll));
        assert!(queue.enqueue(WorkerCommand::SyncApp("mymedia".to_owned())));
        assert!(queue.enqueue(WorkerCommand::SyncApp("musicplayer".to_owned())));
        assert!(!queue.enqueue(WorkerCommand::SyncApp("mymedia".to_owned())));
        assert!(queue.enqueue(WorkerCommand::ReinstallAll));

        assert_eq!(queue.recv_timeout(Duration::from_millis(10)), Some(WorkerCommand::Refresh));
        assert_eq!(queue.recv_timeout(Duration::from_millis(10)), Some(WorkerCommand::SyncOutdated));
        assert_eq!(queue.recv_timeout(Duration::from_millis(10)), Some(WorkerCommand::SyncAll));
        assert_eq!(
            queue.recv_timeout(Duration::from_millis(10)),
            Some(WorkerCommand::SyncApp("mymedia".to_owned()))
        );
        assert_eq!(
            queue.recv_timeout(Duration::from_millis(10)),
            Some(WorkerCommand::SyncApp("musicplayer".to_owned()))
        );
        assert_eq!(queue.recv_timeout(Duration::from_millis(10)), Some(WorkerCommand::ReinstallAll));
        assert_eq!(queue.recv_timeout(Duration::from_millis(0)), None);
    }

    #[test]
    fn command_queue_allows_same_kind_while_previous_command_is_running() {
        let queue = WorkerCommandQueue::new();
        assert!(queue.enqueue(WorkerCommand::Refresh));
        // Dequeueing means the refresh is now running; it must not block a
        // fresh refresh request while that work is in progress.
        assert_eq!(
            queue.recv_timeout(Duration::from_millis(10)),
            Some(WorkerCommand::Refresh)
        );
        assert!(queue.enqueue(WorkerCommand::Refresh));
        assert!(!queue.enqueue(WorkerCommand::Refresh));
        assert_eq!(
            queue.recv_timeout(Duration::from_millis(10)),
            Some(WorkerCommand::Refresh)
        );
        assert_eq!(queue.recv_timeout(Duration::from_millis(0)), None);
    }

    #[test]
    fn command_queue_merges_force_into_queued_self_update() {
        let queue = WorkerCommandQueue::new();
        assert!(queue.enqueue(WorkerCommand::SelfUpdate { force: false }));
        assert!(!queue.enqueue(WorkerCommand::SelfUpdate { force: true }));
        assert_eq!(
            queue.recv_timeout(Duration::from_millis(10)),
            Some(WorkerCommand::SelfUpdate { force: true })
        );
        assert_eq!(queue.recv_timeout(Duration::from_millis(0)), None);
    }

    #[test]
    fn sdk_release_advanced_detects_new_versions_only() {
        let release = |ver: (u64, u64, u64), ver_str: &str| SdkRelease {
            tag_name: format!("commonui-sdk-v{ver_str}"),
            version: ver,
            version_str: ver_str.to_owned(),
            asset_name: format!("commonui-sdk-{ver_str}-1-x86_64.pkg.tar.zst"),
            asset_id: ver.2,
            download_url: "https://api.github.com/repos/owner/apps/releases/assets/1".to_owned(),
            sha256_digest: "a".repeat(64),
        };
        let v43 = release((0, 0, 43), "0.0.43");
        let v44 = release((0, 0, 44), "0.0.44");

        assert!(sdk_release_advanced(None, &v43));
        assert!(sdk_release_advanced(Some(&v43), &v44));
        assert!(!sdk_release_advanced(Some(&v43), &v43));
        assert!(!sdk_release_advanced(Some(&v44), &v43));
    }

    #[test]
    fn sdk_repair_retry_delay_shortens_while_release_runs_are_active() {
        assert_eq!( 
            sdk_repair_retry_delay(
                "latest available CommonUI SDK 0.0.43 does not satisfy required 0.0.44",
                true
            ),
            Duration::from_secs(ACTIVE_RELEASE_POLL_INTERVAL_SECS)
        );
        assert_eq!(
            sdk_repair_retry_delay(
                "no published CommonUI SDK release is available for >= 0.0.44",
                true
            ),
            Duration::from_secs(ACTIVE_RELEASE_POLL_INTERVAL_SECS)
        );
        assert_eq!(
            sdk_repair_retry_delay(
                "latest available CommonUI SDK 0.0.43 does not satisfy required 0.0.44",
                false
            ),
            Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS)
        );
        assert_eq!(
            sdk_repair_retry_delay("pacman database is locked", true),
            Duration::from_secs(FAILED_RETRY_COOLDOWN_SECS)
        );
    }
}
