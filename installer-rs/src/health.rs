//! Inspect installed release apps and quarantine obstacles that block a clean reinstall.
use crate::config::CONFIG_DIRECTORY;
use crate::manifest::{
    InstalledEntry, component_index, component_requires_sync_repo, installable_components,
    safe_relative_path,
};
use crate::{parse_v00_sequence, sha256_file, sync_dir};
use serde_json::Value;
use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::os::unix::fs::{MetadataExt, PermissionsExt};
use std::path::{Component, Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

static REPAIR_BACKUP_COUNTER: AtomicU64 = AtomicU64::new(0);

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FileStatDigest {
    pub dev: u64,
    pub ino: u64,
    pub len: u64,
    pub mtime_sec: i64,
    pub mtime_nsec: i64,
    pub ctime_sec: i64,
    pub ctime_nsec: i64,
    pub sha256: String,
}

impl FileStatDigest {
    fn matches(&self, meta: &fs::Metadata) -> bool {
        self.dev == meta.dev()
            && self.ino == meta.ino()
            && self.len == meta.len()
            && self.mtime_sec == meta.mtime()
            && self.mtime_nsec == meta.mtime_nsec()
            && self.ctime_sec == meta.ctime()
            && self.ctime_nsec == meta.ctime_nsec()
    }

    fn from_meta(meta: &fs::Metadata, sha256: String) -> Self {
        Self {
            dev: meta.dev(),
            ino: meta.ino(),
            len: meta.len(),
            mtime_sec: meta.mtime(),
            mtime_nsec: meta.mtime_nsec(),
            ctime_sec: meta.ctime(),
            ctime_nsec: meta.ctime_nsec(),
            sha256,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct InstalledAppHealth {
    pub app_id: String,
    pub problems: Vec<String>,
}

impl InstalledAppHealth {
    pub fn is_healthy(&self) -> bool {
        self.problems.is_empty()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum ExpectedKind {
    File { executable: bool, mode: u32 },
    Dir,
}

#[derive(Debug, Clone, PartialEq, Eq)]
struct ExpectedTarget {
    path: PathBuf,
    kind: ExpectedKind,
    label: String,
    asset_name: Option<String>,
}

fn component_for_installed(component: &Value, installed_version: &str) -> Value {
    let mut selected = component.clone();
    if let Some(obj) = selected.as_object_mut() {
        obj.insert("version".to_owned(), Value::String(installed_version.to_owned()));
    }
    selected
}

fn runtime_asset_name(id: &str, cpu: &str, asset: &Value) -> Option<String> {
    if asset.get("archive").and_then(Value::as_bool) == Some(true) {
        asset
            .get("source")
            .and_then(Value::as_str)
            .filter(|value| !value.is_empty())
            .and_then(|value| Path::new(value).file_name())
            .and_then(|name| name.to_str())
            .map(|name| format!("{id}-{cpu}-runtime-{name}"))
    } else {
        asset
            .get("install")
            .and_then(Value::as_str)
            .filter(|value| !value.is_empty())
            .map(|value| format!("{id}-{cpu}-runtime-{}", value.replace('/', "-")))
    }
}

fn runtime_assets_for_version<'a>(
    component: &'a Value,
    id: &str,
    version: &str,
) -> Result<Vec<&'a Value>, String> {
    let selected_seq = parse_v00_sequence(version)
        .ok_or_else(|| format!("release manifest has an invalid version for {id}"))?;
    let Some(raw) = component.get("runtime_assets") else {
        return Ok(Vec::new());
    };
    let assets = raw
        .as_array()
        .ok_or_else(|| format!("release manifest has invalid runtime assets for {id}"))?;
    let mut selected = Vec::new();
    for asset in assets {
        if !asset.is_object() {
            continue;
        }
        if let Some(introduced) = asset.get("introduced_in").and_then(Value::as_str) {
            let intro_seq = parse_v00_sequence(introduced).ok_or_else(|| {
                format!("release manifest has an invalid runtime asset introduction version for {id}")
            })?;
            if selected_seq < intro_seq {
                continue;
            }
        }
        selected.push(asset);
    }
    Ok(selected)
}

fn artifact_install_targets(
    component: &Value,
    cpu: &str,
    install_dir: &Path,
) -> Result<Vec<(String, String, PathBuf)>, String> {
    let id = component
        .get("id")
        .and_then(Value::as_str)
        .ok_or_else(|| "release manifest component missing id".to_owned())?;
    let values: Vec<&str> = match component.get("artifacts").and_then(Value::as_array) {
        Some(items) => items.iter().filter_map(Value::as_str).collect(),
        None => component
            .get("artifact")
            .and_then(Value::as_str)
            .into_iter()
            .collect(),
    };
    if values.is_empty() {
        return Err(format!("{id} has no binary artifacts"));
    }
    let is_plugin = component.get("install").and_then(Value::as_str) == Some("plugin");
    let mut plugin_files = BTreeMap::new();
    if is_plugin {
        for item in component
            .get("plugin_files")
            .and_then(Value::as_array)
            .into_iter()
            .flatten()
        {
            if let (Some(artifact), Some(install)) = (
                item.get("artifact").and_then(Value::as_str),
                item.get("install").and_then(Value::as_str),
            ) {
                plugin_files.insert(artifact.to_owned(), install.to_owned());
            }
        }
    }
    let mut targets = Vec::new();
    for value in values {
        let Some(base) = Path::new(value).file_name().and_then(|name| name.to_str()) else {
            return Err(format!("{id} has invalid binary artifact path"));
        };
        if base.is_empty() {
            return Err(format!("{id} has invalid binary artifact path"));
        }
        let asset_name = format!("{id}-{cpu}-{base}");
        let target = if is_plugin {
            let Some(relative) = plugin_files.get(base) else {
                return Err(format!("{id} has no install path for artifact {base}"));
            };
            let relative = safe_relative_path(relative, "plugin install")?;
            install_dir
                .parent()
                .ok_or_else(|| format!("{id} install directory has no parent"))?
                .join(relative)
        } else {
            install_dir.join(base)
        };
        targets.push((asset_name, base.to_owned(), target));
    }
    Ok(targets)
}

fn expected_targets(
    component: &Value,
    cpu: &str,
    installed_version: &str,
    install_dir: &Path,
    data_home: &Path,
) -> Result<Vec<ExpectedTarget>, String> {
    let id = component
        .get("id")
        .and_then(Value::as_str)
        .ok_or_else(|| "release manifest component missing id".to_owned())?;
    let is_source_build = component.get("source_build").is_some_and(Value::is_object);
    let mut targets = Vec::new();
    for (asset_name, base, path) in artifact_install_targets(component, cpu, install_dir)? {
        targets.push(ExpectedTarget {
            path,
            kind: ExpectedKind::File { executable: true, mode: 0o755 },
            label: format!("binary {base}"),
            asset_name: (!is_source_build).then_some(asset_name),
        });
    }
    for asset in runtime_assets_for_version(component, id, installed_version)? {
        let Some(install) = asset.get("install").and_then(Value::as_str) else {
            continue;
        };
        let relative = safe_relative_path(install, "runtime asset")?;
        let archive = asset.get("archive").and_then(Value::as_bool) == Some(true);
        let asset_name = if is_source_build {
            None
        } else {
            runtime_asset_name(id, cpu, asset)
        };
        if archive {
            targets.push(ExpectedTarget {
                path: data_home.join(&relative),
                kind: ExpectedKind::Dir,
                label: format!("runtime directory {install}"),
                asset_name: None,
            });
        } else {
            targets.push(ExpectedTarget {
                path: data_home.join(&relative),
                kind: ExpectedKind::File { executable: false, mode: 0o644 },
                label: format!("runtime asset {install}"),
                asset_name,
            });
        }
    }
    if let Some(bundle) = component.get("plasmoid_bundle")
        && !bundle.is_null()
    {
        let install = bundle
            .get("install")
            .and_then(Value::as_str)
            .ok_or_else(|| format!("{id} plasmoid bundle is missing an install path"))?;
        let relative = safe_relative_path(install, "plasmoid bundle")?;
        targets.push(ExpectedTarget {
            path: data_home.join(relative),
            kind: ExpectedKind::Dir,
            label: format!("plasmoid bundle {install}"),
            asset_name: None,
        });
    }
    if component_requires_sync_repo(component) {
        targets.push(ExpectedTarget {
            path: install_dir.join("dotfiles-sync-gate"),
            kind: ExpectedKind::File { executable: true, mode: 0o755 },
            label: "sync gate helper".to_owned(),
            asset_name: None,
        });
    }
    Ok(targets)
}

fn target_base<'a>(target: &Path, install_dir: &'a Path, data_home: &'a Path) -> &'a Path {
    if target.starts_with(data_home) {
        return data_home;
    }
    if target.starts_with(install_dir) {
        return install_dir;
    }
    if let Some(parent) = install_dir.parent()
        && target.starts_with(parent)
    {
        return parent;
    }
    data_home
}

fn relative_parents(base: &Path, target: &Path) -> Option<Vec<PathBuf>> {
    let relative = target.strip_prefix(base).ok()?;
    let parts: Vec<_> = relative
        .components()
        .filter_map(|component| match component {
            Component::Normal(value) => Some(value),
            _ => None,
        })
        .collect();
    if parts.is_empty() {
        return None;
    }
    let mut parents = Vec::new();
    let mut current = base.to_path_buf();
    for part in &parts[..parts.len() - 1] {
        current.push(part);
        parents.push(current.clone());
    }
    Some(parents)
}

fn check_parent_paths(
    target: &ExpectedTarget,
    install_dir: &Path,
    data_home: &Path,
    problems: &mut Vec<String>,
) -> bool {
    let base = target_base(&target.path, install_dir, data_home);
    let Some(parents) = relative_parents(base, &target.path) else {
        return true;
    };
    for parent in parents {
        if parent == install_dir || parent == data_home {
            continue;
        }
        match fs::symlink_metadata(&parent) {
            Ok(meta) if meta.file_type().is_symlink() => {
                problems.push(format!(
                    "{} has a symlinked parent directory {}",
                    target.label,
                    parent.display()
                ));
                return false;
            }
            Ok(meta) if !meta.is_dir() => {
                problems.push(format!(
                    "{} has a non-directory parent path {}",
                    target.label,
                    parent.display()
                ));
                return false;
            }
            Ok(_) => {}
            Err(err) if err.kind() == std::io::ErrorKind::NotFound => return true,
            Err(err) => {
                problems.push(format!(
                    "{} parent {} is unreadable: {err}",
                    target.label,
                    parent.display()
                ));
                return false;
            }
        }
    }
    true
}

fn verify_file_digest(
    path: &Path,
    meta: &fs::Metadata,
    asset_name: Option<&str>,
    digests: Option<&BTreeMap<String, String>>,
    label: &str,
    mut cache: Option<&mut BTreeMap<PathBuf, FileStatDigest>>,
    problems: &mut Vec<String>,
) {
    let Some(expected) = asset_name
        .and_then(|name| digests.and_then(|map| map.get(name)))
    else {
        return;
    };
    if let Some(entry) = cache.as_ref().and_then(|map| map.get(path))
        && entry.matches(meta)
    {
        if !entry.sha256.eq_ignore_ascii_case(expected) {
            problems.push(format!(
                "{label} SHA-256 mismatch: {}",
                path.display()
            ));
        }
        return;
    }
    match sha256_file(path) {
        Ok(actual) => {
            if !actual.eq_ignore_ascii_case(expected) {
                problems.push(format!(
                    "{label} SHA-256 mismatch: {}",
                    path.display()
                ));
            }
            if let Some(map) = cache.as_mut() {
                map.insert(path.to_path_buf(), FileStatDigest::from_meta(meta, actual));
            }
        }
        Err(err) => problems.push(format!(
            "{label} could not be hashed ({}): {err}",
            path.display()
        )),
    }
}

fn is_managed_common_ui_link(path: &Path, bundle_root: &Path) -> bool {
    let Ok(relative) = path.strip_prefix(bundle_root) else {
        return false;
    };
    let lowered: Vec<String> = relative
        .components()
        .filter_map(|component| component.as_os_str().to_str().map(str::to_owned))
        .collect();
    if lowered.len() < 2
        || lowered[lowered.len() - 2] != "plasmoids"
        || lowered[lowered.len() - 1] != "common-ui"
    {
        return false;
    }
    let module = bundle_root.join("libs/common-qt-qml/CommonUi");
    let Ok(module_meta) = fs::symlink_metadata(&module) else {
        return false;
    };
    if module_meta.file_type().is_symlink() || !module_meta.is_dir() {
        return false;
    }
    fs::canonicalize(path).ok() == fs::canonicalize(&module).ok()
}

fn inspect_tree(
    root: &Path,
    label: &str,
    allow_managed_common_ui_link: bool,
    problems: &mut Vec<String>,
) {
    let meta = match fs::symlink_metadata(root) {
        Ok(meta) => meta,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => {
            problems.push(format!("{label} is missing: {}", root.display()));
            return;
        }
        Err(err) => {
            problems.push(format!("{label} is unreadable ({}): {err}", root.display()));
            return;
        }
    };
    if meta.file_type().is_symlink() {
        problems.push(format!("{label} is a symlink: {}", root.display()));
        return;
    }
    if !meta.is_dir() {
        problems.push(format!("{label} is not a directory: {}", root.display()));
        return;
    }
    let mut files = 0usize;
    let mut symlink_issues = 0usize;
    let mut stack = vec![root.to_path_buf()];
    while let Some(dir) = stack.pop() {
        let entries = match fs::read_dir(&dir) {
            Ok(entries) => entries,
            Err(err) => {
                problems.push(format!(
                    "{label} directory is unreadable ({}): {err}",
                    dir.display()
                ));
                continue;
            }
        };
        for entry in entries.flatten() {
            let path = entry.path();
            let Ok(entry_meta) = fs::symlink_metadata(&path) else {
                continue;
            };
            if entry_meta.file_type().is_symlink() {
                if allow_managed_common_ui_link
                    && is_managed_common_ui_link(&path, root)
                {
                    continue;
                }
                if symlink_issues < 3 {
                    problems.push(format!(
                        "{label} contains an unexpected symlink: {}",
                        path.display()
                    ));
                }
                symlink_issues += 1;
            } else if entry_meta.is_dir() {
                stack.push(path);
            } else if entry_meta.is_file() {
                files += 1;
            } else if symlink_issues < 3 {
                problems.push(format!(
                    "{label} contains a special file: {}",
                    path.display()
                ));
                symlink_issues += 1;
            }
        }
    }
    if files == 0 {
        problems.push(format!("{label} is empty: {}", root.display()));
    }
}

fn inspect_bundle_roots(
    component: &Value,
    bundle_root: &Path,
    label: &str,
    problems: &mut Vec<String>,
) {
    let Some(roots) = component
        .get("plasmoid_bundle")
        .and_then(|bundle| bundle.get("roots"))
        .and_then(Value::as_array)
    else {
        return;
    };
    for raw in roots.iter().filter_map(Value::as_str) {
        let Ok(relative) = safe_relative_path(raw, "plasmoid bundle root") else {
            continue;
        };
        let root = bundle_root.join(relative);
        match fs::symlink_metadata(&root) {
            Ok(meta) if meta.file_type().is_symlink() => problems.push(format!(
                "{label} root is a symlink: {}",
                root.display()
            )),
            Ok(meta) if !meta.is_dir() => problems.push(format!(
                "{label} root is not a directory: {}",
                root.display()
            )),
            Ok(_) => {}
            Err(_) => problems.push(format!(
                "{label} is missing root {}",
                root.display()
            )),
        }
    }
}

const KWIN_FACTORY_PREFIX: &[u8] = b"org.kde.kwin.EffectPluginFactory";

fn parse_dotted_triplet(text: &str) -> Option<String> {
    let bytes = text.as_bytes();
    let mut i = 0;
    let mut parts = [0usize; 3];
    for (part_idx, part_len) in parts.iter_mut().enumerate() {
        let start = i;
        while i < bytes.len() && bytes[i].is_ascii_digit() {
            i += 1;
        }
        if i == start {
            return None;
        }
        *part_len = i - start;
        if part_idx < 2 {
            if i >= bytes.len() || bytes[i] != b'.' {
                return None;
            }
            i += 1;
        }
    }
    if i < bytes.len() && bytes[i].is_ascii_digit() {
        return None;
    }
    let _ = parts;
    Some(text[..i].to_owned())
}

pub fn parse_kwin_effect_factory_version(bytes: &[u8]) -> Option<String> {
    if bytes.len() < KWIN_FACTORY_PREFIX.len() {
        return None;
    }
    let mut pos = 0;
    while pos + KWIN_FACTORY_PREFIX.len() <= bytes.len() {
        if &bytes[pos..pos + KWIN_FACTORY_PREFIX.len()] == KWIN_FACTORY_PREFIX {
            let tail = &bytes[pos + KWIN_FACTORY_PREFIX.len()..];
            let max_len = tail.len().min(32);
            if let Ok(text) = std::str::from_utf8(&tail[..max_len]) {
                if let Some(ver) = parse_dotted_triplet(text) {
                    return Some(ver);
                }
            } else {
                let ascii_len = tail
                    .iter()
                    .take(max_len)
                    .take_while(|b| b.is_ascii_digit() || **b == b'.')
                    .count();
                if let Ok(text) = std::str::from_utf8(&tail[..ascii_len])
                    && let Some(ver) = parse_dotted_triplet(text)
                {
                    return Some(ver);
                }
            }
        }
        pos += 1;
    }
    None
}

pub fn parse_kwin_version_output(output: &str) -> Option<String> {
    for line in output.lines() {
        for token in line.split_whitespace() {
            let trimmed = token.trim_matches(|c: char| !c.is_ascii_digit() && c != '.');
            if let Some(ver) = parse_dotted_triplet(trimmed) {
                return Some(ver);
            }
        }
    }
    None
}

fn detect_host_kwin_version() -> Option<String> {
    let output = std::process::Command::new("kwin_wayland")
        .arg("--version")
        .output()
        .ok()?;
    if !output.status.success() {
        return None;
    }
    let stdout = String::from_utf8_lossy(&output.stdout);
    parse_kwin_version_output(&stdout)
}

pub fn check_source_build_abi(
    component: &Value,
    install_dir: &Path,
    host_kwin_version: Option<&str>,
    problems: &mut Vec<String>,
) {
    let Some(abi_check) = component
        .get("source_build")
        .and_then(|sb| sb.get("abi_check"))
        .and_then(Value::as_object)
    else {
        return;
    };
    if abi_check.get("kind").and_then(Value::as_str) != Some("kwin-effect-plugin-factory") {
        return;
    }
    let Some(plugin_rel) = abi_check.get("plugin").and_then(Value::as_str) else {
        return;
    };
    let Ok(relative) = safe_relative_path(plugin_rel, "ABI plugin") else {
        return;
    };
    let Some(parent) = install_dir.parent() else {
        return;
    };
    let plugin_path = parent.join(relative);
    let Ok(meta) = fs::symlink_metadata(&plugin_path) else {
        return;
    };
    if meta.file_type().is_symlink() || !meta.is_file() {
        return;
    }
    let Some(host_version) = host_kwin_version else {
        return;
    };
    let Ok(bytes) = fs::read(&plugin_path) else {
        return;
    };
    let Some(built_version) = parse_kwin_effect_factory_version(&bytes) else {
        return;
    };
    if built_version != host_version {
        let label = plugin_path
            .file_name()
            .and_then(|name| name.to_str())
            .unwrap_or(plugin_rel);
        problems.push(format!(
            "KWin ABI mismatch for binary {label}: built for {built_version}, installed KWin is {host_version}"
        ));
    }
}

pub fn inspect_installed_app_cached(
    component: &Value,
    cpu: &str,
    installed: &InstalledEntry,
    install_dir: &Path,
    data_home: &Path,
    asset_digests: Option<&BTreeMap<String, String>>,
    mut digest_cache: Option<&mut BTreeMap<PathBuf, FileStatDigest>>,
) -> Result<InstalledAppHealth, String> {
    let id = component
        .get("id")
        .and_then(Value::as_str)
        .ok_or_else(|| "release manifest component missing id".to_owned())?
        .to_owned();
    let selected = component_for_installed(component, &installed.version);
    let mut problems = Vec::new();
    for target in expected_targets(&selected, cpu, &installed.version, install_dir, data_home)? {
        if !check_parent_paths(&target, install_dir, data_home, &mut problems) {
            continue;
        }
        match target.kind {
            ExpectedKind::File { executable, mode } => {
                let meta = match fs::symlink_metadata(&target.path) {
                    Ok(meta) => meta,
                    Err(err) if err.kind() == std::io::ErrorKind::NotFound => {
                        problems.push(format!(
                            "{} is missing: {}",
                            target.label,
                            target.path.display()
                        ));
                        continue;
                    }
                    Err(err) => {
                        problems.push(format!(
                            "{} is unreadable ({}): {err}",
                            target.label,
                            target.path.display()
                        ));
                        continue;
                    }
                };
                if meta.file_type().is_symlink() {
                    problems.push(format!(
                        "{} is a symlink: {}",
                        target.label,
                        target.path.display()
                    ));
                    continue;
                }
                if !meta.is_file() {
                    problems.push(format!(
                        "{} is not a regular file: {}",
                        target.label,
                        target.path.display()
                    ));
                    continue;
                }
                if meta.len() == 0 {
                    problems.push(format!(
                        "{} is empty: {}",
                        target.label,
                        target.path.display()
                    ));
                }
                let file_mode = meta.permissions().mode() & 0o777;
                if executable && file_mode & 0o111 == 0 {
                    problems.push(format!(
                        "{} is not executable: {}",
                        target.label,
                        target.path.display()
                    ));
                }
                if file_mode != mode {
                    problems.push(format!(
                        "{} has unexpected permissions {file_mode:o}: {}",
                        target.label,
                        target.path.display()
                    ));
                }
                verify_file_digest(
                    &target.path,
                    &meta,
                    target.asset_name.as_deref(),
                    asset_digests,
                    &target.label,
                    digest_cache.as_deref_mut(),
                    &mut problems,
                );
            }
            ExpectedKind::Dir => {
                inspect_tree(&target.path, &target.label, target.label.starts_with("plasmoid bundle"), &mut problems);
                if target.label.starts_with("plasmoid bundle") {
                    inspect_bundle_roots(&selected, &target.path, &target.label, &mut problems);
                }
            }
        }
    }
    if selected
        .get("source_build")
        .and_then(|sb| sb.get("abi_check"))
        .is_some()
    {
        let host_kwin = detect_host_kwin_version();
        check_source_build_abi(&selected, install_dir, host_kwin.as_deref(), &mut problems);
    }
    Ok(InstalledAppHealth {
        app_id: id,
        problems,
    })
}

pub fn inspect_installed_app(
    component: &Value,
    cpu: &str,
    installed: &InstalledEntry,
    install_dir: &Path,
    data_home: &Path,
    asset_digests: Option<&BTreeMap<String, String>>,
) -> Result<InstalledAppHealth, String> {
    inspect_installed_app_cached(
        component,
        cpu,
        installed,
        install_dir,
        data_home,
        asset_digests,
        None,
    )
}

pub struct InstalledAppsInspection<'a> {
    pub manifest: &'a Value,
    pub installed: &'a BTreeMap<String, InstalledEntry>,
    pub dev_builds: &'a BTreeSet<String>,
    pub cpu: &'a str,
    pub repo: &'a str,
    pub install_dir: &'a Path,
    pub data_home: &'a Path,
    pub asset_digests: &'a BTreeMap<String, crate::manifest::ReleaseAssetDigestSet>,
}

pub fn inspect_installed_apps_cached(
    inspection: InstalledAppsInspection<'_>,
    mut digest_cache: Option<&mut BTreeMap<PathBuf, FileStatDigest>>,
) -> Vec<InstalledAppHealth> {
    let InstalledAppsInspection {
        manifest,
        installed,
        dev_builds,
        cpu,
        repo,
        install_dir,
        data_home,
        asset_digests,
    } = inspection;
    let components = component_index(manifest);
    let mut issues = Vec::new();
    for component in installable_components(manifest) {
        let Some(id) = component.get("id").and_then(Value::as_str) else {
            continue;
        };
        if dev_builds.contains(id) {
            continue;
        }
        let Some(entry) = installed.get(id) else {
            continue;
        };
        if entry.repo != repo {
            continue;
        }
        let digest_set = asset_digests
            .get(id)
            .filter(|set| set.version == entry.version && entry.cpu == cpu)
            .map(|set| &set.digests);
        let result = inspect_installed_app_cached(
            &components[id],
            cpu,
            entry,
            install_dir,
            data_home,
            digest_set,
            digest_cache.as_deref_mut(),
        );
        match result {
            Ok(health) if !health.is_healthy() => issues.push(health),
            Ok(_) => {}
            Err(err) => issues.push(InstalledAppHealth {
                app_id: id.to_owned(),
                problems: vec![err],
            }),
        }
    }
    issues
}

pub fn inspect_installed_apps(inspection: InstalledAppsInspection<'_>) -> Vec<InstalledAppHealth> {
    inspect_installed_apps_cached(inspection, None)
}

fn quarantine_root(data_home: &Path) -> Result<PathBuf, String> {
    let launcher_dir = data_home.join(CONFIG_DIRECTORY);
    if fs::symlink_metadata(&launcher_dir)
        .is_ok_and(|meta| meta.file_type().is_symlink() || !meta.is_dir())
    {
        return Err(format!(
            "installer data directory is not a real directory: {}",
            launcher_dir.display()
        ));
    }
    let backup_root = launcher_dir.join("backups/app-repair");
    for part in ["backups", "app-repair"] {
        let candidate = launcher_dir.join(part);
        if fs::symlink_metadata(&candidate)
            .is_ok_and(|meta| meta.file_type().is_symlink() || !meta.is_dir())
        {
            return Err(format!(
                "repair backup path is not a real directory: {}",
                candidate.display()
            ));
        }
    }
    fs::create_dir_all(&backup_root)
        .map_err(|e| format!("could not create repair backup dir: {e}"))?;
    let _ = fs::set_permissions(&backup_root, fs::Permissions::from_mode(0o700));
    Ok(backup_root)
}

fn quarantine_path(data_home: &Path, path: &Path) -> Result<Option<PathBuf>, String> {
    if let Err(err) = fs::symlink_metadata(path) {
        if err.kind() == std::io::ErrorKind::NotFound {
            return Ok(None);
        }
        return Err(format!("could not inspect {}: {err}", path.display()));
    }
    let backup_root = quarantine_root(data_home)?;
    let name = path
        .file_name()
        .and_then(|value| value.to_str())
        .filter(|value| !value.is_empty())
        .unwrap_or("path");
    let pid = std::process::id();
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_nanos())
        .unwrap_or(0);
    let mut backup = None;
    for _ in 0..64 {
        let seq = REPAIR_BACKUP_COUNTER.fetch_add(1, Ordering::Relaxed);
        let candidate = backup_root.join(format!("{name}-{pid}-{nanos}-{seq}"));
        if fs::symlink_metadata(&candidate).is_ok() {
            continue;
        }
        match fs::rename(path, &candidate) {
            Ok(()) => {
                if let Some(parent) = path.parent() {
                    let _ = sync_dir(parent);
                }
                backup = Some(candidate);
                break;
            }
            Err(err) if err.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(err) => {
                return Err(format!(
                    "could not quarantine damaged path {}: {err}",
                    path.display()
                ));
            }
        }
    }
    let Some(backup) = backup else {
        return Err(format!(
            "could not allocate repair backup for {}",
            path.display()
        ));
    };
    Ok(Some(backup))
}

fn has_unexpected_tree_symlink(root: &Path, allow_managed_common_ui_link: bool) -> bool {
    let mut stack = vec![root.to_path_buf()];
    while let Some(dir) = stack.pop() {
        let Ok(entries) = fs::read_dir(&dir) else {
            return true;
        };
        for entry in entries.flatten() {
            let path = entry.path();
            let Ok(meta) = fs::symlink_metadata(&path) else {
                return true;
            };
            if meta.file_type().is_symlink() {
                if allow_managed_common_ui_link && is_managed_common_ui_link(&path, root) {
                    continue;
                }
                return true;
            }
            if meta.is_dir() {
                stack.push(path);
            } else if !meta.is_file() {
                return true;
            }
        }
    }
    false
}

/// Move damaged or conflicting app-owned paths aside so `app_release.py` can
/// install a clean replacement without writing through symlinks or over
/// unexpected destination types.
pub fn prepare_app_repair(
    component: &Value,
    cpu: &str,
    installed_version: &str,
    install_dir: &Path,
    data_home: &Path,
) -> Result<Vec<PathBuf>, String> {
    let selected = component_for_installed(component, installed_version);
    let targets = expected_targets(&selected, cpu, installed_version, install_dir, data_home)?;
    let mut moved = Vec::new();
    for target in targets {
        let base = target_base(&target.path, install_dir, data_home);
        if let Some(parents) = relative_parents(base, &target.path) {
            for parent in parents {
                if parent == install_dir || parent == data_home {
                    continue;
                }
                let Ok(meta) = fs::symlink_metadata(&parent) else {
                    continue;
                };
                if meta.file_type().is_symlink() || !meta.is_dir() {
                    if let Some(backup) = quarantine_path(data_home, &parent)? {
                        moved.push(backup);
                    }
                    break;
                }
            }
        }
        let Ok(meta) = fs::symlink_metadata(&target.path) else {
            continue;
        };
        let conflicting = match target.kind {
            ExpectedKind::File { .. } => {
                meta.file_type().is_symlink() || !meta.is_file()
            }
            ExpectedKind::Dir => {
                meta.file_type().is_symlink()
                    || !meta.is_dir()
                    || has_unexpected_tree_symlink(
                        &target.path,
                        target.label.starts_with("plasmoid bundle"),
                    )
            }
        };
        if conflicting
            && let Some(backup) = quarantine_path(data_home, &target.path)?
        {
            moved.push(backup);
        }
    }
    Ok(moved)
}
