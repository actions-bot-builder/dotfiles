use crate::config::{CONFIG_DIRECTORY, installed_state_path, read_versioned_registry, write_versioned_registry};
use crate::manifest::{component_index, read_installed_state, safe_relative_path};
use crate::{hex_encode, is_sha256_hex, sha256_file};
use serde_json::{Map, Value, json};
use sha2::{Digest, Sha256};
use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

static PLASMOID_BACKUP_COUNTER: AtomicU64 = AtomicU64::new(0);

pub const PLASMOID_FINGERPRINTS_FILENAME: &str = "plasmoid-fingerprints.json";

#[derive(Debug, Clone)]
pub struct PlasmoidStatus {
    pub healthy: bool,
    pub auto_fixable: bool,
    pub missing: Vec<String>,
    pub broken: Vec<String>,
    pub stale_links: Vec<String>,
    pub content_changed: Vec<String>,
    pub conflicts: Vec<String>,
    pub foreign_package_roots: Vec<PathBuf>,
    pub summary: String,
}

#[derive(Debug, Clone)]
pub struct PlasmoidSetupResult {
    pub message: String,
    pub updated: bool,
    pub migration_needs_plasmashell_stop: bool,
}

pub fn plasmoid_source_roots(apps_root: &Path, data_home: &Path, manifest: Option<&Value>) -> Vec<PathBuf> {
    let mut roots = Vec::new();
    let owned_manifest;
    let manifest_ref = match manifest {
        Some(m) => Some(m),
        None => {
            let candidates = [
                data_home.join(CONFIG_DIRECTORY).join("release-components.json"),
                apps_root.join("release-components.json"),
            ];
            owned_manifest = candidates
                .iter()
                .find_map(|p| crate::manifest::load_manifest(p).ok());
            owned_manifest.as_ref()
        }
    };
    if let Some(m) = manifest_ref
        && let Ok(installed) = read_installed_state(&installed_state_path(data_home))
    {
        let comps = component_index(m);
        for id in installed.keys() {
            let Some(install) = comps
                .get(id)
                .and_then(|c| c.get("plasmoid_bundle"))
                .and_then(|b| b.get("install"))
                .and_then(Value::as_str)
            else {
                continue;
            };
            if let Ok(rel) = safe_relative_path(install, "plasmoid bundle") {
                let root = data_home.join(rel);
                if root.is_dir() && !fs::symlink_metadata(&root).is_ok_and(|m| m.file_type().is_symlink()) && !roots.contains(&root) {
                    roots.push(root);
                }
            }
        }
    }
    if apps_root.is_dir() && !roots.contains(&apps_root.to_path_buf()) {
        roots.push(apps_root.to_path_buf());
    }
    roots
}

pub fn plasmoid_fingerprint(source: &Path) -> Result<String, String> {
    fn walk(root: &Path, dir: &Path, entries: &mut Vec<PathBuf>) {
        let Ok(rd) = fs::read_dir(dir) else {
            return;
        };
        for item in rd.flatten() {
            let path = item.path();
            let rel = path.strip_prefix(root).unwrap_or(&path);
            let ignored = rel.components().any(|c| {
                matches!(
                    c.as_os_str().to_str(),
                    Some("__pycache__" | ".git" | "build" | "target" | "tests")
                )
            });
            if ignored {
                continue;
            }
            let Ok(meta) = fs::symlink_metadata(&path) else {
                continue;
            };
            if meta.file_type().is_symlink() {
                entries.push(path);
            } else if meta.is_dir() {
                walk(root, &path, entries);
            } else if meta.is_file() {
                let name = path.file_name().and_then(|s| s.to_str()).unwrap_or("");
                let ext = path.extension().and_then(|s| s.to_str()).map(|s| s.to_ascii_lowercase());
                if name.ends_with('~')
                    || matches!(ext.as_deref(), Some("pyc" | "pyo" | "tmp" | "swp"))
                {
                    continue;
                }
                entries.push(path);
            }
        }
    }

    let mut entries = Vec::new();
    walk(source, source, &mut entries);
    entries.sort_by(|a, b| {
        let ra = a.strip_prefix(source).unwrap_or(a).to_string_lossy();
        let rb = b.strip_prefix(source).unwrap_or(b).to_string_lossy();
        ra.cmp(&rb)
    });
    let mut hasher = Sha256::new();
    for path in entries {
        let rel = path
            .strip_prefix(source)
            .unwrap_or(&path)
            .to_string_lossy()
            .replace('\\', "/");
        let meta = fs::symlink_metadata(&path)
            .map_err(|e| format!("could not stat Plasma widget file {}: {e}", path.display()))?;
        if meta.file_type().is_symlink() {
            let target = fs::read_link(&path)
                .map_err(|e| format!("could not read symlink {}: {e}", path.display()))?
                .to_string_lossy()
                .into_owned();
            hasher.update(b"L");
            hasher.update((rel.len() as u64).to_be_bytes());
            hasher.update(rel.as_bytes());
            hasher.update((target.len() as u64).to_be_bytes());
            hasher.update(target.as_bytes());
        } else if meta.is_file() {
            let file_hash = sha256_file(&path)
                .map_err(|e| format!("could not fingerprint Plasma widget file {}: {e}", path.display()))?;
            let raw_digest: Vec<u8> = (0..file_hash.len())
                .step_by(2)
                .filter_map(|i| u8::from_str_radix(&file_hash[i..i + 2], 16).ok())
                .collect();
            hasher.update(b"F");
            hasher.update((rel.len() as u64).to_be_bytes());
            hasher.update(rel.as_bytes());
            hasher.update((meta.len()).to_be_bytes());
            hasher.update(&raw_digest);
        }
    }
    Ok(hex_encode(&hasher.finalize()[..]))
}

fn read_fingerprints(data_home: &Path) -> (BTreeMap<String, String>, bool) {
    let path = data_home.join(CONFIG_DIRECTORY).join(PLASMOID_FINGERPRINTS_FILENAME);
    let (doc, val, writable) = read_versioned_registry(&path, "plasmoids");
    let Some(Value::Object(map)) = val else {
        return (BTreeMap::new(), writable && doc.is_empty());
    };
    let mut out = BTreeMap::new();
    for (k, v) in map {
        if let Some(s) = v.as_str()
            && is_sha256_hex(s)
        {
            out.insert(k, s.to_owned());
        }
    }
    (out, writable)
}

struct SetupSymlinksRequest<'a> {
    apps_root: &'a Path,
    source_roots: &'a [PathBuf],
    data_home: &'a Path,
    config_home: &'a Path,
    replace_foreign_roots: &'a [PathBuf],
    dry_run: bool,
    report_conflicts: bool,
    check_sdk: bool,
}

fn run_setup_symlinks_json(request: SetupSymlinksRequest<'_>) -> Result<Value, String> {
    let SetupSymlinksRequest {
        apps_root,
        source_roots,
        data_home,
        config_home,
        replace_foreign_roots,
        dry_run,
        report_conflicts,
        check_sdk,
    } = request;
    let script = apps_root.join("scripts/setup_symlinks.py");
    if !script.is_file() {
        return Err("setup-symlinks helper is missing from the app checkout".to_owned());
    }
    let payload = json!({
        "script": script,
        "roots": source_roots,
        "data_home": data_home,
        "config_home": config_home,
        "replace_foreign_roots": replace_foreign_roots,
        "dry_run": dry_run,
        "report_conflicts": report_conflicts,
        "check_sdk": check_sdk,
    });
    let bridge = r#"
import importlib.util, json, sys
from pathlib import Path
req = json.loads(sys.stdin.read())
spec = importlib.util.spec_from_file_location("commonui_setup_symlinks", req["script"])
mod = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = mod
spec.loader.exec_module(mod)
roots = [Path(p) for p in req["roots"]]
packages = {}
for root in roots:
    for pkg in mod.discover_plasmoid_packages(root):
        if pkg.name not in packages and not pkg.has_installer:
            packages[pkg.name] = str(pkg.source)
try:
    report = mod.setup_symlinks_for_roots(
        roots,
        data_home=Path(req["data_home"]),
        config_home=Path(req["config_home"]),
        kinds=("plasmoids",),
        dry_run=req["dry_run"],
        replace_foreign_roots=tuple(Path(p) for p in req["replace_foreign_roots"]),
        report_conflicts=req["report_conflicts"],
        check_sdk=req.get("check_sdk", True),
    )
    print(json.dumps({
        "ok": True,
        "packages": packages,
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
        .stdin(std::process::Stdio::piped())
        .stdout(std::process::Stdio::piped())
        .stderr(std::process::Stdio::piped())
        .spawn()
        .and_then(|mut child| {
            use std::io::Write;
            if let Some(mut stdin) = child.stdin.take() {
                let _ = stdin.write_all(payload.to_string().as_bytes());
            }
            child.wait_with_output()
        })
        .map_err(|e| format!("failed to run setup_symlinks helper: {e}"))?;
    if !output.status.success() {
        return Err(String::from_utf8_lossy(&output.stderr).trim().to_owned());
    }
    serde_json::from_slice(&output.stdout)
        .map_err(|e| format!("invalid JSON from setup_symlinks helper: {e}"))
}

fn current_fingerprints(packages: &BTreeMap<String, String>, source_roots: &[PathBuf]) -> Result<BTreeMap<String, String>, String> {
    let mut sdk_reqs = BTreeSet::new();
    for root in source_roots {
        let marker = root.join("commonui-sdk.required");
        if let Ok(meta) = fs::symlink_metadata(&marker) {
            if meta.file_type().is_symlink() {
                return Err(format!("invalid CommonUI SDK marker: {}", marker.display()));
            }
            if meta.is_file() {
                let text = fs::read_to_string(&marker).unwrap_or_default();
                sdk_reqs.insert(text.trim().to_owned());
            }
        }
    }
    let mut out = BTreeMap::new();
    for (name, src) in packages {
        let mut fp = plasmoid_fingerprint(Path::new(src))?;
        if !sdk_reqs.is_empty() {
            let mut h = Sha256::new();
            let raw: Vec<u8> = (0..fp.len())
                .step_by(2)
                .filter_map(|i| u8::from_str_radix(&fp[i..i + 2], 16).ok())
                .collect();
            h.update(&raw);
            h.update(b"\0commonui-sdk.required\0");
            for req in &sdk_reqs {
                h.update((req.len() as u64).to_be_bytes());
                h.update(req.as_bytes());
            }
            fp = hex_encode(&h.finalize()[..]);
        }
        out.insert(name.clone(), fp);
    }
    Ok(out)
}

pub fn inspect_plasmoids(
    apps_root: &Path,
    data_home: &Path,
    config_home: &Path,
    replace_foreign_roots: &[PathBuf],
    manifest: Option<&Value>,
) -> Result<PlasmoidStatus, String> {
    let mut roots = plasmoid_source_roots(apps_root, data_home, manifest);
    for extra in replace_foreign_roots {
        if extra.join("plasmoids").is_dir() && !roots.contains(extra) {
            roots.push(extra.clone());
        }
    }
    let (prev_fp, fp_writable) = read_fingerprints(data_home);
    let res = run_setup_symlinks_json(SetupSymlinksRequest {
        apps_root,
        source_roots: &roots,
        data_home,
        config_home,
        replace_foreign_roots,
        dry_run: true,
        report_conflicts: true,
        check_sdk: false,
    })?;
    if res.get("ok").and_then(Value::as_bool) != Some(true) {
        return Err(res.get("error").and_then(Value::as_str).unwrap_or("plasmoid inspection failed").to_owned());
    }
    let packages: BTreeMap<String, String> = res
        .get("packages")
        .and_then(Value::as_object)
        .map(|m| m.iter().filter_map(|(k, v)| Some((k.clone(), v.as_str()?.to_owned()))).collect())
        .unwrap_or_default();
    let fps = current_fingerprints(&packages, &roots)?;
    let plasmoids_dir = data_home.join("plasma/plasmoids");
    let mut missing = Vec::new();
    let mut broken = Vec::new();
    let mut stale_links = Vec::new();
    let mut content_changed = Vec::new();
    let mut conflicts = Vec::new();
    let mut foreign_roots = Vec::new();

    let mut outcome_by_dest = BTreeMap::new();
    if let Some(outcomes) = res.get("outcomes").and_then(Value::as_array) {
        for o in outcomes {
            if let (Some(dest), Some(status)) = (
                o.get("dest").and_then(Value::as_str),
                o.get("status").and_then(Value::as_str),
            ) {
                outcome_by_dest.insert(dest.to_owned(), status.to_owned());
            }
        }
    }

    for (name, src) in &packages {
        let dest = plasmoids_dir.join(name);
        let Ok(meta) = fs::symlink_metadata(&dest) else {
            missing.push(name.clone());
            continue;
        };
        if meta.file_type().is_symlink() && !dest.exists() {
            broken.push(name.clone());
            continue;
        }
        if !meta.file_type().is_symlink() {
            conflicts.push(name.clone());
            continue;
        }
        let resolved_dest = fs::canonicalize(&dest).unwrap_or_else(|_| dest.clone());
        let resolved_src = fs::canonicalize(src).unwrap_or_else(|_| PathBuf::from(src));
        if resolved_dest != resolved_src {
            let status = outcome_by_dest.get(dest.to_string_lossy().as_ref()).map(String::as_str);
            if matches!(status, Some("would-relink" | "would-migrate")) {
                stale_links.push(name.clone());
            } else {
                conflicts.push(name.clone());
                let meta_path = resolved_dest.join("metadata.json");
                if let Ok(text) = fs::read_to_string(&meta_path)
                    && let Ok(val) = serde_json::from_str::<Value>(&text)
                    && val.get("KPlugin").and_then(|k| k.get("Id")).and_then(Value::as_str) == Some(name.as_str())
                {
                    let root_cand = if resolved_dest.parent().and_then(Path::file_name).and_then(|s| s.to_str()) == Some("plasmoids") {
                        resolved_dest.parent().and_then(Path::parent).map(Path::to_path_buf)
                    } else {
                        resolved_dest.parent().map(Path::to_path_buf)
                    };
                    if let Some(rc) = root_cand && !foreign_roots.contains(&rc) {
                        foreign_roots.push(rc);
                    }
                }
            }
            continue;
        }
        if prev_fp.get(name) != fps.get(name) {
            content_changed.push(name.clone());
        }
    }

    let changed_statuses = [
        "linked",
        "relinked",
        "migrated",
        "installed",
        "removed",
        "would-link",
        "would-relink",
        "would-migrate",
        "would-install",
        "would-remove",
    ];
    let mut other_updates = false;
    let mut outcome_warnings = Vec::new();
    if let Some(outcomes) = res.get("outcomes").and_then(Value::as_array) {
        for o in outcomes {
            let kind = o.get("kind").and_then(Value::as_str).unwrap_or("");
            let status = o.get("status").and_then(Value::as_str).unwrap_or("");
            let detail = o.get("detail").and_then(Value::as_str).unwrap_or("");
            if !detail.is_empty() && !detail.contains("package installer skipped") {
                outcome_warnings.push(detail.to_owned());
            }
            if kind == "plasmoid" {
                continue;
            }
            if changed_statuses.contains(&status) {
                other_updates = true;
            } else if status == "conflict"
                && let Some(name) = o
                    .get("dest")
                    .and_then(Value::as_str)
                    .and_then(|d| Path::new(d).file_name().and_then(|n| n.to_str()))
                && !conflicts.iter().any(|c| c == name)
            {
                conflicts.push(name.to_owned());
            }
        }
    }
    if let Some(warnings_arr) = res.get("warnings").and_then(Value::as_array) {
        for w in warnings_arr.iter().filter_map(Value::as_str) {
            if !w.contains("package installer skipped") && !outcome_warnings.iter().any(|e| e == w) {
                outcome_warnings.push(w.to_owned());
            }
        }
    }

    let auto_fixable = !missing.is_empty()
        || !broken.is_empty()
        || !stale_links.is_empty()
        || !content_changed.is_empty()
        || other_updates;
    let healthy = !auto_fixable && conflicts.is_empty() && outcome_warnings.is_empty() && fp_writable;
    let mut parts = Vec::new();
    if !missing.is_empty() {
        parts.push(format!("missing: {}", missing.join(", ")));
    }
    if !broken.is_empty() {
        parts.push(format!("broken links: {}", broken.join(", ")));
    }
    let outdated: Vec<&str> = stale_links.iter().chain(content_changed.iter()).map(String::as_str).collect();
    if !outdated.is_empty() {
        parts.push(format!("out of date: {}", outdated.join(", ")));
    } else if other_updates {
        parts.push("stale or shared QML links need updating".to_owned());
    }
    if !conflicts.is_empty() {
        parts.push(format!("conflicts: {}", conflicts.join(", ")));
    }
    if !fp_writable {
        parts.push("plasmoid fingerprint registry is unreadable or newer".to_owned());
    }
    if !outcome_warnings.is_empty() && conflicts.is_empty() {
        parts.push(outcome_warnings.join("; "));
    }
    let summary = if healthy {
        "Plasma widgets are up to date.".to_owned()
    } else {
        format!("Plasma widgets need attention — {}.", parts.join("; "))
    };
    Ok(PlasmoidStatus {
        healthy,
        auto_fixable,
        missing,
        broken,
        stale_links,
        content_changed,
        conflicts,
        foreign_package_roots: foreign_roots,
        summary,
    })
}

fn unlink_broken_plasmoid_links(source_roots: &[PathBuf], data_home: &Path) -> Vec<String> {
    let plasmoids_dir = data_home.join("plasma/plasmoids");
    let mut healed = BTreeSet::new();
    let mut candidate_roots = Vec::new();
    for root in source_roots {
        candidate_roots.push(root.join("plasmoids"));
        if let Ok(entries) = fs::read_dir(root) {
            for entry in entries.flatten() {
                let p = entry.path().join("plasmoids");
                if p.is_dir() && !fs::symlink_metadata(&p).is_ok_and(|m| m.file_type().is_symlink()) {
                    candidate_roots.push(p);
                }
            }
        }
    }
    for pr in candidate_roots {
        let Ok(entries) = fs::read_dir(&pr) else {
            continue;
        };
        for entry in entries.flatten() {
            let pkg_dir = entry.path();
            let Some(name) = pkg_dir.file_name().and_then(|n| n.to_str()) else {
                continue;
            };
            if matches!(name, "common" | "common-ui") || name.starts_with('.') {
                continue;
            }
            let Ok(pmeta) = fs::symlink_metadata(&pkg_dir) else {
                continue;
            };
            if pmeta.file_type().is_symlink() || !pmeta.is_dir() {
                continue;
            }
            if !pkg_dir.join("metadata.json").is_file() || pkg_dir.join("install.sh").is_file() {
                continue;
            }
            let dest = plasmoids_dir.join(name);
            if fs::symlink_metadata(&dest).is_ok_and(|m| m.file_type().is_symlink())
                && !dest.exists()
                && fs::remove_file(&dest).is_ok()
            {
                healed.insert(name.to_owned());
            }
        }
    }
    healed.into_iter().collect()
}

/// Move conflicting widget destination entries into a recovery directory so the
/// next setup pass can install clean links. Returns human-readable move notes.
pub fn quarantine_plasmoid_conflicts(data_home: &Path, conflicts: &[String]) -> Vec<String> {
    if conflicts.is_empty() {
        return Vec::new();
    }
    let launcher_dir = data_home.join(CONFIG_DIRECTORY);
    let backup_root = launcher_dir.join("backups/plasmoids");
    let safe_real_dir = |path: &Path| {
        !fs::symlink_metadata(path)
            .is_ok_and(|meta| meta.file_type().is_symlink() || !meta.is_dir())
    };
    if !safe_real_dir(&launcher_dir)
        && fs::symlink_metadata(&launcher_dir).is_ok()
    {
        return Vec::new();
    }
    for part in ["backups", "plasmoids"] {
        let candidate = launcher_dir.join(part);
        if fs::symlink_metadata(&candidate).is_ok() && !safe_real_dir(&candidate) {
            return Vec::new();
        }
    }
    if fs::create_dir_all(&backup_root).is_err() {
        return Vec::new();
    }
    let _ = fs::set_permissions(&backup_root, fs::Permissions::from_mode(0o700));
    let plasmoids_dir = data_home.join("plasma/plasmoids");
    let mut moved = Vec::new();
    let pid = std::process::id();
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_nanos())
        .unwrap_or(0);
    for name in conflicts {
        if name.is_empty()
            || name == "."
            || name == ".."
            || name.contains('/')
            || name.contains('\\')
            || name.contains('\0')
        {
            continue;
        }
        let dest = plasmoids_dir.join(name);
        if fs::symlink_metadata(&dest).is_err() {
            continue;
        }
        let mut backup = None;
        for _ in 0..64 {
            let seq = PLASMOID_BACKUP_COUNTER.fetch_add(1, Ordering::Relaxed);
            let candidate = backup_root.join(format!("{name}-{pid}-{nanos}-{seq}"));
            if fs::symlink_metadata(&candidate).is_ok() {
                continue;
            }
            match fs::rename(&dest, &candidate) {
                Ok(()) => {
                    backup = Some(candidate);
                    break;
                }
                Err(err) if err.kind() == std::io::ErrorKind::AlreadyExists => continue,
                Err(_) => break,
            }
        }
        if let Some(backup) = backup {
            moved.push(format!(
                "backed up conflicting {} to {}",
                name,
                backup.display()
            ));
        }
    }
    moved
}

pub fn setup_plasmoids(
    apps_root: &Path,
    data_home: &Path,
    config_home: &Path,
    dry_run: bool,
    replace_foreign_roots: &[PathBuf],
    manifest: Option<&Value>,
) -> Result<PlasmoidSetupResult, String> {
    let mut roots = plasmoid_source_roots(apps_root, data_home, manifest);
    for extra in replace_foreign_roots {
        if extra.join("plasmoids").is_dir() && !roots.contains(extra) {
            roots.push(extra.clone());
        }
    }
    let (prev_fp, fp_writable) = read_fingerprints(data_home);
    let broken_healed = if dry_run {
        Vec::new()
    } else {
        unlink_broken_plasmoid_links(&roots, data_home)
    };
    let mut res = run_setup_symlinks_json(SetupSymlinksRequest {
        apps_root,
        source_roots: &roots,
        data_home,
        config_home,
        replace_foreign_roots,
        dry_run,
        report_conflicts: false,
        check_sdk: !dry_run,
    })?;
    let mut shadow_healed = Vec::new();
    if res.get("ok").and_then(Value::as_bool) != Some(true) && !dry_run {
        let err = res
            .get("error")
            .and_then(Value::as_str)
            .unwrap_or("plasmoid setup failed")
            .to_owned();
        if err.contains("earlier QML import paths shadow the installed SDK") {
            shadow_healed = crate::self_update::quarantine_sdk_shadowing(&err, data_home)
                .map_err(|quarantine_err| {
                    format!("{err}; could not repair conflicting QML modules: {quarantine_err}")
                })?;
            res = run_setup_symlinks_json(SetupSymlinksRequest {
                apps_root,
                source_roots: &roots,
                data_home,
                config_home,
                replace_foreign_roots,
                dry_run,
                report_conflicts: false,
                check_sdk: !dry_run,
            })?;
        }
    }
    if res.get("ok").and_then(Value::as_bool) != Some(true) {
        let err = res.get("error").and_then(Value::as_str).unwrap_or("plasmoid setup failed");
        if err.starts_with("refusing to change runtime links:") {
            return Ok(PlasmoidSetupResult {
                message: format!("Plasma widgets blocked: {err}"),
                updated: false,
                migration_needs_plasmashell_stop: false,
            });
        }
        return Err(err.to_owned());
    }
    let packages: BTreeMap<String, String> = res
        .get("packages")
        .and_then(Value::as_object)
        .map(|m| m.iter().filter_map(|(k, v)| Some((k.clone(), v.as_str()?.to_owned()))).collect())
        .unwrap_or_default();
    let fps = current_fingerprints(&packages, &roots)?;
    let changed_fps: BTreeSet<String> = fps
        .iter()
        .filter(|(k, v)| prev_fp.get(*k) != Some(*v))
        .map(|(k, _)| k.clone())
        .collect();

    let mut changed_count = 0usize;
    let mut unchanged_count = 0usize;
    let mut needs_stop = false;
    let changed_statuses = [
        "linked", "relinked", "migrated", "installed",
        "removed", "would-link", "would-relink", "would-migrate", "would-install",
        "would-remove",
    ];
    if let Some(outcomes) = res.get("outcomes").and_then(Value::as_array) {
        for o in outcomes {
            let status = o.get("status").and_then(Value::as_str).unwrap_or("");
            let kind = o.get("kind").and_then(Value::as_str).unwrap_or("");
            let dest_name = o
                .get("dest")
                .and_then(Value::as_str)
                .and_then(|d| Path::new(d).file_name().and_then(|n| n.to_str()))
                .unwrap_or("");
            if status == "skipped-plasmashell-running" {
                needs_stop = true;
            }
            if changed_statuses.contains(&status) {
                changed_count += 1;
            } else if status == "unchanged" {
                if kind == "plasmoid" && changed_fps.contains(dest_name) {
                    changed_count += 1;
                } else {
                    unchanged_count += 1;
                }
            }
        }
    }
    let mut non_blocking_details = BTreeSet::new();
    let mut blocking_warnings = Vec::new();
    if let Some(outcomes) = res.get("outcomes").and_then(Value::as_array) {
        for o in outcomes {
            let kind = o.get("kind").and_then(Value::as_str).unwrap_or("");
            let status = o.get("status").and_then(Value::as_str).unwrap_or("");
            let detail = o.get("detail").and_then(Value::as_str).unwrap_or("");
            if detail.is_empty() {
                continue;
            }
            if kind == "plasma-config" && status == "skipped-symlink" {
                non_blocking_details.insert(detail.to_owned());
            } else if !detail.contains("package installer skipped") {
                blocking_warnings.push(detail.to_owned());
            }
        }
    }
    if let Some(warnings_arr) = res.get("warnings").and_then(Value::as_array) {
        for w in warnings_arr.iter().filter_map(Value::as_str) {
            if !w.contains("package installer skipped") && !non_blocking_details.contains(w) {
                blocking_warnings.push(w.to_owned());
            }
        }
    }
    if !dry_run && blocking_warnings.is_empty() && fp_writable {
        let map: Map<String, Value> = fps
            .iter()
            .map(|(k, v)| (k.clone(), Value::String(v.clone())))
            .collect();
        let path = data_home.join(CONFIG_DIRECTORY).join(PLASMOID_FINGERPRINTS_FILENAME);
        write_versioned_registry(&path, "plasmoids", Value::Object(map), 0o600);
    }
    let mut message = if changed_count > 0 && dry_run {
        format!("Plasma widgets: {changed_count} would update, {unchanged_count} unchanged.")
    } else if changed_count > 0 {
        format!("Plasma widgets: {changed_count} updated, {unchanged_count} unchanged.")
    } else {
        format!("Plasma widgets up to date ({unchanged_count} unchanged).")
    };
    if !broken_healed.is_empty() {
        message.push_str(&format!(" Repaired broken links: {}.", broken_healed.join(", ")));
    }
    if !shadow_healed.is_empty() {
        message.push_str(&format!(
            " Moved conflicting QML modules to backup: {}.",
            shadow_healed.join(", ")
        ));
    }
    Ok(PlasmoidSetupResult {
        message,
        updated: (changed_count > 0 || !broken_healed.is_empty() || !shadow_healed.is_empty()) && !dry_run,
        migration_needs_plasmashell_stop: needs_stop,
    })
}
