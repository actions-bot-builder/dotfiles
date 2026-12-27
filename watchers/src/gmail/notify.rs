//! Desktop notifications and the lightweight mail viewer for the Gmail watcher.
//!
//! `notify-send` receives a `View` action plus a `desktop-entry` hint pointing
//! at `watchers.desktop`, so KDE Plasma keeps the action on notifications moved
//! to history. Clicking View opens `kdialog --textbox` (or zenity) with the
//! decoded title, sender and body.

use super::store::Mail;
use std::env;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::fs::{OpenOptionsExt, PermissionsExt};
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};
use std::thread;
use std::time::{SystemTime, UNIX_EPOCH};

pub const DESKTOP_ENTRY: &str = "watchers";
pub const VIEW_ACTION: &str = "view";
const VIEW_ACTION_LABEL: &str = "View";

static NEXT_VIEWER_FILE: AtomicU64 = AtomicU64::new(0);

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
    if value.is_empty() { default } else { value }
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

pub fn notify_mail_async(mail: Mail) {
    let spawned = thread::Builder::new()
        .name("gmail-notify".to_string())
        .spawn(move || {
            let result = handle_notification_with(
                Path::new("notify-send"),
                &mail,
                DESKTOP_ENTRY,
                &mut |mail| {
                    if let Err(error) = show_mail(mail) {
                        eprintln!("watchers gmail: could not open mail viewer: {error}");
                    }
                },
            );
            if let Err(error) = result {
                eprintln!("watchers gmail: {error}");
            }
        });
    if let Err(error) = spawned {
        eprintln!("watchers gmail: could not start notification thread: {error}");
    }
}

pub fn viewer_text(mail: &Mail) -> String {
    let subject = fallback(mail.subject.trim(), "(no subject)");
    let sender = fallback(mail.from.trim(), "(unknown sender)");
    let body = if mail.body.trim().is_empty() {
        "(no text content)"
    } else {
        mail.body.trim()
    };
    format!("Subject: {subject}\nFrom: {sender}\n\n{body}")
}

pub fn viewer_args(program_name: &str, file: &Path, title: &str) -> Vec<String> {
    if program_name.to_ascii_lowercase().contains("zenity") {
        vec![
            "--title".to_string(),
            title.to_string(),
            "--text-info".to_string(),
            "--filename".to_string(),
            file.to_string_lossy().into_owned(),
            "--width".to_string(),
            "760".to_string(),
            "--height".to_string(),
            "540".to_string(),
        ]
    } else {
        vec![
            "--title".to_string(),
            title.to_string(),
            "--textbox".to_string(),
            file.to_string_lossy().into_owned(),
            "760".to_string(),
            "540".to_string(),
        ]
    }
}

pub fn show_mail(mail: &Mail) -> Result<(), String> {
    let program = select_viewer_program()?;
    show_mail_with(mail, &program)
}

pub fn show_mail_with(mail: &Mail, program: &Path) -> Result<(), String> {
    let subject = fallback(mail.subject.trim(), "(no subject)");
    let title = format!("Watchers — {subject}");
    let file = write_viewer_file(mail)?;
    let program_name = program
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .unwrap_or_default();
    let args = viewer_args(&program_name, &file, &title);
    let status = Command::new(program).args(&args).status();
    let _ = fs::remove_file(&file);
    match status {
        Ok(_) => Ok(()),
        Err(error) => Err(format!("could not start {}: {error}", program.display())),
    }
}

fn select_viewer_program() -> Result<PathBuf, String> {
    if let Some(override_program) = env::var_os("WATCHERS_GMAIL_VIEWER") {
        if !override_program.is_empty() {
            let path = PathBuf::from(override_program);
            if is_executable(&path) {
                return Ok(path);
            }
            return Err(format!(
                "WATCHERS_GMAIL_VIEWER is not executable: {}",
                path.display()
            ));
        }
    }
    let path_env = env::var_os("PATH").unwrap_or_default();
    let directories: Vec<PathBuf> = env::split_paths(&path_env).collect();
    for name in ["kdialog", "zenity"] {
        for directory in &directories {
            let candidate = directory.join(name);
            if is_executable(&candidate) {
                return Ok(candidate);
            }
        }
    }
    Err("no mail viewer found; install kdialog or zenity".to_string())
}

fn is_executable(path: &Path) -> bool {
    fs::metadata(path)
        .map(|metadata| {
            metadata.is_file() && metadata.permissions().mode() & 0o111 != 0
        })
        .unwrap_or(false)
}

fn viewer_temp_dir() -> PathBuf {
    if let Some(runtime) = env::var_os("XDG_RUNTIME_DIR") {
        if !runtime.is_empty() {
            let path = PathBuf::from(runtime);
            if path.is_dir() {
                return path;
            }
        }
    }
    env::temp_dir()
}

fn write_viewer_file(mail: &Mail) -> Result<PathBuf, String> {
    let directory = viewer_temp_dir();
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_nanos())
        .unwrap_or(0);
    let file = directory.join(format!(
        "watchers-gmail-{}-{}-{nanos}.txt",
        std::process::id(),
        NEXT_VIEWER_FILE.fetch_add(1, Ordering::Relaxed)
    ));
    let mut handle = OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(0o600)
        .open(&file)
        .map_err(|error| format!("could not create viewer file: {error}"))?;
    let result = handle
        .write_all(viewer_text(mail).as_bytes())
        .and_then(|_| handle.sync_all());
    drop(handle);
    if let Err(error) = result {
        let _ = fs::remove_file(&file);
        return Err(format!("could not write viewer file: {error}"));
    }
    Ok(file)
}

#[cfg(test)]
mod tests {
    use super::{
        handle_notification_with, notification_args, show_mail_with, viewer_args, viewer_text,
        DESKTOP_ENTRY,
    };
    use crate::gmail::store::Mail;
    use std::cell::RefCell;
    use std::fs;
    use std::os::unix::fs::PermissionsExt;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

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
        assert_eq!(args, vec![
            "--urgency=normal",
            "--app-name=Watchers",
            "--icon=mail-unread",
            "--hint=string:desktop-entry:watchers",
            "--hint=boolean:resident:true",
            "--action=view=View",
            "--wait",
            "New mail from Alice <alice@example.com>",
            "Invoice ready\nFirst line of the message",
        ]);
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
    fn viewer_shows_title_sender_and_body_with_kdialog_or_zenity_args() {
        let mail = sample_mail();
        let text = viewer_text(&mail);
        assert_eq!(
            text,
            "Subject: Invoice ready\nFrom: Alice <alice@example.com>\n\nFirst line of the message\nSecond line"
        );
        let file = PathBuf::from("/tmp/mail.txt");
        let kdialog = viewer_args("kdialog", &file, "Watchers — Invoice ready");
        assert_eq!(kdialog[0], "--title");
        assert_eq!(kdialog[2], "--textbox");
        assert_eq!(kdialog[3], "/tmp/mail.txt");
        let zenity = viewer_args("zenity", &file, "Watchers — Invoice ready");
        assert!(zenity.contains(&"--text-info".to_string()));
        assert!(zenity.contains(&"/tmp/mail.txt".to_string()));
    }

    #[test]
    fn show_mail_writes_private_temp_file_and_cleans_up() {
        let directory = TempDir::new();
        let capture = directory.0.join("viewed");
        let viewer = directory.0.join("kdialog");
        fs::write(
            &viewer,
            format!(
                "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"{}\"\ncat \"$4\" > \"{}\"\n",
                capture.display(),
                capture.with_extension("text").display()
            ),
        )
        .unwrap();
        fs::set_permissions(&viewer, fs::Permissions::from_mode(0o700)).unwrap();
        let mail = sample_mail();
        show_mail_with(&mail, &viewer).unwrap();
        let args = fs::read_to_string(&capture).unwrap();
        let lines: Vec<&str> = args.lines().collect();
        assert_eq!(lines[0], "--title");
        assert_eq!(lines[1], "Watchers — Invoice ready");
        assert_eq!(lines[2], "--textbox");
        let temp_path = PathBuf::from(lines[3]);
        assert!(!temp_path.exists(), "viewer temp file should be removed");
        let text = fs::read_to_string(capture.with_extension("text")).unwrap();
        assert!(text.contains("Subject: Invoice ready"));
        assert!(text.contains("Alice <alice@example.com>"));
        assert!(text.contains("First line of the message"));
    }
}
