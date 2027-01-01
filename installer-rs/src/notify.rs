use crate::config::{
    CONFIG_DIRECTORY, DEFAULT_REPO, read_versioned_registry, write_versioned_registry,
    xdg_cache_home, xdg_data_home,
};
use crate::sni::{SniItemConfig, SniServer};
use crate::{FileLock, atomic_write, atomic_write_if_changed, sync_dir, which};
use serde_json::{Value, json};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::time::Duration;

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

pub const INSTALLER_ICON_NAME: &str = "commonui-installer";
pub const INSTALLER_ICON_SVG: &[u8] = include_bytes!("../assets/commonui-installer.svg");
pub const PLASMASHELL_RESTART_BODY: &str = "Click to restart Plasma Shell and update widgets";

const PLASMASHELL_RESTART_STATE_FIELD: &str = "pending_restart";

#[derive(Debug, PartialEq, Eq)]
pub enum PlasmashellRestartNotification {
    Sent,
    AlreadyPending,
}

static PLASMASHELL_RESTART_NOTIFY_ACTIVE: AtomicBool = AtomicBool::new(false);
static TRAY_SERVICE_COUNTER: AtomicU64 = AtomicU64::new(1);

struct ResetPlasmashellNotifyOnDrop;

impl Drop for ResetPlasmashellNotifyOnDrop {
    fn drop(&mut self) {
        PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
    }
}

fn plasmashell_restart_notify_lock_path() -> PathBuf {
    xdg_cache_home()
        .unwrap_or_else(|_| std::env::temp_dir())
        .join(CONFIG_DIRECTORY)
        .join("plasmashell-restart-notify.lock")
}

fn plasmashell_restart_notify_state_path() -> PathBuf {
    xdg_cache_home()
        .unwrap_or_else(|_| std::env::temp_dir())
        .join(CONFIG_DIRECTORY)
        .join("plasmashell-restart-notify.json")
}

fn restart_tray_icon_dir() -> PathBuf {
    xdg_data_home()
        .unwrap_or_else(|_| std::env::temp_dir())
        .join(CONFIG_DIRECTORY)
        .join("icons")
}

/// Write the embedded `commonui-installer.svg` icon into `icon_dir` so KDE
/// Plasma resolves `IconThemePath` + `IconName` even without a git checkout.
pub fn ensure_installer_tray_icon(icon_dir: &Path) -> Result<(String, String), String> {
    if fs::symlink_metadata(icon_dir)
        .is_ok_and(|meta| meta.file_type().is_symlink() || !meta.is_dir())
    {
        return Err(format!(
            "tray icon directory must not be a symlink: {}",
            icon_dir.display()
        ));
    }
    fs::create_dir_all(icon_dir)
        .map_err(|err| format!("could not create tray icon dir {}: {err}", icon_dir.display()))?;
    let icon_path = icon_dir.join(format!("{INSTALLER_ICON_NAME}.svg"));
    if fs::symlink_metadata(&icon_path).is_ok_and(|meta| meta.file_type().is_symlink()) {
        return Err(format!(
            "tray icon path must not be a symlink: {}",
            icon_path.display()
        ));
    }
    atomic_write_if_changed(&icon_path, INSTALLER_ICON_SVG, 0o644)
        .map_err(|err| format!("could not write tray icon {}: {err}", icon_path.display()))?;
    Ok((
        icon_dir.to_string_lossy().into_owned(),
        INSTALLER_ICON_NAME.to_owned(),
    ))
}

fn plasmashell_invocation_id(systemctl: &Path) -> Result<String, String> {
    let program = systemctl.to_string_lossy();
    let output = crate::systemd::run_command_with_timeout(
        program.as_ref(),
        &[
            "--user",
            "show",
            "--property=InvocationID",
            "--value",
            "plasma-plasmashell.service",
        ],
        Duration::from_secs(5),
    );
    if output.code != 0 {
        return Err(format!(
            "could not read Plasma Shell service invocation ID: {}",
            output.stderr.trim()
        ));
    }
    let id = output.stdout.trim();
    if id.len() != 32 || !id.bytes().all(|byte| byte.is_ascii_hexdigit()) {
        return Err("Plasma Shell service returned an invalid invocation ID".to_owned());
    }
    Ok(id.to_ascii_lowercase())
}

fn restart_plasmashell(systemctl: &Path) -> Result<(), String> {
    let program = systemctl.to_string_lossy();
    let output = crate::systemd::run_command_with_timeout(
        program.as_ref(),
        &["--user", "restart", "plasma-plasmashell.service"],
        Duration::from_secs(30),
    );
    if output.code == 0 {
        Ok(())
    } else {
        let detail = output.stderr.trim();
        if detail.is_empty() {
            Err(format!("systemctl exited with status {}", output.code))
        } else {
            Err(detail.to_owned())
        }
    }
}

fn restart_notification_is_pending(state_path: &Path, invocation_id: &str) -> bool {
    let (_, pending, _) = read_versioned_registry(state_path, PLASMASHELL_RESTART_STATE_FIELD);
    let Some(Value::Object(pending)) = pending else {
        return false;
    };
    pending.get("invocation_id").and_then(Value::as_str) == Some(invocation_id)
        && pending.get("notified").and_then(Value::as_bool) == Some(true)
}

fn write_restart_notification_state(
    state_path: &Path,
    invocation_id: &str,
    notified: bool,
) -> Result<(), String> {
    let state = json!({"invocation_id": invocation_id, "notified": notified});
    if write_versioned_registry(state_path, PLASMASHELL_RESTART_STATE_FIELD, state, 0o600) {
        Ok(())
    } else {
        Err("could not write Plasma Shell restart notification state".to_owned())
    }
}

pub fn spawn_plasmashell_restart_notification(
) -> Result<PlasmashellRestartNotification, String> {
    let Some(systemctl) = which("systemctl") else {
        return Err("systemctl is unavailable".to_owned());
    };
    spawn_plasmashell_restart_notification_with(
        &systemctl,
        &plasmashell_restart_notify_lock_path(),
        &plasmashell_restart_notify_state_path(),
        &restart_tray_icon_dir(),
        None,
    )
}

fn spawn_plasmashell_restart_notification_with(
    systemctl: &Path,
    lock_path: &Path,
    state_path: &Path,
    icon_dir: &Path,
    bus_address: Option<&str>,
) -> Result<PlasmashellRestartNotification, String> {
    if PLASMASHELL_RESTART_NOTIFY_ACTIVE
        .compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst)
        .is_err()
    {
        return Ok(PlasmashellRestartNotification::AlreadyPending);
    }
    let lock =
        match FileLock::try_acquire_exclusive(lock_path, "plasmashell restart notification lock") {
            Ok(Some(lock)) => lock,
            Ok(None) => {
                PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
                return Ok(PlasmashellRestartNotification::AlreadyPending);
            }
            Err(err) => {
                PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
                return Err(err);
            }
        };
    let invocation_id = plasmashell_invocation_id(systemctl).ok();
    if let Some(invocation_id) = invocation_id.as_deref() {
        if restart_notification_is_pending(state_path, invocation_id) {
            PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
            return Ok(PlasmashellRestartNotification::AlreadyPending);
        }
    }
    let (icon_theme_path, icon_name) = match ensure_installer_tray_icon(icon_dir) {
        Ok(icon) => icon,
        Err(err) => {
            PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
            return Err(err);
        }
    };
    let seq = TRAY_SERVICE_COUNTER.fetch_add(1, Ordering::Relaxed);
    let config = SniItemConfig {
        service_name: format!(
            "org.kde.StatusNotifierItem-{}-{seq}-commonui-installer",
            std::process::id()
        ),
        id: "commonui-installer-restart".to_owned(),
        title: "CommonUI Apps".to_owned(),
        icon_theme_path,
        icon_name,
        tooltip_title: "CommonUI Apps".to_owned(),
        tooltip_body: PLASMASHELL_RESTART_BODY.to_owned(),
    };
    let server = match SniServer::connect_and_register(config, bus_address) {
        Ok(server) => server,
        Err(err) => {
            PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
            return Err(err);
        }
    };
    if let Some(invocation_id) = invocation_id.as_deref() {
        // Persist once the tray icon is registered so repeated or concurrent
        // heals cannot emit another prompt until Plasma Shell actually restarts.
        // A corrupt or future-version state file is left untouched.
        let _ = write_restart_notification_state(state_path, invocation_id, true);
    }
    let systemctl_owned = systemctl.to_path_buf();
    let spawned = std::thread::Builder::new()
        .name("plasmashell-restart-tray".to_owned())
        .spawn(move || {
            // Drop the in-process guard before releasing the cross-process lock.
            let _lock = lock;
            let _reset = ResetPlasmashellNotifyOnDrop;
            server.serve(move || match restart_plasmashell(&systemctl_owned) {
                Ok(()) => true,
                Err(err) => {
                    eprintln!("commonui-installer: could not restart Plasma Shell: {err}");
                    false
                }
            });
        });
    if let Err(err) = spawned {
        if let Some(invocation_id) = invocation_id.as_deref() {
            let _ = write_restart_notification_state(state_path, invocation_id, false);
        }
        PLASMASHELL_RESTART_NOTIFY_ACTIVE.store(false, Ordering::SeqCst);
        return Err(format!(
            "could not start Plasma Shell restart tray icon: {err}"
        ));
    }
    Ok(PlasmashellRestartNotification::Sent)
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

    struct MockSniBus {
        child: std::process::Child,
        address: String,
        registrations: std::sync::Arc<std::sync::Mutex<Vec<String>>>,
    }

    impl MockSniBus {
        fn start_and_auto_activate() -> Option<Self> {
            use crate::sni::{
                DbusConnection, MSG_METHOD_CALL, SNI_IFACE, SNI_PATH, WATCHER_DEST,
                decode_string, encode_i32_pair,
            };
            use std::io::{BufRead, BufReader};
            use std::sync::{Arc, Mutex};

            let mut child = Command::new("dbus-daemon")
                .args(["--session", "--nofork", "--print-address=1"])
                .stdout(Stdio::piped())
                .stderr(Stdio::null())
                .spawn()
                .ok()?;
            let stdout = child.stdout.take()?;
            let mut line = String::new();
            BufReader::new(stdout).read_line(&mut line).ok()?;
            let address = line.trim().to_owned();
            if address.is_empty() {
                let _ = child.kill();
                let _ = child.wait();
                return None;
            }
            let mut watcher = DbusConnection::connect(Some(&address)).ok()?;
            watcher.hello().ok()?;
            if !matches!(watcher.request_name(WATCHER_DEST), Ok(1 | 4)) {
                let _ = child.kill();
                let _ = child.wait();
                return None;
            }
            let registrations = Arc::new(Mutex::new(Vec::new()));
            let regs_srv = Arc::clone(&registrations);
            std::thread::spawn(move || {
                while let Ok(msg) = watcher.next_message() {
                    if msg.msg_type != MSG_METHOD_CALL
                        || msg.member.as_deref() != Some("RegisterStatusNotifierItem")
                    {
                        continue;
                    }
                    let Some(service) = decode_string(&msg.body, msg.little_endian) else {
                        continue;
                    };
                    let _ = watcher.send_method_return(msg.sender.as_deref(), msg.serial, None, &[]);
                    regs_srv.lock().unwrap().push(service.clone());
                    let _ = watcher.call_method(
                        &service,
                        SNI_PATH,
                        SNI_IFACE,
                        "Activate",
                        Some("ii"),
                        &encode_i32_pair(0, 0),
                    );
                }
            });
            Some(Self {
                child,
                address,
                registrations,
            })
        }

        fn registration_count(&self) -> usize {
            self.registrations.lock().unwrap().len()
        }
    }

    impl Drop for MockSniBus {
        fn drop(&mut self) {
            let _ = self.child.kill();
            let _ = self.child.wait();
        }
    }

    struct TempDir(PathBuf);

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn restart_notification_stays_pending_until_plasmashell_restarts() {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let temp = TempDir(std::env::temp_dir().join(format!(
            "commonui-notify-dedup-{}-{nanos}",
            std::process::id()
        )));
        let dir = &temp.0;
        fs::create_dir_all(dir).unwrap();
        let restart_log = dir.join("restart.log");
        let systemctl = dir.join("systemctl");
        let invocation_id_path = dir.join("invocation-id");
        let state_path = dir.join("plasmashell-restart-notify.json");
        let lock_path = dir.join("plasmashell-restart-notify.lock");
        let icon_dir = dir.join("icons");
        fs::write(&invocation_id_path, "0123456789abcdef0123456789abcdef\n").unwrap();
        write_executable(
            &systemctl,
            &format!(
                "#!/bin/sh\nif [ \"$2\" = \"show\" ]; then cat '{}'; exit 0; fi\nprintf '%s\\n' \"$*\" >> '{}'\nexit 0\n",
                invocation_id_path.display(),
                restart_log.display(),
            ),
        );

        let held = FileLock::try_acquire_exclusive(&lock_path, "test lock")
            .unwrap()
            .expect("held lock");
        assert_eq!(
            spawn_plasmashell_restart_notification_with(
                &systemctl,
                &lock_path,
                &state_path,
                &icon_dir,
                None,
            ),
            Ok(PlasmashellRestartNotification::AlreadyPending)
        );
        assert!(
            !icon_dir.exists(),
            "deduplicated notification must not write tray icon"
        );
        drop(held);

        let Some(sni_bus) = MockSniBus::start_and_auto_activate() else {
            eprintln!("skipping restart notification D-Bus dedup test: dbus-daemon unavailable");
            return;
        };

        assert_eq!(
            spawn_plasmashell_restart_notification_with(
                &systemctl,
                &lock_path,
                &state_path,
                &icon_dir,
                Some(&sni_bus.address),
            ),
            Ok(PlasmashellRestartNotification::Sent)
        );
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            let notified = sni_bus.registration_count() == 1;
            let restarted = fs::read_to_string(&restart_log)
                .is_ok_and(|text| text.contains("--user restart plasma-plasmashell.service"));
            if notified && restarted {
                break;
            }
            if Instant::now() >= deadline {
                panic!(
                    "notification/restart did not run: registrations={} restart={:?}",
                    sni_bus.registration_count(),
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
        assert!(icon_dir.join(format!("{INSTALLER_ICON_NAME}.svg")).is_file());
        assert_eq!(
            spawn_plasmashell_restart_notification_with(
                &systemctl,
                &lock_path,
                &state_path,
                &icon_dir,
                Some(&sni_bus.address),
            ),
            Ok(PlasmashellRestartNotification::AlreadyPending)
        );
        assert_eq!(sni_bus.registration_count(), 1);

        fs::write(&invocation_id_path, "fedcba9876543210fedcba9876543210\n").unwrap();
        assert_eq!(
            spawn_plasmashell_restart_notification_with(
                &systemctl,
                &lock_path,
                &state_path,
                &icon_dir,
                Some(&sni_bus.address),
            ),
            Ok(PlasmashellRestartNotification::Sent)
        );
        let second_deadline = Instant::now() + Duration::from_secs(5);
        while (sni_bus.registration_count() < 2
            || fs::read_to_string(&restart_log)
                .is_ok_and(|text| text.matches("--user restart plasma-plasmashell.service").count() < 2)
            || FileLock::is_locked(&lock_path, "test lock").unwrap_or(false))
            && Instant::now() < second_deadline
        {
            std::thread::sleep(Duration::from_millis(20));
        }
        assert_eq!(sni_bus.registration_count(), 2);
        assert_eq!(
            fs::read_to_string(&restart_log)
                .unwrap()
                .matches("--user restart plasma-plasmashell.service")
                .count(),
            2
        );
    }

    #[test]
    fn restart_notification_state_is_versioned_and_refuses_corrupt_or_future_files() {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!(
            "commonui-notify-state-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir_all(&dir).unwrap();
        let state_path = dir.join("plasmashell-restart-notify.json");

        // Legacy unversioned state: unknown top-level and nested keys survive.
        fs::write(
            &state_path,
            r#"{"pending_restart":{"invocation_id":"0123456789abcdef0123456789abcdef","notified":false,"extra":"keep"},"future_top":{"nested":true}}"#,
        )
        .unwrap();
        let invocation = "0123456789abcdef0123456789abcdef";
        assert!(!restart_notification_is_pending(&state_path, invocation));
        assert!(write_restart_notification_state(&state_path, invocation, true).is_ok());
        let migrated: serde_json::Value =
            serde_json::from_str(&fs::read_to_string(&state_path).unwrap()).unwrap();
        assert_eq!(migrated["schema_version"], serde_json::json!(1));
        assert_eq!(migrated["pending_restart"]["notified"], serde_json::json!(true));
        assert_eq!(migrated["pending_restart"]["extra"], serde_json::json!("keep"));
        assert_eq!(migrated["future_top"]["nested"], serde_json::json!(true));
        assert!(restart_notification_is_pending(&state_path, invocation));
        // Re-running the write is idempotent.
        assert!(write_restart_notification_state(&state_path, invocation, true).is_ok());
        assert_eq!(
            serde_json::from_str::<serde_json::Value>(&fs::read_to_string(&state_path).unwrap())
                .unwrap(),
            migrated
        );

        // A higher revision still loads known fields but is never overwritten.
        let future = serde_json::json!({
            "schema_version": 2,
            "pending_restart": {
                "invocation_id": invocation,
                "notified": false,
                "future_field": 7
            },
            "unknown": true
        });
        let future_text = serde_json::to_string_pretty(&future).unwrap();
        fs::write(&state_path, &future_text).unwrap();
        assert!(!restart_notification_is_pending(&state_path, invocation));
        assert!(write_restart_notification_state(&state_path, invocation, true).is_err());
        assert_eq!(fs::read_to_string(&state_path).unwrap(), future_text);

        let future_notified = serde_json::json!({
            "schema_version": 2,
            "pending_restart": {"invocation_id": invocation, "notified": true}
        });
        fs::write(&state_path, serde_json::to_string(&future_notified).unwrap()).unwrap();
        assert!(restart_notification_is_pending(&state_path, invocation));

        // Malformed state is preserved verbatim on write.
        let corrupt = "{ not valid json";
        fs::write(&state_path, corrupt).unwrap();
        assert!(!restart_notification_is_pending(&state_path, invocation));
        assert!(write_restart_notification_state(&state_path, invocation, true).is_err());
        assert_eq!(fs::read_to_string(&state_path).unwrap(), corrupt);

        let _ = fs::remove_dir_all(dir);
    }
}
