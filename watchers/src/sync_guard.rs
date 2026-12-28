//! Sync guard helpers for runtime paths that read or write the shared dotfiles-sync checkout.
//!
//! The desktop services are gated by systemd `ExecStartPre=dotfiles-sync-gate`, but Chrome's
//! Native Messaging host and one-shot CLI helpers can touch the synced checkout without going
//! through that unit. These helpers reuse the same gate and `.git/dotfiles-sync.lock` writer
//! lock as the rest of the stack.

use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

pub(crate) fn sync_repo_root() -> Option<PathBuf> {
    env::var_os("DOTFILES_SYNC_REPO")
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
}

fn gate_path() -> Option<PathBuf> {
    if let Some(home) = env::var_os("HOME") {
        let local = PathBuf::from(home).join(".local/bin/dotfiles-sync-gate");
        if local.is_file() {
            return Some(local);
        }
    }
    let system = PathBuf::from("/usr/bin/dotfiles-sync-gate");
    if system.is_file() {
        return Some(system);
    }
    let path = env::var_os("PATH")?;
    env::split_paths(&path)
        .map(|directory| directory.join("dotfiles-sync-gate"))
        .find(|candidate| candidate.is_file())
}

/// Run the sync gate when `DOTFILES_SYNC_REPO` is configured.
///
/// Without a configured sync repo the runtime paths use their per-user XDG fallback locations
/// and never touch shared data, so no gate is needed.
pub(crate) fn require_gate_if_configured(app: &str) -> Result<(), i32> {
    if sync_repo_root().is_none() {
        return Ok(());
    }
    let Some(gate) = gate_path() else {
        eprintln!("watchers: dotfiles-sync-gate is missing; refusing to access DOTFILES_SYNC_REPO");
        return Err(1);
    };
    match Command::new(&gate)
        .arg("--app")
        .arg(app)
        .status()
    {
        Ok(status) if status.success() => Ok(()),
        Ok(status) => {
            eprintln!(
                "watchers: dotfiles-sync-gate failed for {app} with status {}",
                status.code().unwrap_or(1)
            );
            Err(status.code().unwrap_or(1))
        }
        Err(error) => {
            eprintln!(
                "watchers: could not run dotfiles-sync-gate ({}): {error}",
                gate.display()
            );
            Err(1)
        }
    }
}

pub(crate) struct RepoLock {
    _lock: rust_common::fs_util::FileLock,
}

fn resolve_git_dir(repo: &Path) -> Option<PathBuf> {
    let entry = repo.join(".git");
    if entry.is_dir() {
        return Some(entry);
    }
    if !entry.is_file() {
        return None;
    }
    let text = fs::read_to_string(&entry).ok()?;
    let raw = text.trim().strip_prefix("gitdir:")?.trim();
    if raw.is_empty() {
        return None;
    }
    let path = PathBuf::from(raw);
    let git_dir = if path.is_absolute() {
        path
    } else {
        repo.join(path)
    };
    git_dir.is_dir().then_some(git_dir)
}

/// Acquire the same exclusive writer lock used by `dotfiles-sync-gate` and
/// MyToolbox whenever `path` lives inside the configured shared repository.
pub(crate) fn lock_sync_repo_for_path(path: &Path) -> Result<Option<RepoLock>, String> {
    let Some(repo) = sync_repo_root() else {
        return Ok(None);
    };
    if !path.starts_with(&repo) {
        return Ok(None);
    }
    lock_sync_repo_at(&repo)
}

fn lock_sync_repo_at(repo: &Path) -> Result<Option<RepoLock>, String> {
    let Some(git_dir) = resolve_git_dir(repo) else {
        return Ok(None);
    };
    let lock_path = git_dir.join("dotfiles-sync.lock");
    let lock = rust_common::fs_util::FileLock::acquire_exclusive(
        &lock_path,
        &format!("sync repo lock {}", lock_path.display()),
    )?;
    Ok(Some(RepoLock { _lock: lock }))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs::OpenOptions;
    use std::os::unix::io::AsRawFd;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_DIR: AtomicU64 = AtomicU64::new(0);

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            let path = env::temp_dir().join(format!(
                "watchers-sync-guard-{}-{}",
                std::process::id(),
                NEXT_DIR.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn resolves_linked_worktree_git_dir_and_locks_shared_file() {
        let root = TestDir::new();
        let worktree = root.0.join("worktree");
        let git_dir = root.0.join("real-git-dir");
        fs::create_dir_all(&worktree).unwrap();
        fs::create_dir_all(&git_dir).unwrap();
        fs::write(worktree.join(".git"), format!("gitdir: {}\n", git_dir.display())).unwrap();

        let guard = lock_sync_repo_at(&worktree).unwrap().unwrap();
        let lock_path = git_dir.join("dotfiles-sync.lock");
        let probe = OpenOptions::new()
            .read(true)
            .write(true)
            .open(&lock_path)
            .unwrap();
        let contention = unsafe {
            libc::flock(probe.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB)
        };
        assert_eq!(contention, -1);
        drop(guard);
        // A forked test child can hold an inherited CLOEXEC descriptor for a
        // moment after the guard is dropped; wait for it to exec/exit.
        let deadline = std::time::Instant::now() + std::time::Duration::from_secs(1);
        let released = loop {
            let result = unsafe { libc::flock(probe.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) };
            if result == 0 || std::time::Instant::now() >= deadline {
                break result;
            }
            std::thread::sleep(std::time::Duration::from_millis(5));
        };
        assert_eq!(released, 0);
        unsafe { libc::flock(probe.as_raw_fd(), libc::LOCK_UN) };
    }

    #[test]
    fn skips_locking_outside_a_git_checkout() {
        let root = TestDir::new();
        assert!(lock_sync_repo_at(&root.0).unwrap().is_none());
    }

    #[test]
    fn refuses_a_symlink_lock_file() {
        use std::os::unix::fs::symlink;

        let root = TestDir::new();
        let repo = root.0.join("repo");
        let git_dir = repo.join(".git");
        fs::create_dir_all(&git_dir).unwrap();
        let target = root.0.join("outside.lock");
        fs::write(&target, b"keep").unwrap();
        symlink(&target, git_dir.join("dotfiles-sync.lock")).unwrap();

        let error = match lock_sync_repo_at(&repo) {
            Ok(_) => panic!("a symlink lock must be refused"),
            Err(error) => error,
        };
        assert!(error.contains("must not be a symlink"), "{error}");
        assert_eq!(fs::read(&target).unwrap(), b"keep");
    }
}
