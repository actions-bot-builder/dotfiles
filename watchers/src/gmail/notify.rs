//! Desktop notifications and launching the Slint mail viewer for Gmail.
//!
//! `notify-send` receives a `View` action plus a `desktop-entry` hint pointing
//! at `watchers.desktop`, so KDE Plasma keeps the action on notifications moved
//! to history. Clicking View spawns `watchers mail view <account>` as its own
//! process: the Slint window exits when closed while the watcher daemon keeps
//! idling every account. Accounts configured with `toast_notification: false`
//! never reach this module.

use super::store::Mail;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::OnceLock;
use std::thread;

pub const DESKTOP_ENTRY: &str = "watchers";
pub const EVENT_NEW_MAIL: &str = "new-mail";
pub const VIEW_ACTION: &str = "view";
const VIEW_ACTION_LABEL: &str = "View";
const NOTIFYRC_CONTENTS: &[u8] = include_bytes!("../../watchers.notifyrc");

fn notifyrc_path() -> PathBuf {
    let data_home = std::env::var_os("XDG_DATA_HOME")
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| {
            std::env::var_os("HOME")
                .filter(|value| !value.is_empty())
                .map(|home| PathBuf::from(home).join(".local/share"))
                .unwrap_or_else(|| PathBuf::from(".local/share"))
        });
    data_home.join("knotifications6").join("watchers.notifyrc")
}

/// Ensure Plasma's `knotifications6/watchers.notifyrc` exists so expired
/// notifications remain in KDE's notification history even after viewing.
pub fn ensure_notifyrc_installed() {
    static INSTALLED: OnceLock<()> = OnceLock::new();
    INSTALLED.get_or_init(|| {
        ensure_notifyrc_at(&notifyrc_path());
    });
}

fn ensure_notifyrc_at(path: &Path) {
    if std::fs::symlink_metadata(path).is_ok_and(|meta| meta.file_type().is_symlink()) {
        return;
    }
    if let Err(error) = rust_common::fs_util::atomic_write_if_changed(path, NOTIFYRC_CONTENTS, 0o644)
    {
        eprintln!(
            "watchers mail: could not write {}: {error}",
            path.display()
        );
    }
}

pub fn notification_args(mail: &Mail, desktop_entry: &str) -> Vec<String> {
    let sender = fallback(mail.from.trim(), "(unknown sender)");
    let subject = fallback(mail.subject.trim(), "(no subject)");
    let mut body = subject.to_string();
    if let Some(snippet) = mail
        .body
        .lines()
        .map(str::trim)
        .find(|line| !line.is_empty())
    {
        body.push('\n');
        body.push_str(&truncate_chars(snippet, 180));
    }
    vec![
        "--urgency=normal".to_string(),
        "--app-name=Watchers".to_string(),
        "--icon=mail-unread".to_string(),
        format!("--hint=string:desktop-entry:{desktop_entry}"),
        format!("--hint=string:x-kde-appname:{desktop_entry}"),
        format!("--hint=string:x-kde-eventId:{EVENT_NEW_MAIL}"),
        // Plasma keeps action buttons on notifications moved to history when
        // they are resident, including on versions before the 6.4 fix.
        "--hint=boolean:resident:true".to_string(),
        format!("--action={VIEW_ACTION}={VIEW_ACTION_LABEL}"),
        "--wait".to_string(),
        format!("New mail from {sender}"),
        body,
    ]
}

fn fallback<'a>(value: &'a str, default: &'a str) -> &'a str {
    if value.is_empty() {
        default
    } else {
        value
    }
}

fn truncate_chars(value: &str, max_chars: usize) -> String {
    if value.chars().count() <= max_chars {
        return value.to_string();
    }
    let mut truncated: String = value.chars().take(max_chars.saturating_sub(1)).collect();
    truncated.push('…');
    truncated
}

pub fn send_notification_with(program: &Path, args: &[String]) -> Result<String, String> {
    let output = Command::new(program)
        .args(args)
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
    let selected = String::from_utf8_lossy(&output.stdout)
        .lines()
        .map(str::trim)
        .find(|line| !line.is_empty())
        .unwrap_or("")
        .to_string();
    Ok(selected)
}

#[cfg(test)]
pub fn handle_notification_with(
    program: &Path,
    mail: &Mail,
    desktop_entry: &str,
    open_viewer: &mut dyn FnMut(&Mail),
) -> Result<String, String> {
    let args = notification_args(mail, desktop_entry);
    let action = send_notification_with(program, &args)?;
    if action == VIEW_ACTION {
        open_viewer(mail);
    }
    Ok(action)
}

pub fn notify_mail_async(account: String, mail: Mail) {
    ensure_notifyrc_installed();
    // Format the notification and drop the full mail body immediately so the
    // daemon does not retain message content while waiting on a click/dismiss.
    let (args, mail_id) = {
        let args = notification_args(&mail, DESKTOP_ENTRY);
        (args, mail.id)
    };
    let spawned = thread::Builder::new()
        .name("gmail-notify".to_string())
        .spawn(move || {
            let result = send_notification_with(Path::new("notify-send"), &args);
            match result {
                Ok(action) if action == VIEW_ACTION => {
                    let target = (!mail_id.is_empty()).then_some(mail_id.as_str());
                    if let Err(error) = spawn_viewer(&account, target) {
                        eprintln!(
                            "watchers mail: could not open mail viewer for {account}: {error}"
                        );
                    }
                }
                Ok(_) => {}
                Err(error) => {
                    eprintln!("watchers mail: {error}");
                }
            }
            drop(args);
            drop(mail_id);
            drop(account);
            crate::trim_process_heap();
        });
    if let Err(error) = spawned {
        eprintln!("watchers mail: could not start notification thread: {error}");
    }
}

/// Arguments for the viewer subprocess launched by the notification action.
pub fn viewer_args(account: &str, mail_id: Option<&str>) -> Vec<String> {
    let mut args = vec!["mail".to_string(), "view".to_string(), account.to_string()];
    if let Some(id) = mail_id.filter(|id| !id.is_empty()) {
        args.push("--mail-id".to_string());
        args.push(id.to_string());
    }
    args
}

/// Launch this binary's viewer as a separate process and reap it when the
/// window closes. The watcher daemon does not wait on or terminate with it.
pub fn spawn_viewer(account: &str, mail_id: Option<&str>) -> Result<(), String> {
    let program = std::env::current_exe()
        .map_err(|error| format!("could not locate watchers binary: {error}"))?;
    spawn_viewer_with(&program, account, mail_id)
}

fn spawn_viewer_with(program: &Path, account: &str, mail_id: Option<&str>) -> Result<(), String> {
    let mut child = Command::new(program)
        .args(viewer_args(account, mail_id))
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|error| format!("could not start {}: {error}", program.display()))?;
    let reaped = thread::Builder::new()
        .name("gmail-viewer-reaper".to_string())
        .spawn(move || {
            let _ = child.wait();
        });
    if let Err(error) = reaped {
        eprintln!("watchers mail: could not start viewer reaper: {error}");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{
        handle_notification_with, notification_args, spawn_viewer_with, viewer_args, DESKTOP_ENTRY,
    };
    use crate::gmail::store::Mail;
    use std::cell::RefCell;
    use std::fs;
    use std::os::unix::fs::PermissionsExt;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::time::{Duration, Instant};

    static NEXT_ID: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);
    impl TempDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-gmail-notify-{}-{}",
                std::process::id(),
                NEXT_ID.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }
    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn sample_mail() -> Mail {
        Mail {
            id: "7-1".to_string(),
            uid: 1,
            uidvalidity: 7,
            subject: "Invoice ready".to_string(),
            from: "Alice <alice@example.com>".to_string(),
            body: "\n  First line of the message\nSecond line".to_string(),
            received_at: 1,
            ..Mail::default()
        }
    }

    #[test]
    fn notification_args_include_view_action_and_desktop_entry_hint() {
        let args = notification_args(&sample_mail(), DESKTOP_ENTRY);
        assert_eq!(
            args,
            vec![
                "--urgency=normal",
                "--app-name=Watchers",
                "--icon=mail-unread",
                "--hint=string:desktop-entry:watchers",
                "--hint=string:x-kde-appname:watchers",
                "--hint=string:x-kde-eventId:new-mail",
                "--hint=boolean:resident:true",
                "--action=view=View",
                "--wait",
                "New mail from Alice <alice@example.com>",
                "Invoice ready\nFirst line of the message",
            ]
        );
    }

    #[test]
    fn notification_args_fall_back_and_truncate_preview() {
        let mut mail = sample_mail();
        mail.from = "  ".to_string();
        mail.subject = "".to_string();
        mail.body = format!("   {}\nsecond line", "y".repeat(250));
        let args = notification_args(&mail, DESKTOP_ENTRY);
        assert_eq!(args[9], "New mail from (unknown sender)");
        let body = &args[10];
        assert!(body.starts_with("(no subject)\n"));
        let preview = body.lines().nth(1).expect("preview line");
        assert_eq!(preview.chars().count(), 180);
        assert!(preview.ends_with('…'));

        mail.body = "  \n \n".to_string();
        let args = notification_args(&mail, DESKTOP_ENTRY);
        assert_eq!(args[10], "(no subject)");
    }

    #[test]
    fn clicking_view_opens_viewer_while_dismissal_does_not() {
        let directory = TempDir::new();
        let capture = directory.0.join("args");
        let helper = directory.0.join("notify-send");
        fs::write(
            &helper,
            format!(
                "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"{}\"\nprintf 'view\\n'\n",
                capture.display()
            ),
        )
        .unwrap();
        fs::set_permissions(&helper, fs::Permissions::from_mode(0o700)).unwrap();
        let mail = sample_mail();
        let opened = RefCell::new(Vec::new());
        let action = handle_notification_with(&helper, &mail, DESKTOP_ENTRY, &mut |mail| {
            opened.borrow_mut().push(mail.id.clone());
        })
        .unwrap();
        assert_eq!(action, "view");
        assert_eq!(opened.borrow().as_slice(), ["7-1"]);
        let captured = fs::read_to_string(&capture).unwrap();
        assert!(captured.contains("--action=view=View\n"));
        assert!(captured.contains("--hint=string:desktop-entry:watchers\n"));
        assert!(captured.contains("--hint=string:x-kde-appname:watchers\n"));
        assert!(captured.contains("--hint=string:x-kde-eventId:new-mail\n"));
        assert!(captured.contains("--hint=boolean:resident:true\n"));

        let dismiss = directory.0.join("dismiss");
        fs::write(&dismiss, "#!/bin/sh\nexit 0\n").unwrap();
        fs::set_permissions(&dismiss, fs::Permissions::from_mode(0o700)).unwrap();
        let opened = RefCell::new(Vec::new());
        let action = handle_notification_with(&dismiss, &mail, DESKTOP_ENTRY, &mut |mail| {
            opened.borrow_mut().push(mail.id.clone());
        })
        .unwrap();
        assert_eq!(action, "");
        assert!(opened.borrow().is_empty());

        let failing = directory.0.join("failing");
        fs::write(&failing, "#!/bin/sh\necho nope >&2\nexit 1\n").unwrap();
        fs::set_permissions(&failing, fs::Permissions::from_mode(0o700)).unwrap();
        let error = handle_notification_with(&failing, &mail, DESKTOP_ENTRY, &mut |_| {
            panic!("viewer must not open when notify-send fails")
        })
        .unwrap_err();
        assert!(error.contains("nope"));
    }

    #[test]
    fn viewer_launch_uses_account_cli_and_runs_as_separate_process() {
        assert_eq!(
            viewer_args("pushkaflow", None),
            vec![
                "mail".to_string(),
                "view".to_string(),
                "pushkaflow".to_string()
            ]
        );
        assert_eq!(
            viewer_args("pushkaflow", Some("42-107")),
            vec![
                "mail".to_string(),
                "view".to_string(),
                "pushkaflow".to_string(),
                "--mail-id".to_string(),
                "42-107".to_string(),
            ]
        );
        let directory = TempDir::new();
        let capture = directory.0.join("viewer-args");
        let viewer = directory.0.join("fake-watchers");
        fs::write(
            &viewer,
            format!(
                "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"{}\"\n",
                capture.display()
            ),
        )
        .unwrap();
        fs::set_permissions(&viewer, fs::Permissions::from_mode(0o700)).unwrap();
        // Parallel tests can fork while this helper script is being written,
        // briefly keeping a write descriptor open and causing ETXTBSY.
        let mut spawn_error = None;
        for _ in 0..50 {
            match spawn_viewer_with(&viewer, "pushkaflow", Some("42-107")) {
                Ok(()) => {
                    spawn_error = None;
                    break;
                }
                Err(error) if error.contains("Text file busy") => {
                    spawn_error = Some(error);
                    std::thread::sleep(Duration::from_millis(10));
                }
                Err(error) => panic!("unexpected viewer spawn error: {error}"),
            }
        }
        assert!(spawn_error.is_none(), "viewer spawn failed: {spawn_error:?}");
        let deadline = Instant::now() + Duration::from_secs(5);
        let mut captured = String::new();
        while Instant::now() < deadline {
            if let Ok(text) = fs::read_to_string(&capture) {
                captured = text;
                break;
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        assert_eq!(captured, "mail\nview\npushkaflow\n--mail-id\n42-107\n");
    }

    #[test]
    fn ensure_notifyrc_writes_file_and_preserves_symlinks() {
        let directory = TempDir::new();
        let dest = directory.0.join("knotifications6/watchers.notifyrc");
        super::ensure_notifyrc_at(&dest);
        let content = fs::read_to_string(&dest).unwrap();
        assert!(content.contains("[Event/new-mail]"));
        assert!(content.contains("Action=Popup"));

        let target = directory.0.join("linked.notifyrc");
        fs::write(&target, "custom").unwrap();
        let symlink_dest = directory.0.join("knotifications6/linked.notifyrc");
        std::os::unix::fs::symlink(&target, &symlink_dest).unwrap();
        super::ensure_notifyrc_at(&symlink_dest);
        assert!(fs::symlink_metadata(&symlink_dest).unwrap().file_type().is_symlink());
        assert_eq!(fs::read_to_string(&target).unwrap(), "custom");
    }
}
