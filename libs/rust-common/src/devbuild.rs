//! Development-build markers shared by the desktop Rust applications.
//!
//! Everything here is inert unless the crate is built with the `dev-build`
//! feature (forwarded from the Makefiles when `DEV=1`).

use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

/// Reserved `notify-send --replace-id` slots so each daemon keeps one toast.
pub const NOTIFY_ID_WATCHLISTD: u32 = 910001;
pub const NOTIFY_ID_MYTOOLBOX: u32 = 910002;
pub const NOTIFY_ID_WATCHERS: u32 = 910003;
pub const NOTIFY_ID_EVERYTHING_SEARCH_HDD_INDEXER: u32 = 910004;
pub const NOTIFY_ID_SOUNDBOARD: u32 = 910005;

pub const DEVELOPMENT_SUFFIX: &str = " (DEVELOPMENT)";
pub const DEVELOPMENT_BODY: &str = "Running development build";

/// True when this binary was compiled with the `dev-build` feature.
pub fn is_dev_build() -> bool {
    cfg!(feature = "dev-build")
}

/// Appends the development marker when `development` is true. Empty titles and
/// titles that already end in the marker are left unchanged.
pub fn format_dev_title(raw: &str, development: bool) -> String {
    if !development || raw.is_empty() || raw.ends_with(DEVELOPMENT_SUFFIX) {
        return raw.to_string();
    }
    format!("{raw}{DEVELOPMENT_SUFFIX}")
}

/// `format_dev_title(raw, is_dev_build())`.
pub fn development_title(raw: &str) -> String {
    format_dev_title(raw, is_dev_build())
}

/// Replaces the app's critical development-build notification when compiled
/// with `dev-build`. Production builds, tests, and one-shot CLI paths are
/// no-ops; failures never abort startup.
pub fn notify_dev_startup(app: &str, base_id: u32) {
    if !is_dev_build() || std::env::var_os("DOTFILES_SKIP_DEV_NOTIFY").is_some() {
        return;
    }
    if std::env::args()
        .next()
        .is_some_and(|arg| arg.ends_with(".test"))
    {
        return;
    }
    let runtime_dir = dev_runtime_dir();
    let _ = notify_dev_startup_with(
        Path::new("notify-send"),
        app,
        base_id,
        runtime_dir.as_deref(),
    );
}

fn dev_runtime_dir() -> Option<PathBuf> {
    match std::env::var_os("XDG_RUNTIME_DIR") {
        Some(value) if !value.is_empty() => Some(PathBuf::from(value)),
        _ => Some(std::env::temp_dir()),
    }
}

fn dev_notify_slug(app: &str) -> String {
    let mut slug = String::new();
    let mut previous_dash = false;
    for character in app.trim().to_lowercase().chars() {
        if character.is_ascii_alphanumeric() {
            slug.push(character);
            previous_dash = false;
        } else if !previous_dash {
            slug.push('-');
            previous_dash = true;
        }
    }
    let trimmed = slug.trim_matches('-');
    if trimmed.is_empty() {
        "app".to_string()
    } else {
        trimmed.to_string()
    }
}

fn dev_notify_id_path(runtime_dir: &Path, app: &str) -> PathBuf {
    runtime_dir.join(format!("{}-dev-notify.id", dev_notify_slug(app)))
}

fn read_dev_notify_id(path: &Path) -> u32 {
    fs::read_to_string(path)
        .ok()
        .and_then(|content| content.trim().parse::<u32>().ok())
        .unwrap_or(0)
}

fn write_dev_notify_id(path: &Path, id: u32) {
    if id == 0 {
        return;
    }
    #[cfg(unix)]
    {
        let _ = crate::fs_util::atomic_write(path, format!("{id}\n").as_bytes(), 0o600);
    }
    #[cfg(not(unix))]
    {
        if let Some(parent) = path.parent() {
            if fs::create_dir_all(parent).is_err() {
                return;
            }
        }
        let temporary = path.with_extension(format!("id.tmp-{}", std::process::id()));
        if fs::write(&temporary, format!("{id}\n")).is_ok() {
            if fs::rename(&temporary, path).is_err() {
                let _ = fs::remove_file(&temporary);
            }
        }
    }
}

fn notify_dev_startup_with(
    notify_send: &Path,
    app: &str,
    base_id: u32,
    runtime_dir: Option<&Path>,
) -> Result<(), String> {
    let app = app.trim();
    if app.is_empty() || base_id == 0 {
        return Err("development notification: app name and replace ID are required".to_string());
    }
    let runtime_dir = runtime_dir.filter(|path| !path.as_os_str().is_empty());
    let replace_id = runtime_dir
        .map(|directory| read_dev_notify_id(&dev_notify_id_path(directory, app)))
        .filter(|id| *id != 0)
        .unwrap_or(base_id);
    let replace_id_text = replace_id.to_string();
    let title = format!("{app}{DEVELOPMENT_SUFFIX}");
    let output = Command::new(notify_send)
        .args([
            "-a",
            app,
            "-u",
            "critical",
            "-r",
            replace_id_text.as_str(),
            "-p",
            title.as_str(),
            DEVELOPMENT_BODY,
        ])
        .output()
        .map_err(|error| format!("notify-send: {error}"))?;
    if !output.status.success() {
        return Err(format!(
            "notify-send exited with {}",
            output.status.code().unwrap_or(-1)
        ));
    }
    if let Some(directory) = runtime_dir {
        if let Some(id) = String::from_utf8_lossy(&output.stdout)
            .lines()
            .map(str::trim)
            .filter(|line| !line.is_empty())
            .find_map(|line| line.parse::<u32>().ok())
            .filter(|id| *id != 0)
        {
            write_dev_notify_id(&dev_notify_id_path(directory, app), id);
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn test_directory(label: &str) -> PathBuf {
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|duration| duration.as_nanos())
            .unwrap_or(0);
        let directory = std::env::temp_dir().join(format!(
            "rust-common-devbuild-{label}-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir_all(&directory).expect("create test directory");
        directory
    }

    #[test]
    fn formats_development_titles() {
        assert_eq!(format_dev_title("Watchers", false), "Watchers");
        assert_eq!(format_dev_title("Watchers", true), "Watchers (DEVELOPMENT)");
        assert_eq!(format_dev_title("", true), "");
        assert_eq!(
            format_dev_title("Watchers (DEVELOPMENT)", true),
            "Watchers (DEVELOPMENT)"
        );
        assert_eq!(
            format_dev_title("Watchers", is_dev_build()),
            development_title("Watchers")
        );
    }

    #[cfg(unix)]
    #[test]
    fn formats_dev_notify_args_and_persists_printed_id() {
        use std::os::unix::fs::PermissionsExt;

        let directory = test_directory("args");
        let capture = directory.join("args");
        let helper = directory.join("notify-send");
        let script = format!(
            "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"{}\"\nprintf '4242\\n'\n",
            capture.display()
        );
        fs::write(&helper, script).expect("write mock notify-send");
        fs::set_permissions(&helper, fs::Permissions::from_mode(0o700))
            .expect("make mock executable");

        notify_dev_startup_with(&helper, "watchers", NOTIFY_ID_WATCHERS, Some(&directory))
            .expect("first notification");
        let arguments = fs::read_to_string(&capture).expect("read captured arguments");
        assert_eq!(
            arguments,
            "-a\nwatchers\n-u\ncritical\n-r\n910003\n-p\nwatchers (DEVELOPMENT)\nRunning development build\n"
        );
        let persisted = fs::read_to_string(directory.join("watchers-dev-notify.id"))
            .expect("read persisted ID");
        assert_eq!(persisted.trim(), "4242");

        notify_dev_startup_with(&helper, "watchers", NOTIFY_ID_WATCHERS, Some(&directory))
            .expect("second notification");
        let arguments = fs::read_to_string(&capture).expect("read captured arguments");
        assert_eq!(
            arguments,
            "-a\nwatchers\n-u\ncritical\n-r\n4242\n-p\nwatchers (DEVELOPMENT)\nRunning development build\n"
        );
        let _ = fs::remove_dir_all(directory);
    }

    #[cfg(unix)]
    #[test]
    fn sanitizes_app_name_for_id_file() {
        use std::os::unix::fs::PermissionsExt;

        let directory = test_directory("slug");
        let helper = directory.join("notify-send");
        fs::write(&helper, "#!/bin/sh\nprintf '77\\n'\n").expect("write mock notify-send");
        fs::set_permissions(&helper, fs::Permissions::from_mode(0o700))
            .expect("make mock executable");
        notify_dev_startup_with(&helper, "My Toolbox", NOTIFY_ID_MYTOOLBOX, Some(&directory))
            .expect("notification");
        assert_eq!(
            fs::read_to_string(directory.join("my-toolbox-dev-notify.id"))
                .expect("sanitized ID file")
                .trim(),
            "77"
        );
        let _ = fs::remove_dir_all(directory);
    }

    #[test]
    fn missing_notify_send_is_an_error_for_the_public_noop_wrapper() {
        let directory = test_directory("missing");
        let missing = directory.join("does-not-exist");
        let error =
            notify_dev_startup_with(&missing, "watchers", NOTIFY_ID_WATCHERS, Some(&directory))
                .expect_err("missing helper must fail");
        assert!(error.contains("notify-send"));
        let _ = fs::remove_dir_all(directory);
    }
}
