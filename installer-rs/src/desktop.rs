use crate::config::{CONFIG_DIRECTORY, config_path, load_config, read_versioned_registry, write_versioned_registry, xdg_data_home};
use crate::manifest::{
    InstalledEntry, component_index, component_requires_sync_repo, runtime_environment,
    safe_relative_path,
};
use crate::{atomic_write_if_changed, is_valid_component_id, is_valid_desktop_env_name, is_valid_env_name, is_valid_repo, which};
use serde_json::{Value, json};
use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::io::IsTerminal;
use std::os::unix::process::CommandExt;
use std::path::{Component, Path, PathBuf};
use std::process::Command;

pub const GATE_SCRIPT_FILENAME: &str = "dotfiles_sync_gate.py";

pub fn shlex_split(input: &str) -> Result<Vec<String>, String> {
    let mut tokens = Vec::new();
    let mut current = String::new();
    let mut in_token = false;
    let mut chars = input.chars().peekable();
    while let Some(ch) = chars.next() {
        match ch {
            '\'' => {
                in_token = true;
                let mut closed = false;
                for c in chars.by_ref() {
                    if c == '\'' {
                        closed = true;
                        break;
                    }
                    current.push(c);
                }
                if !closed {
                    return Err("desktop entry has an invalid Exec line".to_owned());
                }
            }
            '"' => {
                in_token = true;
                let mut closed = false;
                while let Some(c) = chars.next() {
                    if c == '\\' {
                        match chars.peek().copied() {
                            Some(next @ ('"' | '\\' | '$' | '`' | '\n')) => {
                                chars.next();
                                if next != '\n' {
                                    current.push(next);
                                }
                            }
                            _ => current.push('\\'),
                        }
                    } else if c == '"' {
                        closed = true;
                        break;
                    } else {
                        current.push(c);
                    }
                }
                if !closed {
                    return Err("desktop entry has an invalid Exec line".to_owned());
                }
            }
            '\\' => {
                if let Some(next) = chars.next() {
                    if next != '\n' {
                        in_token = true;
                        current.push(next);
                    }
                } else {
                    return Err("desktop entry has an invalid Exec line".to_owned());
                }
            }
            c if c.is_ascii_whitespace() => {
                if in_token {
                    tokens.push(std::mem::take(&mut current));
                    in_token = false;
                }
            }
            c => {
                in_token = true;
                current.push(c);
            }
        }
    }
    if in_token {
        tokens.push(current);
    }
    Ok(tokens)
}

pub fn shell_quote(value: &str) -> String {
    if !value.is_empty()
        && value
            .bytes()
            .all(|b| matches!(b, b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'_' | b'.' | b'-' | b'/' | b'=' | b':'))
    {
        return value.to_owned();
    }
    format!("'{}'", value.replace('\'', "'\"'\"'"))
}

pub fn parse_desktop_exec(value: &str) -> Result<(String, Vec<String>, Vec<String>), String> {
    let tokens = shlex_split(value)?;
    if tokens.is_empty() {
        return Err("desktop entry has an empty Exec line".to_owned());
    }
    let mut index = usize::from(
        Path::new(&tokens[0]).file_name().and_then(|n| n.to_str()) == Some("env"),
    );
    let mut env = Vec::new();
    while index < tokens.len() && tokens[index].contains('=') && !tokens[index].starts_with('/') {
        let Some((name, _)) = tokens[index].split_once('=') else {
            break;
        };
        if !is_valid_desktop_env_name(name) {
            break;
        }
        env.push(tokens[index].clone());
        index += 1;
    }
    if index >= tokens.len() {
        return Err("desktop entry Exec line has no executable".to_owned());
    }
    Ok((tokens[index].clone(), tokens[index + 1..].to_vec(), env))
}

pub fn desktop_command(value: &str) -> Result<(String, Vec<String>, Vec<String>, bool), String> {
    let (exe, args, env) = parse_desktop_exec(value)?;
    if Path::new(&exe).file_name().and_then(|n| n.to_str()) == Some("dotfiles-sync-gate") {
        if args.len() < 4 || args[0] != "--app" || args[2] != "--" {
            return Err("desktop entry has an invalid dotfiles-sync-gate command".to_owned());
        }
        return Ok((args[3].clone(), args[4..].to_vec(), env, true));
    }
    Ok((exe, args, env, false))
}

fn desktop_quote(value: &str) -> String {
    let escaped = value
        .replace('\\', "\\\\")
        .replace('"', "\\\"")
        .replace('`', "\\`")
        .replace('$', "\\$");
    format!("\"{escaped}\"")
}

fn desktop_exec_argument(value: &str) -> String {
    if matches!(value, "%f" | "%F" | "%u" | "%U" | "%i" | "%c" | "%k") {
        value.to_owned()
    } else {
        desktop_quote(value)
    }
}

pub fn rewrite_desktop(
    contents: &str,
    wrapper: &Path,
    component_id: &str,
    desktop_name: &str,
    icon_name: Option<&str>,
) -> Result<String, String> {
    let mut group = String::new();
    let mut rewritten = Vec::new();
    let mut has_exec = false;
    for line in contents.lines() {
        let stripped = line.trim();
        if stripped.starts_with('[') && stripped.ends_with(']') {
            group = stripped.to_owned();
        }
        if group == "[Desktop Entry]" && let Some(exec_val) = stripped.strip_prefix("Exec=") {
            let (_, args, _, _) = desktop_command(exec_val)?;
            let mut line_out = format!("Exec={}", desktop_quote(&wrapper.to_string_lossy()));
            if !args.is_empty() {
                line_out.push(' ');
                line_out.push_str(
                    &args
                        .iter()
                        .map(|a| desktop_exec_argument(a))
                        .collect::<Vec<_>>()
                        .join(" "),
                );
            }
            rewritten.push(line_out);
            has_exec = true;
            continue;
        }
        if group == "[Desktop Entry]" && stripped.starts_with("TryExec=") {
            rewritten.push(format!("TryExec={}", desktop_quote(&wrapper.to_string_lossy())));
            continue;
        }
        if let Some(icon) = icon_name
            && group == "[Desktop Entry]"
            && stripped.starts_with("Icon=")
        {
            rewritten.push(format!("Icon={icon}"));
            continue;
        }
        rewritten.push(line.to_owned());
    }
    if !has_exec {
        return Err(format!("{desktop_name} has no Exec key in Desktop Entry"));
    }

    let mut result = Vec::new();
    let mut group = String::new();
    let mut marker_added = false;
    for line in rewritten {
        let stripped = line.trim();
        if stripped.starts_with('[') && stripped.ends_with(']') {
            if group == "[Desktop Entry]" && !marker_added {
                result.push(format!("X-CommonUI-Apps-Launcher={component_id}"));
                marker_added = true;
            }
            group = stripped.to_owned();
        }
        result.push(line);
    }
    if group == "[Desktop Entry]" && !marker_added {
        result.push(format!("X-CommonUI-Apps-Launcher={component_id}"));
    }
    Ok(format!("{}\n", result.join("\n").trim_end()))
}

fn desktop_icon_name(contents: &str) -> Option<String> {
    let mut in_entry = false;
    for line in contents.lines() {
        let stripped = line.trim();
        if stripped.starts_with('[') && stripped.ends_with(']') {
            in_entry = stripped == "[Desktop Entry]";
        } else if in_entry && let Some(val) = stripped.strip_prefix("Icon=") {
            let trimmed = val.trim();
            if !trimmed.is_empty() && !Path::new(trimmed).is_absolute() {
                return Some(trimmed.to_owned());
            }
            return None;
        }
    }
    None
}

fn desktop_entry_marker(path: &Path) -> Option<String> {
    let meta = fs::symlink_metadata(path).ok()?;
    if meta.file_type().is_symlink() || !meta.is_file() {
        return None;
    }
    let text = fs::read_to_string(path).ok()?;
    let mut group = "";
    for line in text.lines() {
        let stripped = line.trim();
        if stripped.starts_with('[') && stripped.ends_with(']') {
            group = stripped;
        } else if group == "[Desktop Entry]"
            && let Some(marker) = stripped.strip_prefix("X-CommonUI-Apps-Launcher=")
        {
            let trimmed = marker.trim();
            return is_valid_component_id(trimmed).then(|| trimmed.to_owned());
        }
    }
    None
}

fn desktop_destination_replaceable(destination: &Path, app_id: &str, template: &Path) -> bool {
    let Ok(meta) = fs::symlink_metadata(destination) else {
        return true;
    };
    if meta.file_type().is_symlink() {
        let Ok(target) = fs::read_link(destination) else {
            return false;
        };
        let resolved = if target.is_absolute() {
            target
        } else {
            destination.parent().unwrap_or(Path::new("/")).join(target)
        };
        if crate::canonical_lexical(&resolved) == crate::canonical_lexical(template) {
            return true;
        }
        let name_eq = resolved.file_name() == template.file_name();
        let parent_eq = resolved.parent().and_then(Path::file_name).and_then(|s| s.to_str()) == Some(app_id);
        let grandparent_eq = resolved
            .parent()
            .and_then(Path::parent)
            .and_then(Path::file_name)
            .and_then(|s| s.to_str())
            == Some("apps");
        if name_eq && parent_eq && grandparent_eq {
            return true;
        }
        return desktop_entry_marker(&resolved).as_deref() == Some(app_id);
    }
    desktop_entry_marker(destination).as_deref() == Some(app_id)
}

fn collect_icon_matches(dir: &Path, stem: &str, out: &mut Vec<PathBuf>) {
    let Ok(entries) = fs::read_dir(dir) else {
        return;
    };
    for entry in entries.flatten() {
        let path = entry.path();
        let Ok(meta) = fs::symlink_metadata(&path) else {
            continue;
        };
        if meta.file_type().is_symlink() {
            continue;
        }
        if meta.is_dir() {
            collect_icon_matches(&path, stem, out);
        } else if meta.is_file()
            && path.file_stem().and_then(|s| s.to_str()) == Some(stem)
            && matches!(
                path.extension().and_then(|s| s.to_str()).map(|s| s.to_ascii_lowercase()).as_deref(),
                Some("svg" | "png")
            )
        {
            out.push(path);
        }
    }
}

fn copy_matching_icon(
    component_dir: &Path,
    icon_name: Option<&str>,
    data_home: &Path,
    app_id: &str,
) -> (Option<String>, Option<PathBuf>, bool, bool) {
    let Some(name) = icon_name else {
        return (None, None, false, false);
    };
    if Path::new(name).file_name().and_then(|s| s.to_str()) != Some(name) {
        return (None, None, false, false);
    }
    let mut matches = Vec::new();
    collect_icon_matches(component_dir, name, &mut matches);
    matches.sort_by(|a, b| {
        let a_svg = a.extension().and_then(|s| s.to_str()).is_some_and(|e| e.eq_ignore_ascii_case("svg"));
        let b_svg = b.extension().and_then(|s| s.to_str()).is_some_and(|e| e.eq_ignore_ascii_case("svg"));
        (!a_svg).cmp(&(!b_svg)).then_with(|| a.cmp(b))
    });
    let mut had_error = false;
    for source in matches {
        let is_svg = source
            .extension()
            .and_then(|s| s.to_str())
            .is_some_and(|e| e.eq_ignore_ascii_case("svg"));
        let folder = if is_svg { "scalable" } else { "256x256" };
        let fname = source.file_name().unwrap_or_default().to_string_lossy();
        let target = data_home
            .join("icons/hicolor")
            .join(folder)
            .join("apps")
            .join(format!("commonui-{app_id}-{fname}"));
        let Ok(bytes) = fs::read(&source) else {
            had_error = true;
            continue;
        };
        let Ok(changed) = atomic_write_if_changed(&target, &bytes, 0o644) else {
            had_error = true;
            continue;
        };
        return (Some(target.to_string_lossy().into_owned()), Some(target), had_error, changed);
    }
    (None, None, had_error, false)
}

fn sync_gate_source(apps_root: &Path) -> Option<PathBuf> {
    let mut candidates = vec![apps_root.join("scripts").join(GATE_SCRIPT_FILENAME)];
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            candidates.push(dir.join(GATE_SCRIPT_FILENAME));
        }
        for anc in exe.ancestors().skip(1).take(3) {
            candidates.push(anc.join("scripts").join(GATE_SCRIPT_FILENAME));
        }
    }
    for cand in candidates {
        if let Ok(meta) = fs::symlink_metadata(&cand)
            && !meta.file_type().is_symlink()
            && meta.is_file()
        {
            return Some(cand);
        }
    }
    None
}

pub fn resolve_sync_gate_path(data_home: &Path, apps_root: Option<&Path>) -> Option<PathBuf> {
    let mut candidates = vec![data_home.join(CONFIG_DIRECTORY).join(GATE_SCRIPT_FILENAME)];
    if let Some(root) = apps_root {
        candidates.push(root.join("scripts").join(GATE_SCRIPT_FILENAME));
    }
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            candidates.push(dir.join(GATE_SCRIPT_FILENAME));
        }
        for anc in exe.ancestors().skip(1).take(3) {
            candidates.push(anc.join("scripts").join(GATE_SCRIPT_FILENAME));
        }
    }
    if let Some(path_bin) = which("dotfiles-sync-gate") {
        candidates.push(path_bin);
    }
    for cand in candidates {
        if let Ok(meta) = fs::symlink_metadata(&cand)
            && !meta.file_type().is_symlink()
            && meta.is_file()
        {
            return Some(cand);
        }
    }
    None
}

fn binary_name_for(component: &Value, executable: &str) -> Result<String, String> {
    let id = component.get("id").and_then(Value::as_str).unwrap_or("app");
    let names: Vec<String> = match component.get("artifacts").and_then(Value::as_array) {
        Some(arr) => arr
            .iter()
            .filter_map(Value::as_str)
            .filter_map(|v| Path::new(v).file_name().map(|n| n.to_string_lossy().into_owned()))
            .collect(),
        None => component
            .get("artifact")
            .and_then(Value::as_str)
            .and_then(|v| Path::new(v).file_name().map(|n| n.to_string_lossy().into_owned()))
            .into_iter()
            .collect(),
    };
    if let Some(pref) = component.get("run_artifact").and_then(Value::as_str).filter(|s| !s.is_empty()) {
        return Ok(pref.to_owned());
    }
    if let Some(exe_base) = Path::new(executable).file_name().and_then(|n| n.to_str())
        && names.iter().any(|n| n == exe_base)
    {
        return Ok(exe_base.to_owned());
    }
    if names.len() == 1 {
        return Ok(names[0].clone());
    }
    Err(format!("cannot match desktop command for {id} to a release binary"))
}

pub struct AppWrapper<'a> {
    pub launcher_exe: &'a Path,
    pub app_id: &'a str,
    pub binary: &'a Path,
    pub data_home: &'a Path,
    pub runtime_env: &'a [(String, PathBuf)],
    pub desktop_env: &'a [String],
    pub require_sync: bool,
}

pub fn write_app_wrapper_if_changed(path: &Path, wrapper: AppWrapper<'_>) -> Result<bool, String> {
    let AppWrapper {
        launcher_exe,
        app_id,
        binary,
        data_home,
        runtime_env,
        desktop_env,
        require_sync,
    } = wrapper;
    let mut cmd = vec![launcher_exe.to_string_lossy().into_owned(), "launch-app".to_owned()];
    if require_sync {
        cmd.push("--require-sync".to_owned());
    }
    cmd.extend([
        "--data-home".to_owned(),
        crate::canonical_lexical(data_home).to_string_lossy().into_owned(),
        "--app".to_owned(),
        app_id.to_owned(),
        "--binary".to_owned(),
        binary.to_string_lossy().into_owned(),
    ]);
    for (name, value) in runtime_env {
        cmd.push("--runtime-env".to_owned());
        cmd.push(format!("{name}={}", value.display()));
    }
    for assignment in desktop_env {
        cmd.push("--environment".to_owned());
        cmd.push(assignment.clone());
    }
    let quoted = cmd.iter().map(|p| shell_quote(p)).collect::<Vec<_>>().join(" ");
    let script = format!("#!/bin/sh\n# commonui-app-launcher: {app_id}\nexec {quoted} -- \"$@\"\n");
    atomic_write_if_changed(path, script.as_bytes(), 0o755)
        .map_err(|e| format!("could not write wrapper {}: {e}", path.display()))
}

pub fn write_app_wrapper(path: &Path, wrapper: AppWrapper<'_>) -> Result<(), String> {
    write_app_wrapper_if_changed(path, wrapper).map(|_| ())
}

fn read_icon_registry(path: &Path) -> (BTreeSet<String>, bool) {
    let (doc, val, writable) = read_versioned_registry(path, "icons");
    let Some(Value::Array(arr)) = val else {
        return (BTreeSet::new(), writable && doc.is_empty());
    };
    let mut out = BTreeSet::new();
    for item in arr {
        let Some(s) = item.as_str() else { continue };
        let p = Path::new(s);
        let comps: Vec<_> = p.components().collect();
        if !p.is_absolute()
            && !comps.iter().any(|c| matches!(c, Component::ParentDir))
            && comps.len() >= 2
            && comps[0].as_os_str() == "icons"
            && comps[1].as_os_str() == "hicolor"
        {
            out.insert(s.to_owned());
        }
    }
    (out, writable)
}

#[derive(Debug, Clone, Default)]
pub struct DesktopSyncReport {
    pub outputs: Vec<PathBuf>,
    pub changed: usize,
}

pub fn sync_desktop_entries_report(
    manifest: &Value,
    apps_root: &Path,
    data_home: &Path,
    install_dir: &Path,
    installed: &BTreeMap<String, InstalledEntry>,
    launcher_exe: &Path,
) -> Result<DesktopSyncReport, String> {
    let components = component_index(manifest);
    let mut changed = 0usize;
    if let Some(gate_src) = sync_gate_source(apps_root) {
        let bytes = fs::read(&gate_src)
            .map_err(|e| format!("could not read sync gate helper: {e}"))?;
        if atomic_write_if_changed(
            &data_home.join(CONFIG_DIRECTORY).join(GATE_SCRIPT_FILENAME),
            &bytes,
            0o755,
        )
        .map_err(|e| format!("could not install sync gate helper: {e}"))?
        {
            changed += 1;
        }
    } else if installed.keys().any(|id| {
        components.get(id).is_some_and(|c| {
            c.get("install").and_then(Value::as_str) == Some("binary")
                && component_requires_sync_repo(c)
        })
    }) {
        return Err("dotfiles-sync gate helper is missing from the app checkout".to_owned());
    }

    let desktop_dir = data_home.join("applications");
    let wrapper_dir = data_home.join(CONFIG_DIRECTORY).join("wrappers");
    let icon_registry_path = data_home.join(CONFIG_DIRECTORY).join("desktop-icons.json");
    let (previous_icons, icon_registry_writable) = read_icon_registry(&icon_registry_path);
    let mut current_icons = BTreeSet::new();
    let mut outputs = Vec::new();
    let mut expected_desktops = BTreeSet::new();
    let mut expected_wrappers = BTreeSet::new();
    let mut failed_app_ids = BTreeSet::new();
    let mut icon_failed_app_ids = BTreeSet::new();

    for (app_id, entry) in installed {
        let Some(component) = components.get(app_id) else {
            continue;
        };
        if component.get("install").and_then(Value::as_str) != Some("binary") {
            continue;
        }
        let rel_path = safe_relative_path(
            component.get("path").and_then(Value::as_str).unwrap_or(""),
            "component",
        )?;
        let component_dir = apps_root.join(rel_path);
        if !component_dir.is_dir() {
            failed_app_ids.insert(app_id.clone());
            continue;
        }
        let mut templates: Vec<PathBuf> = fs::read_dir(&component_dir)
            .ok()
            .into_iter()
            .flatten()
            .flatten()
            .map(|e| e.path())
            .filter(|p| p.extension().and_then(|e| e.to_str()) == Some("desktop"))
            .collect();
        templates.sort();
        for template in templates {
            let Ok(meta) = fs::symlink_metadata(&template) else {
                failed_app_ids.insert(app_id.clone());
                continue;
            };
            if meta.file_type().is_symlink() || !meta.is_file() {
                failed_app_ids.insert(app_id.clone());
                continue;
            }
            let result = (|| -> Result<Option<(PathBuf, bool)>, String> {
                let contents = fs::read_to_string(&template).map_err(|e| e.to_string())?;
                let mut in_entry = false;
                let mut exec_val = None;
                for line in contents.lines() {
                    let s = line.trim();
                    if s.starts_with('[') && s.ends_with(']') {
                        in_entry = s == "[Desktop Entry]";
                    } else if in_entry && let Some(v) = s.strip_prefix("Exec=") {
                        exec_val = Some(v.to_owned());
                        break;
                    }
                }
                let exec_str = exec_val.ok_or_else(|| "missing Exec".to_owned())?;
                let (exe, _args, mut desktop_env, template_uses_gate) = desktop_command(&exec_str)?;
                if is_valid_repo(&entry.repo) {
                    desktop_env.retain(|a| !a.starts_with("DOTFILES_RELEASE_REPO="));
                    desktop_env.push(format!("DOTFILES_RELEASE_REPO={}", entry.repo));
                }
                let binary = install_dir.join(binary_name_for(component, &exe)?);
                let bmeta = fs::symlink_metadata(&binary).map_err(|e| e.to_string())?;
                if bmeta.file_type().is_symlink() || !bmeta.is_file() {
                    return Err("binary missing or symlink".to_owned());
                }
                let fname = template.file_name().ok_or_else(|| "invalid template name".to_owned())?;
                let desktop_output = desktop_dir.join(fname);
                if !desktop_destination_replaceable(&desktop_output, app_id, &template) {
                    return Err("foreign desktop entry".to_owned());
                }
                let stem = template
                    .file_stem()
                    .map(|s| s.to_string_lossy().into_owned())
                    .unwrap_or_else(|| app_id.clone());
                let wrapper = wrapper_dir.join(format!("{app_id}-{stem}"));
                let (icon_name, icon_path, icon_failed, icon_changed) = copy_matching_icon(
                    &component_dir,
                    desktop_icon_name(&contents).as_deref(),
                    data_home,
                    app_id,
                );
                if icon_failed {
                    icon_failed_app_ids.insert(app_id.clone());
                }
                if let Some(ip) = icon_path
                    && let Ok(rel) = ip.strip_prefix(data_home)
                {
                    current_icons.insert(rel.to_string_lossy().replace('\\', "/"));
                }
                let rendered = rewrite_desktop(
                    &contents,
                    &wrapper,
                    app_id,
                    &fname.to_string_lossy(),
                    icon_name.as_deref(),
                )?;
                let rt_env = runtime_environment(component, data_home)?;
                let wrapper_changed = write_app_wrapper_if_changed(
                    &wrapper,
                    AppWrapper {
                        launcher_exe,
                        app_id,
                        binary: &binary,
                        data_home,
                        runtime_env: &rt_env,
                        desktop_env: &desktop_env,
                        require_sync: component_requires_sync_repo(component) || template_uses_gate,
                    },
                )?;
                let desktop_changed = rust_common::fs_util::atomic_write_replace_if_changed(&desktop_output, rendered.as_bytes(), 0o755)
                    .map_err(|e| e.to_string())?;
                expected_wrappers.insert(wrapper);
                Ok(Some((desktop_output, icon_changed || wrapper_changed || desktop_changed)))
            })();
            match result {
                Ok(Some((out, item_changed))) => {
                    expected_desktops.insert(out.clone());
                    outputs.push(out);
                    if item_changed {
                        changed += 1;
                    }
                }
                Ok(None) => {}
                Err(_) => {
                    failed_app_ids.insert(app_id.clone());
                }
            }
        }
    }

    if let Ok(entries) = fs::read_dir(&desktop_dir) {
        for entry in entries.flatten() {
            let path = entry.path();
            if expected_desktops.contains(&path) {
                continue;
            }
            if path.extension().and_then(|e| e.to_str()) != Some("desktop") {
                continue;
            }
            if let Some(marker) = desktop_entry_marker(&path)
                && !failed_app_ids.contains(&marker)
                && components.contains_key(&marker)
                && fs::remove_file(path).is_ok()
            {
                changed += 1;
            }
        }
    }

    if let Ok(entries) = fs::read_dir(&wrapper_dir) {
        for entry in entries.flatten() {
            let path = entry.path();
            if expected_wrappers.contains(&path) {
                continue;
            }
            let Ok(meta) = fs::symlink_metadata(&path) else {
                continue;
            };
            if meta.file_type().is_symlink() || !meta.is_file() {
                continue;
            }
            if let Ok(text) = fs::read_to_string(&path)
                && let Some(marker) = text
                    .lines()
                    .take(2)
                    .find_map(|l| l.strip_prefix("# commonui-app-launcher:"))
                    .map(str::trim)
                && is_valid_component_id(marker)
                && !failed_app_ids.contains(marker)
                && components.contains_key(marker)
                && fs::remove_file(path).is_ok()
            {
                changed += 1;
            }
        }
    }

    if icon_registry_writable {
        let mut retained = BTreeSet::new();
        for icon in &previous_icons {
            let fname = Path::new(icon)
                .file_name()
                .map(|s| s.to_string_lossy().into_owned())
                .unwrap_or_default();
            let owned_by_failed = failed_app_ids
                .union(&icon_failed_app_ids)
                .any(|id| fname.starts_with(&format!("commonui-{id}-")));
            let owned_by_known = components
                .keys()
                .any(|id| fname.starts_with(&format!("commonui-{id}-")));
            if owned_by_failed || !owned_by_known {
                retained.insert(icon.clone());
            } else if !current_icons.contains(icon) {
                let target = data_home.join(icon);
                if let Ok(meta) = fs::symlink_metadata(&target)
                    && !meta.file_type().is_symlink()
                    && meta.is_file()
                    && fs::remove_file(target).is_ok()
                {
                    changed += 1;
                }
            }
        }
        let all_icons: Vec<Value> = current_icons
            .union(&retained)
            .cloned()
            .map(Value::String)
            .collect();
        write_versioned_registry(&icon_registry_path, "icons", json!(all_icons), 0o600);
    }

    Ok(DesktopSyncReport { outputs, changed })
}

pub fn sync_desktop_entries(
    manifest: &Value,
    apps_root: &Path,
    data_home: &Path,
    install_dir: &Path,
    installed: &BTreeMap<String, InstalledEntry>,
    launcher_exe: &Path,
) -> Result<Vec<PathBuf>, String> {
    sync_desktop_entries_report(
        manifest,
        apps_root,
        data_home,
        install_dir,
        installed,
        launcher_exe,
    )
    .map(|report| report.outputs)
}

fn report_launch_error(message: &str) {
    eprintln!("{message}");
    let has_display = std::env::var_os("DISPLAY").is_some()
        || std::env::var_os("WAYLAND_DISPLAY").is_some();
    if !std::io::stderr().is_terminal() && has_display && let Some(notify) = which("notify-send") {
        let _ = Command::new(notify)
            .args(["CommonUI Apps", message])
            .status();
    }
}

pub fn launch_app_main(args: &[String]) -> i32 {
    let Some(sep) = args.iter().position(|a| a == "--") else {
        eprintln!("commonui-app-launcher: missing argument separator");
        return 2;
    };
    let (opts, child_args) = (&args[..sep], &args[sep + 1..]);
    let mut app_id: Option<String> = None;
    let mut binary: Option<String> = None;
    let mut data_home_override: Option<PathBuf> = None;
    let mut runtime_env = Vec::new();
    let mut desktop_env = Vec::new();
    let mut require_sync = false;
    let mut i = 0;
    while i < opts.len() {
        match opts[i].as_str() {
            "--require-sync" => require_sync = true,
            flag @ ("--app" | "--binary" | "--runtime-env" | "--environment" | "--data-home") => {
                let Some(val) = opts.get(i + 1) else {
                    eprintln!("commonui-app-launcher: incomplete generated arguments");
                    return 2;
                };
                i += 1;
                match flag {
                    "--app" => app_id = Some(val.clone()),
                    "--binary" => binary = Some(val.clone()),
                    "--data-home" => data_home_override = Some(crate::expanduser(val)),
                    "--runtime-env" => runtime_env.push(val.clone()),
                    "--environment" => desktop_env.push(val.clone()),
                    _ => {}
                }
            }
            _ => {
                eprintln!("commonui-app-launcher: unknown generated argument");
                return 2;
            }
        }
        i += 1;
    }
    let (Some(app_id), Some(binary)) = (app_id, binary) else {
        eprintln!("commonui-app-launcher: app and binary are required");
        return 2;
    };

    let data_home = match data_home_override.or_else(|| xdg_data_home().ok()) {
        Some(p) if p.is_absolute() => p,
        _ => {
            eprintln!("commonui-app-launcher: XDG_DATA_HOME must be absolute");
            return 2;
        }
    };
    let mut env: BTreeMap<String, String> = std::env::vars().collect();
    match load_config(&config_path(&data_home)) {
        Ok(values) => {
            for (k, v) in values {
                if !v.is_empty() {
                    env.insert(k, v);
                }
            }
        }
        Err(err) => {
            eprintln!("commonui-app-launcher: {err}");
            return 2;
        }
    }
    for assignment in runtime_env.iter().chain(desktop_env.iter()) {
        let Some((name, val)) = assignment.split_once('=') else {
            eprintln!("commonui-app-launcher: invalid generated environment assignment");
            return 2;
        };
        if !is_valid_env_name(name) && !is_valid_desktop_env_name(name) {
            eprintln!("commonui-app-launcher: invalid generated environment assignment");
            return 2;
        }
        env.insert(name.to_owned(), val.to_owned());
    }

    let executable = Path::new(&binary);
    if !executable.is_absolute() {
        eprintln!("commonui-app-launcher: generated binary path must be absolute");
        return 2;
    }

    if require_sync {
        let Some(gate) = resolve_sync_gate_path(&data_home, None) else {
            report_launch_error(&format!(
                "commonui-app-launcher: dotfiles-sync gate helper is missing; reinstall CommonUI Apps Installer before starting {app_id}"
            ));
            return 1;
        };
        let mut cmd = if gate.extension().and_then(|e| e.to_str()) == Some("py") {
            let mut c = Command::new("python3");
            c.arg(&gate);
            c
        } else {
            Command::new(&gate)
        };
        cmd.args(["--app", &app_id]).envs(&env);
        match cmd.status() {
            Ok(status) if status.success() => {}
            Ok(status) => {
                let code = status.code().unwrap_or(1);
                report_launch_error(&format!(
                    "commonui-app-launcher: dotfiles-sync gate failed for {app_id} (exit {code}); not starting the app"
                ));
                return if code > 0 { code } else { 1 };
            }
            Err(err) => {
                report_launch_error(&format!(
                    "commonui-app-launcher: could not run dotfiles-sync gate: {err}"
                ));
                return 1;
            }
        }
    }

    let err = Command::new(executable).args(child_args).envs(&env).exec();
    report_launch_error(&format!(
        "commonui-app-launcher: could not start app {app_id}: {err}"
    ));
    127
}
