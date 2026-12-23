//! Child-process lifecycle helpers.
//!
//! Helpers (e.g. `rga` and its per-file `rga-preproc` children) must not outlive
//! the search: each leads its own process group, is asked to die with the parent,
//! and the group is killed on exit.

use std::collections::HashSet;
use std::process::Child;
use std::process::Command;
use std::sync::Mutex;

use once_cell::sync::Lazy;

static CHILD_PGIDS: Lazy<Mutex<HashSet<i32>>> = Lazy::new(|| Mutex::new(HashSet::new()));

/// Spawns `cmd` as a process-group leader and registers the group for later termination.
#[cfg(unix)]
pub fn spawn_in_own_group(cmd: &mut Command) -> std::io::Result<(Child, i32)> {
    use std::os::unix::process::CommandExt;

    // SAFETY: both calls are async-signal-safe and only touch the child between fork and exec.
    unsafe {
        cmd.pre_exec(|| {
            if libc::setpgid(0, 0) != 0 {
                return Err(std::io::Error::last_os_error());
            }
            // Parent-death signal is Linux-specific; elsewhere the process group is still
            // killed explicitly by the search/shutdown code.
            #[cfg(target_os = "linux")]
            {
                if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL) != 0 {
                    return Err(std::io::Error::last_os_error());
                }
                // Close the race where the parent died between fork and prctl().
                if libc::getppid() == 1 {
                    libc::_exit(1);
                }
            }
            Ok(())
        });
    }

    let child = cmd.spawn()?;
    let pgid = child.id() as i32;
    register_group(pgid);
    Ok((child, pgid))
}

#[cfg(not(unix))]
pub fn spawn_in_own_group(cmd: &mut Command) -> std::io::Result<(Child, i32)> {
    let child = cmd.spawn()?;
    let pgid = child.id() as i32;
    register_group(pgid);
    Ok((child, pgid))
}

fn register_group(pgid: i32) {
    if let Ok(mut groups) = CHILD_PGIDS.lock() {
        groups.insert(pgid);
    }
}

/// Kills every process in `pgid` (including adapters such as `rga-preproc` that the child
/// spawned) and forgets the group.
pub fn kill_process_group(pgid: i32) {
    if let Ok(mut groups) = CHILD_PGIDS.lock() {
        groups.remove(&pgid);
    }
    kill_group_now(pgid);
}

#[cfg(unix)]
fn kill_group_now(pgid: i32) {
    if pgid <= 0 {
        return;
    }
    // SAFETY: signalling a process group we created ourselves.
    unsafe {
        libc::kill(-pgid, libc::SIGKILL);
    }
}

#[cfg(not(unix))]
fn kill_group_now(_pgid: i32) {}

/// Terminates every child process group still tracked. Called on GUI shutdown and from
/// signal handlers so helper processes never outlive the application.
pub fn kill_all_children() {
    let groups: Vec<i32> = match CHILD_PGIDS.lock() {
        Ok(mut groups) => groups.drain().collect(),
        Err(poisoned) => {
            let mut groups = poisoned.into_inner();
            groups.drain().collect()
        }
    };
    for pgid in groups {
        kill_group_now(pgid);
    }
}

/// Waits for `child`, killing its group as soon as `cancelled` is set. The group stays
/// registered; [`kill_process_group`] sweeps leftover adapters.
pub fn wait_or_cancel(
    child: &mut Child,
    pgid: i32,
    cancelled: &std::sync::atomic::AtomicBool,
    poll: std::time::Duration,
) -> Option<std::process::ExitStatus> {
    use std::sync::atomic::Ordering;

    loop {
        if cancelled.load(Ordering::Relaxed) {
            kill_group_now(pgid);
        }
        match child.try_wait() {
            Ok(Some(status)) => return Some(status),
            Ok(None) => std::thread::sleep(poll),
            Err(_) => return None,
        }
    }
}

/// The registry is shared with every other test in this binary, so a test may
/// only assert about the group it created: several of them spawn children in
/// parallel.
#[cfg(test)]
fn group_is_tracked(pgid: i32) -> bool {
    CHILD_PGIDS
        .lock()
        .map(|groups| groups.contains(&pgid))
        .unwrap_or(true)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::process::Stdio;
    use std::time::{Duration, Instant};

    /// `kill(-pgid, 0)` also succeeds for zombies, and a container's PID 1 may never
    /// reap them, so `/proc` decides whether a member is actually running.
    #[cfg(target_os = "linux")]
    fn process_group_has_live_members(pgid: i32) -> bool {
        let Ok(entries) = std::fs::read_dir("/proc") else {
            // SAFETY: plain libc probe.
            return unsafe { libc::kill(-pgid, 0) == 0 };
        };
        for entry in entries.flatten() {
            let name = entry.file_name();
            let Some(name) = name.to_str() else {
                continue;
            };
            if name.is_empty() || !name.bytes().all(|byte| byte.is_ascii_digit()) {
                continue;
            }
            let Ok(stat) = std::fs::read_to_string(entry.path().join("stat")) else {
                continue;
            };
            // `pid (comm) state ppid pgrp ...`: `comm` may contain spaces, so
            // parse from the last closing parenthesis.
            let Some((_, rest)) = stat.rsplit_once(')') else {
                continue;
            };
            let mut fields = rest.split_whitespace();
            let state = fields.next().unwrap_or_default();
            let Some(pgrp) = fields.nth(1).and_then(|pgrp| pgrp.parse::<i32>().ok()) else {
                continue;
            };
            if pgrp == pgid && state != "Z" && state != "X" {
                return true;
            }
        }
        false
    }

    #[cfg(all(unix, not(target_os = "linux")))]
    fn process_group_has_live_members(pgid: i32) -> bool {
        // SAFETY: plain libc probe.
        unsafe { libc::kill(-pgid, 0) == 0 }
    }

    #[cfg(unix)]
    #[test]
    fn spawned_child_runs_in_its_own_process_group() {
        let mut cmd = Command::new("sh");
        cmd.args(["-c", "sleep 30"]);
        let (mut child, pgid) = spawn_in_own_group(&mut cmd).expect("spawn");
        assert_eq!(pgid, child.id() as i32);

        // SAFETY: plain libc query.
        let group = unsafe { libc::getpgid(child.id() as i32) };
        assert_eq!(group, pgid, "child must lead its own process group");

        kill_process_group(pgid);
        let _ = child.wait();
        assert!(!group_is_tracked(pgid), "killed group is still tracked");
    }

    #[cfg(unix)]
    #[test]
    fn kill_process_group_terminates_grandchildren() {
        let mut cmd = Command::new("sh");
        cmd.args(["-c", "sleep 30 & wait"]).stdout(Stdio::null());
        let (mut child, pgid) = spawn_in_own_group(&mut cmd).expect("spawn");

        // Let the shell start its sleep child.
        std::thread::sleep(Duration::from_millis(100));
        kill_process_group(pgid);
        // Reap the group leader: a zombie would keep `kill(-pgid, 0)` succeeding forever.
        let _ = child.wait();

        let deadline = Instant::now() + Duration::from_secs(5);
        while Instant::now() < deadline {
            if !process_group_has_live_members(pgid) {
                return;
            }
            std::thread::sleep(Duration::from_millis(20));
        }
        panic!("process group {pgid} still alive after kill_process_group");
    }

    #[cfg(unix)]
    #[test]
    fn wait_or_cancel_kills_a_running_child_group() {
        let mut cmd = Command::new("sh");
        cmd.args(["-c", "sleep 30"]).stdout(Stdio::null());
        let (mut child, pgid) = spawn_in_own_group(&mut cmd).expect("spawn");

        let cancelled = std::sync::atomic::AtomicBool::new(false);
        std::thread::scope(|scope| {
            scope.spawn(|| {
                std::thread::sleep(Duration::from_millis(150));
                cancelled.store(true, std::sync::atomic::Ordering::Relaxed);
            });
            let start = Instant::now();
            let status = wait_or_cancel(&mut child, pgid, &cancelled, Duration::from_millis(20))
                .expect("child should be reaped");
            assert!(
                start.elapsed() < Duration::from_secs(5),
                "cancelling must kill the child instead of waiting for it"
            );
            assert!(!status.success());
        });

        kill_process_group(pgid);
        assert!(!group_is_tracked(pgid), "killed group is still tracked");
    }

    #[test]
    fn kill_all_children_drains_the_registry() {
        let mut cmd = Command::new("sh");
        cmd.args(["-c", "sleep 30"]);
        let (mut child, pgid) = spawn_in_own_group(&mut cmd).expect("spawn");
        kill_all_children();
        let _ = child.wait();
        assert!(!group_is_tracked(pgid), "drained group is still tracked");
    }
}
