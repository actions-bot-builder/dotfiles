use crate::config::{PRIVATE_REPO_VARIABLE, SYNC_REPO_VARIABLE, validate_paths};
use crate::manifest::install_order;
use crate::{atomic_write, which};
use serde_json::Value;
use std::collections::HashSet;
use std::fs;
use std::io::Read;
use std::os::unix::fs::PermissionsExt;
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

pub const SYSTEMCTL_TIMEOUT_SECS: u64 = 30;
// mytoolbox.service permits up to 330s to stop (rclone jobs drain) and 150s
// to start (the sync gate runs first), so a synchronous restart can wait much
// longer than an ordinary systemctl query.
pub const SYSTEMCTL_RESTART_TIMEOUT_SECS: u64 = 600;
const SERVICE_ACTIVATION_WAIT_SECS: u64 = 600;
const SERVICE_ACTIVATION_POLL_MS: u64 = 100;
pub const USER_SERVICE_UNITS: [&str; 3] = [
    "watchlistd.service",
    "watchers.service",
    "mytoolbox.service",
];
pub const SERVICE_DROPIN_NAME: &str = "99-commonui-apps-launcher.conf";

pub fn service_component_unit(component_id: &str) -> Option<&'static str> {
    match component_id {
        "watchlistd" => Some("watchlistd.service"),
        "watchers" => Some("watchers.service"),
        "mytoolbox" => Some("mytoolbox.service"),
        _ => None,
    }
}

pub fn systemd_environment_value(value: &str) -> Result<String, String> {
    if value.chars().any(|c| matches!(c, '\n' | '\r' | '\0')) {
        return Err("repository paths cannot contain line breaks or NUL characters".to_owned());
    }
    Ok(value
        .replace('\\', "\\\\")
        .replace('"', "\\\"")
        .replace('%', "%%"))
}

pub fn write_user_service_dropins(
    config_home: &Path,
    private_repo: &str,
    sync_repo: &str,
    userscripts_dir: Option<&Path>,
) -> Result<Vec<PathBuf>, String> {
    let (private_repo, sync_repo, _) = validate_paths(private_repo, sync_repo, "")?;
    let userscripts_val = match userscripts_dir {
        Some(p) => {
            if !p.is_absolute() {
                return Err("WATCHERS_USERSCRIPTS_DIR must be an absolute path".to_owned());
            }
            p.to_string_lossy().into_owned()
        }
        None => String::new(),
    };
    let mut changed = Vec::new();
    for unit in USER_SERVICE_UNITS {
        let mut lines = vec!["[Service]".to_owned()];
        if !private_repo.is_empty() {
            lines.push(format!(
                "Environment=\"{PRIVATE_REPO_VARIABLE}={}\"",
                systemd_environment_value(&private_repo)?
            ));
        }
        if !sync_repo.is_empty() {
            lines.push(format!(
                "Environment=\"{SYNC_REPO_VARIABLE}={}\"",
                systemd_environment_value(&sync_repo)?
            ));
        }
        if unit == "watchers.service" && !userscripts_val.is_empty() {
            lines.push(format!(
                "Environment=\"WATCHERS_USERSCRIPTS_DIR={}\"",
                systemd_environment_value(&userscripts_val)?
            ));
        }
        let contents = format!("{}\n", lines.join("\n"));
        let path = config_home
            .join("systemd/user")
            .join(format!("{unit}.d"))
            .join(SERVICE_DROPIN_NAME);
        if let Ok(meta) = fs::symlink_metadata(&path)
            && !meta.file_type().is_symlink()
            && meta.is_file()
            && (meta.permissions().mode() & 0o777) == 0o600
            && fs::read(&path).is_ok_and(|existing| existing == contents.as_bytes())
        {
            continue;
        }
        atomic_write(&path, contents.as_bytes(), 0o600)
            .map_err(|e| format!("could not write drop-in {}: {e}", path.display()))?;
        changed.push(path);
    }
    Ok(changed)
}

#[derive(Debug, Clone)]
pub struct CmdOutput {
    pub code: i32,
    pub stdout: String,
    pub stderr: String,
}

pub fn run_command_with_timeout(program: &str, args: &[&str], timeout: Duration) -> CmdOutput {
    run_command_with_timeout_env(program, args, &[], timeout)
}

pub fn run_command_with_timeout_env(
    program: &str,
    args: &[&str],
    envs: &[(&str, &str)],
    timeout: Duration,
) -> CmdOutput {
    let mut cmd = Command::new(program);
    cmd.args(args)
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .process_group(0);
    for (key, value) in envs {
        cmd.env(key, value);
    }
    let mut child = {
        let mut attempts = 0;
        loop {
            match cmd.spawn() {
                Ok(c) => break c,
                Err(err) if err.raw_os_error() == Some(libc::ETXTBSY) && attempts < 20 => {
                    attempts += 1;
                    std::thread::sleep(Duration::from_millis(50));
                    continue;
                }
                Err(err) => {
                    return CmdOutput {
                        code: 127,
                        stdout: String::new(),
                        stderr: err.to_string(),
                    };
                }
            }
        }
    };
    let stdout_pipe = child.stdout.take();
    let stderr_pipe = child.stderr.take();
    let out_thread = std::thread::spawn(move || {
        let mut buf = Vec::new();
        if let Some(mut r) = stdout_pipe {
            let _ = r.read_to_end(&mut buf);
        }
        String::from_utf8_lossy(&buf).into_owned()
    });
    let err_thread = std::thread::spawn(move || {
        let mut buf = Vec::new();
        if let Some(mut r) = stderr_pipe {
            let _ = r.read_to_end(&mut buf);
        }
        String::from_utf8_lossy(&buf).into_owned()
    });
    let pid = child.id() as i32;
    let deadline = Instant::now() + timeout;
    loop {
        match child.try_wait() {
            Ok(Some(status)) => {
                return CmdOutput {
                    code: status.code().unwrap_or(1),
                    stdout: out_thread.join().unwrap_or_default(),
                    stderr: err_thread.join().unwrap_or_default(),
                };
            }
            Ok(None) if Instant::now() >= deadline => {
                unsafe {
                    libc::kill(-pid, libc::SIGKILL);
                }
                let _ = child.wait();
                let stdout = out_thread.join().unwrap_or_default();
                let _ = err_thread.join();
                return CmdOutput {
                    code: 124,
                    stdout,
                    stderr: format!("timed out after {}s", timeout.as_secs()),
                };
            }
            Ok(None) => std::thread::sleep(Duration::from_millis(50)),
            Err(err) => {
                unsafe {
                    libc::kill(-pid, libc::SIGKILL);
                }
                let _ = child.wait();
                let _ = out_thread.join();
                let _ = err_thread.join();
                return CmdOutput {
                    code: 127,
                    stdout: String::new(),
                    stderr: err.to_string(),
                };
            }
        }
    }
}

fn service_state(output: &str) -> String {
    output
        .lines()
        .map(str::trim)
        .filter(|l| !l.is_empty())
        .last()
        .map(|s| s.to_ascii_lowercase())
        .unwrap_or_default()
}

pub fn service_needs_restart(res: &CmdOutput) -> (bool, bool, bool) {
    let state = service_state(&res.stdout);
    if matches!(state.as_str(), "activating" | "deactivating" | "reloading") {
        // A restart is already in progress; let that transition finish instead
        // of issuing a competing restart or reporting a warning.
        (false, false, false)
    } else if res.code == 0 || state == "active" {
        (true, false, false)
    } else if state == "failed" {
        (true, true, false)
    } else if matches!(res.code, 3 | 4) {
        (false, false, false)
    } else {
        (false, false, true)
    }
}

pub fn service_units_for_installs(
    identifiers: &[String],
    manifest: &Value,
) -> Result<Vec<String>, String> {
    let mut ordered = Vec::new();
    let mut seen = HashSet::new();
    for id in identifiers {
        for comp_id in install_order(id, manifest)? {
            if seen.insert(comp_id.clone())
                && let Some(unit) = service_component_unit(&comp_id)
            {
                ordered.push(unit.to_owned());
            }
        }
    }
    Ok(ordered)
}

fn run_systemctl_default(systemctl: &str, args: &[&str]) -> CmdOutput {
    let timeout = if args.contains(&"restart") {
        Duration::from_secs(SYSTEMCTL_RESTART_TIMEOUT_SECS)
    } else {
        Duration::from_secs(SYSTEMCTL_TIMEOUT_SECS)
    };
    run_command_with_timeout(systemctl, args, timeout)
}

fn service_activation_state(res: &CmdOutput) -> String {
    let state = service_state(&res.stdout);
    if state.is_empty() && res.code == 0 {
        "active".to_owned()
    } else {
        state
    }
}

fn wait_for_service_activation_with<F>(
    systemctl: &str,
    unit: &str,
    runner: &mut F,
) -> Result<(), String>
where
    F: FnMut(&str, &[&str]) -> CmdOutput,
{
    let deadline = Instant::now() + Duration::from_secs(SERVICE_ACTIVATION_WAIT_SECS);
    loop {
        let probe = runner(systemctl, &["--user", "is-active", unit]);
        let state = service_activation_state(&probe);
        if state == "active" {
            return Ok(());
        }
        if matches!(state.as_str(), "activating" | "deactivating" | "reloading") {
            if Instant::now() >= deadline {
                return Err(format!("service stayed {state}"));
            }
            std::thread::sleep(Duration::from_millis(SERVICE_ACTIVATION_POLL_MS));
            continue;
        }
        let detail = if state.is_empty() {
            format!("exit code {}", probe.code)
        } else {
            state
        };
        return Err(detail);
    }
}

fn restart_service_unit_with<F>(systemctl: &str, unit: &str, runner: &mut F) -> Result<(), String>
where
    F: FnMut(&str, &[&str]) -> CmdOutput,
{
    // systemctl restart may return early (for example when our client timeout
    // kills the command while systemd is still stopping services or waiting on
    // the sync gate). Trust the final activation state instead of the client
    // return code, and wait while the unit is still transitioning.
    let _ = runner(systemctl, &["--user", "restart", unit]);
    wait_for_service_activation_with(systemctl, unit, runner)
}

pub fn restart_service_unit(systemctl: &str, unit: &str) -> Result<(), String> {
    let mut runner = run_systemctl_default;
    restart_service_unit_with(systemctl, unit, &mut runner)
}

fn restart_units_with<F>(units: &[String], systemctl: &str, paths_mode: bool, mut runner: F) -> String
where
    F: FnMut(&str, &[&str]) -> CmdOutput,
{
    let reload = runner(systemctl, &["--user", "daemon-reload"]);
    if reload.code != 0 {
        return if paths_mode {
            "Service drop-ins saved; systemd reload failed.".to_owned()
        } else {
            "Installed; systemd reload failed.".to_owned()
        };
    }
    let mut restarted = Vec::new();
    let mut failed = Vec::new();
    for unit in units {
        let active = runner(systemctl, &["--user", "is-active", unit.as_str()]);
        let (should_restart, was_failed, inspect_failed) = service_needs_restart(&active);
        if inspect_failed {
            failed.push(unit.clone());
            continue;
        }
        if !should_restart {
            continue;
        }
        if was_failed {
            let _ = runner(systemctl, &["--user", "reset-failed", unit.as_str()]);
        }
        match restart_service_unit_with(systemctl, unit.as_str(), &mut runner) {
            Ok(()) => restarted.push(unit.clone()),
            Err(_) => failed.push(unit.clone()),
        }
    }
    if !failed.is_empty() {
        let details = format!("Could not restart: {}.", failed.join(", "));
        if !restarted.is_empty() {
            return format!("Restarted: {}. {details}", restarted.join(", "));
        }
        return if paths_mode {
            format!("Service paths reloaded. {details}")
        } else {
            format!("Installed. {details}")
        };
    }
    if !restarted.is_empty() {
        return if paths_mode {
            format!("Systemd reloaded; restarted: {}.", restarted.join(", "))
        } else {
            format!("Restarted: {}.", restarted.join(", "))
        };
    }
    if paths_mode {
        "Systemd reloaded; no managed service active.".to_owned()
    } else {
        "Installed; no affected service was active.".to_owned()
    }
}

pub fn reconcile_user_services_with<F>(
    config_home: &Path,
    private_repo: &str,
    sync_repo: &str,
    userscripts_dir: Option<&Path>,
    systemctl: Option<&str>,
    runner: F,
) -> Result<String, String>
where
    F: FnMut(&str, &[&str]) -> CmdOutput,
{
    let changed = write_user_service_dropins(config_home, private_repo, sync_repo, userscripts_dir)?;
    if changed.is_empty() {
        return Ok("Service paths are already up to date.".to_owned());
    }
    let resolved;
    let ctl = match systemctl {
        Some(s) => s,
        None => match which("systemctl") {
            Some(p) => {
                resolved = p.to_string_lossy().into_owned();
                &resolved
            }
            None => "",
        },
    };
    if ctl.is_empty() {
        return Ok("Service drop-ins saved; systemctl unavailable.".to_owned());
    }
    let units: Vec<String> = USER_SERVICE_UNITS.iter().map(|s| (*s).to_owned()).collect();
    Ok(restart_units_with(&units, ctl, true, runner))
}

pub fn reconcile_user_services(
    config_home: &Path,
    private_repo: &str,
    sync_repo: &str,
    userscripts_dir: Option<&Path>,
) -> Result<String, String> {
    reconcile_user_services_with(
        config_home,
        private_repo,
        sync_repo,
        userscripts_dir,
        None,
        run_systemctl_default,
    )
}

/// Restart only managed user services that systemd currently reports as
/// failed. Cleanly stopped (`inactive`) units are intentionally left alone so a
/// user's explicit stop is preserved.
pub fn repair_failed_user_services_with<F>(
    systemctl: Option<&str>,
    mut runner: F,
) -> Result<String, String>
where
    F: FnMut(&str, &[&str]) -> CmdOutput,
{
    let resolved;
    let ctl = match systemctl {
        Some(s) => s,
        None => match which("systemctl") {
            Some(p) => {
                resolved = p.to_string_lossy().into_owned();
                &resolved
            }
            None => "",
        },
    };
    if ctl.is_empty() {
        return Ok(String::new());
    }
    let mut restarted = Vec::new();
    let mut failed = Vec::new();
    for unit in USER_SERVICE_UNITS {
        let active = runner(ctl, &["--user", "is-active", unit]);
        let (should_restart, was_failed, inspect_failed) = service_needs_restart(&active);
        if inspect_failed || !should_restart || !was_failed {
            continue;
        }
        let _ = runner(ctl, &["--user", "reset-failed", unit]);
        match restart_service_unit_with(ctl, unit, &mut runner) {
            Ok(()) => restarted.push(unit.to_owned()),
            Err(err) => failed.push(format!("{unit} ({err})")),
        }
    }
    if !failed.is_empty() {
        let details = format!("Could not restart failed service(s): {}.", failed.join(", "));
        if !restarted.is_empty() {
            return Ok(format!("Restarted failed service(s): {}. {details}", restarted.join(", ")));
        }
        return Ok(details);
    }
    if !restarted.is_empty() {
        return Ok(format!("Restarted failed service(s): {}.", restarted.join(", ")));
    }
    Ok(String::new())
}

pub fn repair_failed_user_services() -> Result<String, String> {
    repair_failed_user_services_with(None, run_systemctl_default)
}

pub fn restart_services_for_installs_with<F>(
    identifiers: &[String],
    manifest: &Value,
    systemctl: Option<&str>,
    runner: F,
) -> Result<String, String>
where
    F: FnMut(&str, &[&str]) -> CmdOutput,
{
    let units = service_units_for_installs(identifiers, manifest)?;
    if units.is_empty() {
        return Ok("No app services need restarting.".to_owned());
    }
    let resolved;
    let ctl = match systemctl {
        Some(s) => s,
        None => match which("systemctl") {
            Some(p) => {
                resolved = p.to_string_lossy().into_owned();
                &resolved
            }
            None => "",
        },
    };
    if ctl.is_empty() {
        return Ok("Installed; systemctl unavailable, services not restarted.".to_owned());
    }
    Ok(restart_units_with(&units, ctl, false, runner))
}

pub fn restart_services_for_installs(identifiers: &[String], manifest: &Value) -> Result<String, String> {
    restart_services_for_installs_with(identifiers, manifest, None, run_systemctl_default)
}
