//! Focus snapshot, process inspection and stream-matching rules.
//!
//! All of this used to be a pile of `cat /tmp/FocusNotifier/*.txt`, `ps` and `pactl` text
//! scraping inside the bash daemon. Everything here reads `/proc` directly.

use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};

use super::config::config;

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Focus {
    pub pid: Option<u32>,
    pub pname: String,
    pub wclass: String,
    pub wname: String,
}

pub fn state_dir() -> PathBuf {
    PathBuf::from(
        std::env::var("FOCUS_WATCHER_STATE_DIR").unwrap_or_else(|_| config().state_dir.clone()),
    )
}

pub fn mute_lock_dir() -> PathBuf {
    PathBuf::from(
        std::env::var("APP_WATCHER_LOCK_DIR").unwrap_or_else(|_| config().mute_lock_dir.clone()),
    )
}

pub fn read_focus() -> Focus {
    read_focus_at(&state_dir())
}

pub fn read_focus_at(dir: &Path) -> Focus {
    let raw_pid = read_trimmed(&dir.join("pid.txt"));
    let pid = if raw_pid == "unknown" {
        None
    } else {
        raw_pid.parse().ok()
    };
    Focus {
        pid,
        pname: read_trimmed(&dir.join("pname.txt")),
        wclass: read_trimmed(&dir.join("wclass.txt")),
        wname: read_trimmed(&dir.join("wname.txt")),
    }
}

fn read_trimmed(path: &Path) -> String {
    fs::read_to_string(path)
        .map(|text| text.trim().to_string())
        .unwrap_or_default()
}

/// `comm` as the kernel reports it, which is what the window listener used `ps` for.
pub fn proc_comm(pid: u32) -> Option<String> {
    let comm = fs::read_to_string(format!("/proc/{pid}/comm")).ok()?;
    let comm = comm.trim().to_string();
    (!comm.is_empty()).then_some(comm)
}

/// Fields of `/proc/<pid>/stat` that follow the (possibly spaced) command name.
fn proc_stat_fields(pid: u32) -> Option<Vec<String>> {
    let stat = fs::read_to_string(format!("/proc/{pid}/stat")).ok()?;
    let rest = &stat[stat.rfind(')')? + 1..];
    Some(rest.split_whitespace().map(str::to_string).collect())
}

pub fn proc_ppid(pid: u32) -> Option<u32> {
    proc_stat_fields(pid)?.get(1)?.parse().ok()
}

pub fn proc_pgid(pid: u32) -> Option<u32> {
    proc_stat_fields(pid)?.get(2)?.parse().ok()
}

/// Active window PID plus every descendant, used by the per-app volume/mute commands.
pub fn descendants(root: u32) -> HashSet<u32> {
    let mut children: HashMap<u32, Vec<u32>> = HashMap::new();
    if let Ok(entries) = fs::read_dir("/proc") {
        for entry in entries.flatten() {
            let Some(name) = entry.file_name().to_str().map(str::to_string) else {
                continue;
            };
            let Ok(pid) = name.parse::<u32>() else {
                continue;
            };
            if let Some(ppid) = proc_ppid(pid) {
                children.entry(ppid).or_default().push(pid);
            }
        }
    }

    let mut result = HashSet::new();
    let mut queue = vec![root];
    while let Some(pid) = queue.pop() {
        if !result.insert(pid) {
            continue;
        }
        if let Some(kids) = children.get(&pid) {
            queue.extend(kids.iter().copied());
        }
    }
    result
}

/// Lowercased, at least two characters long: process name, window class and window name.
pub fn match_names(focus: &Focus) -> HashSet<String> {
    [&focus.pname, &focus.wclass, &focus.wname]
        .into_iter()
        .map(|name| name.to_lowercase())
        .filter(|name| name.chars().count() >= 2)
        .collect()
}

pub fn is_mute_target(comm: &str) -> bool {
    config().is_mute_target(comm)
}

pub fn is_exception(focus: &Focus) -> bool {
    config().is_exception(focus)
}

pub fn is_mute_locked(name: &str) -> bool {
    !name.is_empty() && mute_lock_dir().join(name).exists()
}

pub fn set_mute_lock(name: &str, locked: bool) {
    if name.is_empty() {
        return;
    }
    let dir = mute_lock_dir();
    let _ = fs::create_dir_all(&dir);
    let path = dir.join(name);
    if locked {
        let _ = fs::write(path, "");
    } else {
        let _ = fs::remove_file(path);
    }
}

/// True when a sink input belongs to the focused window or one of its children.
pub fn sink_matches(sink: &SinkInfo, target_pids: &HashSet<u32>, names: &HashSet<String>) -> bool {
    if sink.pid.is_some_and(|pid| target_pids.contains(&pid)) {
        return true;
    }
    [&sink.app_name, &sink.node_name, &sink.binary]
        .into_iter()
        .map(|name| name.to_lowercase())
        .filter(|name| name.chars().count() >= 2)
        .any(|name| names.contains(&name))
}

/// Fields of a PulseAudio sink input that the focus logic needs.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct SinkInfo {
    pub pid: Option<u32>,
    pub app_name: String,
    pub node_name: String,
    pub binary: String,
}

impl SinkInfo {
    pub fn label(&self) -> String {
        [&self.app_name, &self.node_name, &self.binary]
            .into_iter()
            .find(|name| !name.is_empty())
            .cloned()
            .unwrap_or_else(|| "unknown".to_string())
    }
}

/// Resolves the focused PID, falling back to kdotool like the shell script did.
pub fn resolve_active_pid(focus: &Focus) -> Option<u32> {
    if let Some(pid) = focus.pid {
        return Some(pid);
    }
    let output = std::process::Command::new("kdotool")
        .args(["getactivewindow"])
        .output()
        .ok()?;
    let window = String::from_utf8_lossy(&output.stdout).trim().to_string();
    if window.is_empty() {
        return None;
    }
    let output = std::process::Command::new("kdotool")
        .args(["getwindowpid", &window])
        .output()
        .ok()?;
    String::from_utf8_lossy(&output.stdout).trim().parse().ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn focus(pname: &str, wclass: &str, wname: &str) -> Focus {
        Focus {
            pid: Some(100),
            pname: pname.to_string(),
            wclass: wclass.to_string(),
            wname: wname.to_string(),
        }
    }

    fn sink(pid: Option<u32>, app: &str, node: &str, binary: &str) -> SinkInfo {
        SinkInfo {
            pid,
            app_name: app.to_string(),
            node_name: node.to_string(),
            binary: binary.to_string(),
        }
    }

    #[test]
    fn names_are_lowercased_and_short_names_dropped() {
        let names = match_names(&focus("Konsole", "org.kde.konsole", "a"));
        assert!(names.contains("konsole"));
        assert!(names.contains("org.kde.konsole"));
        assert!(!names.contains("a"));
    }

    #[test]
    fn streams_match_on_pid_or_exact_name() {
        let focus = focus("mpv", "mpv", "video");
        let names = match_names(&focus);
        let mut pids = HashSet::new();
        pids.insert(100u32);

        assert!(sink_matches(&sink(Some(100), "", "", ""), &pids, &names));
        assert!(sink_matches(&sink(Some(5), "MPV", "", ""), &pids, &names));
        assert!(!sink_matches(&sink(Some(5), "mpv-something", "", ""), &pids, &names));
        assert!(!sink_matches(&sink(None, "chrome", "", ""), &pids, &names));
    }

    #[test]
    fn reads_current_process_stats() {
        let pid = std::process::id();
        assert!(proc_comm(pid).is_some());
        assert!(proc_pgid(pid).is_some());
        assert!(descendants(pid).contains(&pid));
    }

    #[test]
    fn focus_state_is_read_from_the_configured_directory() {
        let dir = std::env::temp_dir().join(format!("app-watcher-test-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("pid.txt"), "4242\n").unwrap();
        fs::write(dir.join("pname.txt"), "konsole\n").unwrap();
        fs::write(dir.join("wclass.txt"), "konsole\n").unwrap();
        fs::write(dir.join("wname.txt"), "zsh\n").unwrap();

        let parsed = read_focus_at(&dir);
        assert_eq!(parsed.pid, Some(4242));
        assert_eq!(parsed.pname, "konsole");
        assert_eq!(parsed.wname, "zsh");

        fs::write(dir.join("pid.txt"), "unknown\n").unwrap();
        assert_eq!(read_focus_at(&dir).pid, None);
        fs::remove_dir_all(&dir).unwrap();
    }
}
