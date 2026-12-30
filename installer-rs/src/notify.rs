use crate::config::{DEFAULT_REPO, xdg_data_home};
use crate::{FileLock, atomic_write, sync_dir, which};
use std::fs;
use std::os::unix::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};

pub const AUTOSTART_FILENAME: &str = "commonui-installer-update-check.desktop";
pub const AUTOSTART_MARKER_KEY: &str = "X-CommonUI-Installer-Autostart";

pub fn login_update_autostart_path(config_home: &Path) -> PathBuf {
    config_home.join("autostart").join(AUTOSTART_FILENAME)
}

pub fn default_installer_gui_command() -> Vec<String> {
    if let Some(installed) = which("commonui-installer") {
        return vec![installed.to_string_lossy().into_owned()];
    }
    let packaged = Path::new("/usr/bin/commonui-installer");
    if packaged.is_file() {
        return vec![packaged.to_string_lossy().into_owned()];
    }
    let exe = std::env::current_exe()
        .map(|p| p.to_string_lossy().into_owned())
        .unwrap_or_else(|_| "commonui-installer".to_owned());
    vec![exe]
}

pub fn default_login_update_check_command() -> Vec<String> {
    let mut cmd = default_installer_gui_command();
    cmd.push("check-updates".to_owned());
    cmd
}

pub fn installer_update_action_command(
    repo: Option<&str>,
    data_home: Option<&Path>,
) -> Vec<String> {
    let mut command = default_installer_gui_command();
    command.push("sync".to_owned());
    command.push("all".to_owned());
    if let Some(r) = repo
        && !r.is_empty()
        && r != DEFAULT_REPO
    {
        command.push("--repo".to_owned());
        command.push(r.to_owned());
    }
    if let Some(dh) = data_home
        && dh.is_absolute()
    {
        let is_default = xdg_data_home().ok().as_deref() == Some(dh);
        if !is_default {
            command.push("--data-home".to_owned());
            command.push(dh.to_string_lossy().into_owned());
        }
    }
    command
}

fn autostart_desktop_argument(value: &str) -> String {
    let escaped = value
        .replace('%', "%%")
        .replace('\\', "\\\\")
        .replace('"', "\\\"")
        .replace('`', "\\`")
        .replace('$', "\\$");
    format!("\"{escaped}\"")
}

pub fn login_update_autostart_contents(command: &[String]) -> Result<String, String> {
    if command.is_empty()
        || command
            .iter()
            .any(|arg| arg.is_empty() || arg.chars().any(|c| matches!(c, '\n' | '\r' | '\0')))
    {
        return Err("login update check command is invalid".to_owned());
    }
    let exec_line = command
        .iter()
        .map(|arg| autostart_desktop_argument(arg))
        .collect::<Vec<_>>()
        .join(" ");
    let lines = [
        "[Desktop Entry]".to_owned(),
        "Type=Application".to_owned(),
        "Name=CommonUI Apps Update Check".to_owned(),
        "Comment=Check for CommonUI app updates once after login".to_owned(),
        format!("Exec={exec_line}"),
        "Icon=commonui-installer".to_owned(),
        "Terminal=false".to_owned(),
        "StartupNotify=false".to_owned(),
        "OnlyShowIn=KDE;".to_owned(),
        "X-GNOME-Autostart-enabled=true".to_owned(),
        format!("{AUTOSTART_MARKER_KEY}=1"),
    ];
    Ok(format!("{}\n", lines.join("\n")))
}

pub fn autostart_is_managed(path: &Path) -> bool {
    let Ok(meta) = fs::symlink_metadata(path) else {
        return false;
    };
    if meta.file_type().is_symlink() || !meta.is_file() {
        return false;
    }
    let Ok(text) = fs::read_to_string(path) else {
        return false;
    };
    let mut group = "";
    for line in text.lines() {
        let stripped = line.trim();
        if stripped.starts_with('[') && stripped.ends_with(']') {
            group = stripped;
        } else if group == "[Desktop Entry]"
            && let Some((key, value)) = stripped.split_once('=')
            && key.trim() == AUTOSTART_MARKER_KEY
        {
            return value.trim() == "1";
        }
    }
    false
}

pub fn write_login_update_autostart(path: &Path, command: &[String]) -> Result<PathBuf, String> {
    let contents = login_update_autostart_contents(command)?;
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent).map_err(|e| format!("could not create autostart dir: {e}"))?;
    }
    let lock_path = path.with_file_name(format!(
        "{}.lock",
        path.file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_else(|| AUTOSTART_FILENAME.to_owned())
    ));
    let _lock = FileLock::acquire_exclusive(&lock_path, "autostart lock")?;
    if let Ok(meta) = fs::symlink_metadata(path) {
        if meta.file_type().is_symlink() {
            return Err("autostart entry must not be a symlink".to_owned());
        }
        if !meta.is_file() {
            return Err("autostart entry must be a regular file".to_owned());
        }
        if !autostart_is_managed(path) {
            return Err(format!(
                "{} already exists and is not managed by CommonUI Apps Installer",
                path.display()
            ));
        }
    }
    atomic_write(path, contents.as_bytes(), 0o644)
        .map_err(|e| format!("could not write autostart entry: {e}"))?;
    Ok(path.to_path_buf())
}

pub fn remove_login_update_autostart(path: &Path) -> bool {
    let Ok(meta) = fs::symlink_metadata(path) else {
        return false;
    };
    if meta.file_type().is_symlink() || !meta.is_file() {
        return false;
    }
    let lock_path = path.with_file_name(format!(
        "{}.lock",
        path.file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_else(|| AUTOSTART_FILENAME.to_owned())
    ));
    let Ok(_lock) = FileLock::acquire_exclusive(&lock_path, "autostart lock") else {
        return false;
    };
    if !autostart_is_managed(path) {
        return false;
    }
    if fs::remove_file(path).is_err() {
        return false;
    }
    if let Some(parent) = path.parent() {
        let _ = sync_dir(parent);
    }
    true
}

pub fn notify_send_argv(notify_send: &str, body: &str, with_update_action: bool) -> Vec<String> {
    let mut args = vec![
        notify_send.to_owned(),
        "-u".to_owned(),
        "critical".to_owned(),
        "-a".to_owned(),
        "commonui-installer".to_owned(),
        "-i".to_owned(),
        "commonui-installer".to_owned(),
        "CommonUI Apps".to_owned(),
        body.to_owned(),
    ];
    if with_update_action {
        args.push("-A".to_owned());
        args.push("Update=Update".to_owned());
        args.push("--wait".to_owned());
    }
    args
}

pub fn send_notification_with_action(
    body: &str,
    launch_command: Option<&[String]>,
    on_update_clicked: Option<Box<dyn FnOnce() + Send>>,
) -> bool {
    if body.trim().is_empty() {
        return false;
    }
    if let Some(notify_send) = which("notify-send") {
        let has_action = launch_command.is_some() || on_update_clicked.is_some();
        let argv = notify_send_argv(&notify_send.to_string_lossy(), body, has_action);
        let result = Command::new(&argv[0])
            .args(&argv[1..])
            .output();
        if let Ok(output) = result
            && output.status.success()
        {
            if has_action && String::from_utf8_lossy(&output.stdout).trim() == "Update" {
                if let Some(cb) = on_update_clicked {
                    cb();
                } else if let Some(cmd) = launch_command
                    && let Some((program, rest)) = cmd.split_first()
                {
                    let _ = Command::new(program)
                        .args(rest)
                        .stdin(Stdio::null())
                        .stdout(Stdio::null())
                        .stderr(Stdio::null())
                        .spawn();
                }
            }
            return true;
        }
    }
    if let Some(kdialog) = which("kdialog") {
        let status = Command::new(kdialog)
            .args(["--title", "CommonUI Apps", "--passivepopup", body, "10"])
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .status();
        if status.is_ok_and(|s| s.success()) {
            return true;
        }
    }
    false
}

pub fn send_login_update_notification(body: &str, launch_command: Option<&[String]>) -> bool {
    send_notification_with_action(body, launch_command, None)
}

pub const PLASMASHELL_RESTART_ACTION: &str = "Restart";
pub const PLASMASHELL_RESTART_BODY: &str = "Plasmashell restart required to update widgets";

static PLASMASHELL_RESTART_NOTIFY_ACTIVE: AtomicBool = AtomicBool::new(false);

pub fn plasmashell_restart_notify_argv(notify_send: &str, body: &str) -> Vec<String> {
    vec![
        notify_send.to_owned(),
        "-u".to_owned(),
        "normal".to_owned(),
        "-a".to_owned(),
        "commonui-installer".to_owned(),
        "-i".to_owned(),
        "commonui-installer".to_owned(),
        "-h".to_owned(),
        "string:desktop-entry:commonui-installer".to_owned(),
        "-h".to_owned(),
        "boolean:resident:true".to_owned(),
        "CommonUI Apps".to_owned(),
        body.to_owned(),
        "-A".to_owned(),
        format!("{PLASMASHELL_RESTART_ACTION}=Restart"),
        "--wait".to_owned(),
    ]
}

struct ResetPlasmashellNotifyOnDrop;

impl Drop for ResetPlasmashellNotifyOnDrop {
    fn drop(&mut self) {
        PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
    }
}

fn plasmashell_restart_notify_lock_path() -> PathBuf {
    crate::config::xdg_cache_home()
        .unwrap_or_else(|_| std::env::temp_dir())
        .join(crate::config::CONFIG_DIRECTORY)
        .join("plasmashell-restart-notify.lock")
}

pub fn spawn_plasmashell_restart_notification() -> bool {
    let (Some(notify_send), Some(systemctl)) = (which("notify-send"), which("systemctl")) else {
        return false;
    };
    spawn_plasmashell_restart_notification_with(
        &notify_send,
        &systemctl,
        &plasmashell_restart_notify_lock_path(),
    )
}

fn spawn_plasmashell_restart_notification_with(
    notify_send: &Path,
    systemctl: &Path,
    lock_path: &Path,
) -> bool {
    if PLASMASHELL_RESTART_NOTIFY_ACTIVE
        .compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst)
        .is_err()
    {
        return true;
    }
    let lock =
        match FileLock::try_acquire_exclusive(lock_path, "plasmashell restart notification lock") {
            Ok(Some(lock)) => lock,
            Ok(None) => {
                PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
                return true;
            }
            Err(_) => {
                PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
                return false;
            }
        };
    let argv =
        plasmashell_restart_notify_argv(&notify_send.to_string_lossy(), PLASMASHELL_RESTART_BODY);
    let script = r#"ctl="$1"; key="$2"; shift 2; action="$("$@")" || exit $?; if [ "$action" = "$key" ]; then exec "$ctl" --user restart plasma-plasmashell.service; fi"#;
    let mut command = Command::new("/bin/sh");
    command
        .args(["-c", script, "sh"])
        .arg(systemctl)
        .arg(PLASMASHELL_RESTART_ACTION)
        .args(&argv)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .process_group(0);
    let Ok(mut child) = command.spawn() else {
        PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
        return false;
    };
    let waiter = std::thread::Builder::new()
        .name("plasmashell-restart-notify".to_owned())
        .spawn(move || {
            let _reset = ResetPlasmashellNotifyOnDrop;
            let _lock = lock;
            let _ = child.wait();
        });
    if waiter.is_err() {
        PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::PermissionsExt;
    use std::time::{Duration, Instant};

    fn write_executable(path: &Path, script: &str) {
        fs::write(path, script).unwrap();
        fs::set_permissions(path, fs::Permissions::from_mode(0o755)).unwrap();
    }

    #[test]
    fn plasmashell_restart_notification_is_deduplicated_across_processes() {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!(
            "commonui-notify-dedup-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir_all(&dir).unwrap();
        let notify_log = dir.join("notify.log");
        let restart_log = dir.join("restart.log");
        let notify = dir.join("notify-send");
        let systemctl = dir.join("systemctl");
        write_executable(
            &notify,
            &format!(
                "#!/bin/sh\nprintf '%s\\n' \"$*\" >> '{}'\nprintf 'Restart\\n'\n",
                notify_log.display()
            ),
        );
        write_executable(
            &systemctl,
            &format!(
                "#!/bin/sh\nprintf '%s\\n' \"$*\" >> '{}'\nexit 0\n",
                restart_log.display()
            ),
        );
        let lock_path = dir.join("plasmashell-restart-notify.lock");

        let held = FileLock::try_acquire_exclusive(&lock_path, "test lock")
            .unwrap()
            .expect("held lock");
        assert!(spawn_plasmashell_restart_notification_with(
            &notify, &systemctl, &lock_path
        ));
        assert!(
            !notify_log.exists(),
            "deduplicated notification must not spawn notify-send"
        );
        drop(held);

        assert!(spawn_plasmashell_restart_notification_with(
            &notify, &systemctl, &lock_path
        ));
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            let notified = fs::read_to_string(&notify_log)
                .is_ok_and(|text| text.contains(PLASMASHELL_RESTART_BODY));
            let restarted = fs::read_to_string(&restart_log)
                .is_ok_and(|text| text.contains("--user restart plasma-plasmashell.service"));
            if notified && restarted {
                break;
            }
            if Instant::now() >= deadline {
                panic!(
                    "notification/restart did not run: notify={:?} restart={:?}",
                    fs::read_to_string(&notify_log).ok(),
                    fs::read_to_string(&restart_log).ok()
                );
            }
            std::thread::sleep(Duration::from_millis(20));
        }
        while FileLock::is_locked(&lock_path, "test lock").unwrap_or(false)
            && Instant::now() < deadline
        {
            std::thread::sleep(Duration::from_millis(20));
        }
        let _ = fs::remove_dir_all(dir);
    }
}
