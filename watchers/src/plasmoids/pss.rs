//! Demand-driven PSS collection using `/proc/<pid>/smaps_rollup`.

use crate::plasmoids::export::{Publisher, Status};
use crate::plasmoids::ipc::{self, CompletionSender};
use serde::Serialize;
use std::collections::{BTreeMap, HashMap};
use std::fs;
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{Receiver, RecvTimeoutError};
use std::time::{Duration, Instant};

const LEASE: Duration = Duration::from_secs(45);
const REFRESH: Duration = Duration::from_secs(10);

#[derive(Debug)]
pub enum Command {
    Subscribe {
        consumer: String,
        request_id: String,
    },
    Renew {
        consumer: String,
    },
    Unsubscribe {
        consumer: String,
    },
    Snapshot {
        request_id: String,
    },
}

#[derive(Clone, Debug, Serialize, PartialEq)]
pub struct Snapshot {
    pub rows: Vec<Row>,
    pub skipped: usize,
    pub swap_total: u64,
    pub swap_used: u64,
    pub ram_total: u64,
    pub ram_used: u64,
}

#[derive(Clone, Debug, Serialize, PartialEq)]
pub struct Row {
    pub name: String,
    pub application: String,
    pub executable: String,
    pub path: String,
    pub pss: u64,
    pub uss: u64,
    pub rss: u64,
    pub swap: u64,
    pub count: u64,
}

#[derive(Default)]
struct Totals {
    pss: u64,
    uss: u64,
    rss: u64,
    swap: u64,
    count: u64,
}

struct Group {
    path: PathBuf,
    totals: Totals,
    application: String,
    executable: String,
    application_pss: u64,
}

struct ProcessSample {
    exe: String,
    application: String,
    pss: u64,
    uss: u64,
    rss: u64,
    swap: u64,
}

pub fn run(publisher: Publisher, receiver: Receiver<Command>, completions: CompletionSender) {
    let mut leases: HashMap<String, Instant> = HashMap::new();
    let mut next_scan: Option<Instant> = None;
    let mut pending_requests = Vec::new();

    loop {
        expire_leases(&mut leases);
        if leases.is_empty() {
            next_scan = None;
        }
        let timeout = next_deadline(&leases, next_scan)
            .map(|deadline| deadline.saturating_duration_since(Instant::now()));
        let command = match timeout {
            Some(timeout) => match receiver.recv_timeout(timeout) {
                Ok(command) => Some(command),
                Err(RecvTimeoutError::Timeout) => None,
                Err(RecvTimeoutError::Disconnected) => return,
            },
            None => match receiver.recv() {
                Ok(command) => Some(command),
                Err(_) => return,
            },
        };

        if let Some(command) = command {
            handle_command(command, &mut leases, &mut next_scan, &mut pending_requests);
            while let Ok(command) = receiver.try_recv() {
                handle_command(command, &mut leases, &mut next_scan, &mut pending_requests);
            }
        }

        expire_leases(&mut leases);
        let due = !pending_requests.is_empty()
            || next_scan.is_some_and(|deadline| deadline <= Instant::now() && !leases.is_empty());
        if !due {
            continue;
        }

        let request_ids = std::mem::take(&mut pending_requests);
        match collect_current_processes() {
            Ok(snapshot) => {
                let result = publisher.publish(
                    "psssnapshot",
                    Status::Ok,
                    None,
                    serde_json::to_value(snapshot).unwrap_or_default(),
                );
                match result {
                    Ok(_) => complete_all(&completions, request_ids, true, String::new()),
                    Err(err) => complete_all(&completions, request_ids, false, err),
                }
            }
            Err(err) => {
                let publish_error = publisher.fail("psssnapshot", &err).err();
                let error =
                    publish_error.map_or(err.clone(), |failure| format!("{err}; {failure}"));
                complete_all(&completions, request_ids, false, error);
            }
        }
        if leases.is_empty() {
            next_scan = None;
        } else {
            next_scan = Some(Instant::now() + REFRESH);
        }
    }
}

fn handle_command(
    command: Command,
    leases: &mut HashMap<String, Instant>,
    next_scan: &mut Option<Instant>,
    pending_requests: &mut Vec<String>,
) {
    match command {
        Command::Subscribe {
            consumer,
            request_id,
        } => {
            if !consumer.is_empty() {
                leases.insert(consumer, Instant::now() + LEASE);
            }
            pending_requests.push(request_id);
            *next_scan = Some(Instant::now());
        }
        Command::Renew { consumer } => {
            if !consumer.is_empty() {
                let now = Instant::now();
                leases.insert(consumer, now + LEASE);
                if next_scan.is_none() {
                    *next_scan = Some(now);
                }
            }
        }
        Command::Unsubscribe { consumer } => {
            leases.remove(&consumer);
            if leases.is_empty() {
                *next_scan = None;
            }
        }
        Command::Snapshot { request_id } => {
            pending_requests.push(request_id);
            *next_scan = Some(Instant::now());
        }
    }
}

fn expire_leases(leases: &mut HashMap<String, Instant>) {
    let now = Instant::now();
    leases.retain(|_, expiry| *expiry > now);
}

fn next_deadline(leases: &HashMap<String, Instant>, next_scan: Option<Instant>) -> Option<Instant> {
    leases
        .values()
        .copied()
        .min()
        .into_iter()
        .chain(next_scan)
        .min()
}

fn complete_all(completions: &CompletionSender, ids: Vec<String>, ok: bool, error: String) {
    for id in ids {
        ipc::send_completion(completions, id, ok, error.clone());
    }
}

pub fn collect_current_processes() -> Result<Snapshot, String> {
    collect_from(Path::new("/proc"), std::process::id(), unsafe {
        libc::getuid()
    })
}

fn collect_from(proc_root: &Path, own_pid: u32, uid: u32) -> Result<Snapshot, String> {
    let entries = fs::read_dir(proc_root)
        .map_err(|err| format!("could not scan {}: {err}", proc_root.display()))?;
    let memory = read_memory_usage(proc_root)?;
    let mut groups: BTreeMap<String, Group> = BTreeMap::new();
    let mut skipped = 0;

    for entry in entries {
        let Ok(entry) = entry else {
            skipped += 1;
            continue;
        };
        let Some(pid) = entry
            .file_name()
            .to_str()
            .and_then(|name| name.parse::<u32>().ok())
        else {
            continue;
        };
        if pid == own_pid {
            continue;
        }
        match collect_process(&entry.path(), uid) {
            Ok(Some(sample)) => {
                let group_name = group_path(&sample.exe);
                let executable = Path::new(&sample.exe)
                    .file_name()
                    .unwrap_or_default()
                    .to_string_lossy()
                    .into_owned();
                let group = groups.entry(group_name.clone()).or_insert_with(|| Group {
                    path: PathBuf::from(&group_name),
                    totals: Totals::default(),
                    application: sample.application.clone(),
                    executable: executable.clone(),
                    application_pss: sample.pss,
                });
                // Keep the heaviest process's comm as the representative application name so
                // grouping by executable path still displays the user-facing process name.
                if sample.pss > group.application_pss
                    || (sample.pss == group.application_pss
                        && sample.application < group.application)
                {
                    group.application = sample.application.clone();
                    group.executable = executable;
                    group.application_pss = sample.pss;
                }
                group.totals.pss = group.totals.pss.saturating_add(sample.pss);
                group.totals.uss = group.totals.uss.saturating_add(sample.uss);
                group.totals.rss = group.totals.rss.saturating_add(sample.rss);
                group.totals.swap = group.totals.swap.saturating_add(sample.swap);
                group.totals.count = group.totals.count.saturating_add(1);
            }
            // Processes owned by another user are outside the snapshot scope, so they are not
            // counted as skipped. A process that disappeared or exposed malformed data returns
            // Err and is counted below.
            Ok(None) => {}
            Err(()) => skipped += 1,
        }
    }

    let mut rows = groups
        .into_values()
        .map(|group| Row {
            name: Path::new(&group.path)
                .file_name()
                .unwrap_or_default()
                .to_string_lossy()
                .into_owned(),
            application: group.application,
            executable: group.executable,
            path: group.path.to_string_lossy().into_owned(),
            pss: group.totals.pss,
            uss: group.totals.uss,
            rss: group.totals.rss,
            swap: group.totals.swap,
            count: group.totals.count,
        })
        .collect::<Vec<_>>();
    rows.sort_by(|left, right| {
        right
            .pss
            .cmp(&left.pss)
            .then_with(|| left.name.cmp(&right.name))
    });
    Ok(Snapshot {
        rows,
        skipped,
        swap_total: memory.swap_total,
        swap_used: memory.swap_used,
        ram_total: memory.ram_total,
        ram_used: memory.ram_used,
    })
}

struct MemoryUsage {
    ram_total: u64,
    ram_used: u64,
    swap_total: u64,
    swap_used: u64,
}

fn read_memory_usage(proc_root: &Path) -> Result<MemoryUsage, String> {
    let path = proc_root.join("meminfo");
    let text = fs::read_to_string(&path)
        .map_err(|err| format!("could not read {}: {err}", path.display()))?;
    let mut mem_total = 0_u64;
    let mut mem_available = None;
    let mut mem_free = 0_u64;
    let mut swap_total = 0_u64;
    let mut swap_free = 0_u64;
    for line in text.lines() {
        let Some((key, value)) = line.split_once(':') else {
            continue;
        };
        let Some(amount) = value
            .split_whitespace()
            .next()
            .and_then(|value| value.parse::<u64>().ok())
        else {
            continue;
        };
        match key {
            "MemTotal" => mem_total = amount,
            "MemAvailable" => mem_available = Some(amount),
            "MemFree" => mem_free = amount,
            "SwapTotal" => swap_total = amount,
            "SwapFree" => swap_free = amount,
            _ => {}
        }
    }
    let available = mem_available.unwrap_or(mem_free);
    Ok(MemoryUsage {
        ram_total: mem_total,
        ram_used: mem_total.saturating_sub(available),
        swap_total,
        swap_used: swap_total.saturating_sub(swap_free),
    })
}

fn collect_process(path: &Path, uid: u32) -> Result<Option<ProcessSample>, ()> {
    let metadata = fs::metadata(path).map_err(|_| ())?;
    if metadata.uid() != uid {
        return Ok(None);
    }
    let exe = fs::read_link(path.join("exe")).map_err(|_| ())?;
    let mut executable = exe.to_string_lossy().into_owned();
    if let Some(clean) = executable.strip_suffix(" (deleted)") {
        executable = clean.to_string();
    }
    let comm = fs::read_to_string(path.join("comm")).map_err(|_| ())?;
    let application = comm.trim_end_matches(['\r', '\n']).to_string();
    let rollup = fs::read_to_string(path.join("smaps_rollup")).map_err(|_| ())?;
    let mut pss = None;
    let mut rss = 0_u64;
    let mut swap = 0_u64;
    let mut clean = 0_u64;
    let mut dirty = 0_u64;
    for line in rollup.lines() {
        let Some((key, value)) = line.split_once(':') else {
            continue;
        };
        let Some(amount) = value
            .split_whitespace()
            .next()
            .and_then(|value| value.parse::<u64>().ok())
        else {
            continue;
        };
        match key {
            "Pss" => pss = Some(amount),
            "Rss" => rss = amount,
            "Swap" => swap = amount,
            "Private_Clean" => clean = amount,
            "Private_Dirty" => dirty = amount,
            _ => {}
        }
    }
    let Some(pss) = pss else {
        return Err(());
    };
    Ok(Some(ProcessSample {
        exe: executable,
        application,
        pss,
        uss: clean.saturating_add(dirty),
        rss,
        swap,
    }))
}

fn group_path(exe: &str) -> String {
    let name = Path::new(exe)
        .file_name()
        .unwrap_or_default()
        .to_string_lossy();
    match name.as_ref() {
        "chrome" | "chrome_crashpad_handler" if exe.contains("/google/chrome/") => {
            "Google Chrome".into()
        }
        "chromium" | "chromium-browser" => "Chromium".into(),
        "easyeffects" => "EasyEffects".into(),
        _ => exe.to_string(),
    }
}

#[cfg(test)]
mod tests {
    use super::{collect_from, group_path, handle_command, read_memory_usage, Command};
    use std::collections::HashMap;
    use std::fs;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);
    impl TempDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-pss-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir(&path).unwrap();
            Self(path)
        }
    }
    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn unsubscribing_does_not_drop_pending_snapshot_requests() {
        let mut leases = HashMap::new();
        let mut next_scan = None;
        let mut pending = Vec::new();
        handle_command(
            Command::Snapshot {
                request_id: "snapshot".to_string(),
            },
            &mut leases,
            &mut next_scan,
            &mut pending,
        );
        handle_command(
            Command::Subscribe {
                consumer: "widget".to_string(),
                request_id: "subscribe".to_string(),
            },
            &mut leases,
            &mut next_scan,
            &mut pending,
        );
        handle_command(
            Command::Unsubscribe {
                consumer: "widget".to_string(),
            },
            &mut leases,
            &mut next_scan,
            &mut pending,
        );

        assert!(leases.is_empty());
        assert!(next_scan.is_none());
        assert_eq!(
            pending,
            vec!["snapshot".to_string(), "subscribe".to_string()]
        );
    }

    #[test]
    fn groups_browsers_and_preserves_other_executable_paths() {
        assert_eq!(group_path("/opt/google/chrome/chrome"), "Google Chrome");
        assert_eq!(group_path("/usr/bin/chromium"), "Chromium");
        assert_eq!(group_path("/usr/bin/easyeffects"), "EasyEffects");
        assert_eq!(group_path("/usr/bin/kitty"), "/usr/bin/kitty");
    }

    #[test]
    fn aggregates_memory_metrics_and_swap_usage() {
        let root = TempDir::new();
        let p1 = root.0.join("101");
        let p2 = root.0.join("102");
        fs::create_dir_all(&p1).unwrap();
        fs::create_dir_all(&p2).unwrap();
        for pid_dir in [&p1, &p2] {
            std::os::unix::fs::symlink("/usr/bin/wine-preloader", pid_dir.join("exe")).unwrap();
            fs::write(pid_dir.join("comm"), "FL64.exe\n").unwrap();
        }
        fs::write(
            p1.join("smaps_rollup"),
            "Rss: 100 kB\nPss: 10 kB\nPrivate_Clean: 3 kB\nPrivate_Dirty: 4 kB\nSwap: 12 kB\n",
        )
        .unwrap();
        fs::write(
            p2.join("smaps_rollup"),
            "Rss: 200 kB\nPss: 20 kB\nPrivate_Clean: 5 kB\nPrivate_Dirty: 6 kB\nSwap: 30 kB\n",
        )
        .unwrap();
        fs::write(
            root.0.join("meminfo"),
            "MemTotal: 100000 kB\nMemAvailable: 60000 kB\nSwapTotal: 8000 kB\nSwapFree: 1360 kB\n",
        )
        .unwrap();
        let result = collect_from(&root.0, 0, unsafe { libc::getuid() }).unwrap();
        assert_eq!(result.swap_total, 8000);
        assert_eq!(result.swap_used, 6640);
        assert_eq!(result.ram_total, 100000);
        assert_eq!(result.ram_used, 40000);
        assert_eq!(result.rows.len(), 1);
        let row = &result.rows[0];
        assert_eq!(row.name, "wine-preloader");
        assert_eq!(row.application, "FL64.exe");
        assert_eq!(row.executable, "wine-preloader");
        assert_eq!(row.pss, 30);
        assert_eq!(row.uss, 18);
        assert_eq!(row.rss, 300);
        assert_eq!(row.swap, 42);
        assert_eq!(row.count, 2);

        // When MemAvailable is absent, fall back to MemFree instead of treating
        // the machine as having no used RAM.
        fs::write(
            root.0.join("meminfo"),
            "MemTotal: 100000 kB\nMemFree: 25000 kB\nSwapTotal: 8000 kB\nSwapFree: 8000 kB\n",
        )
        .unwrap();
        let memory = read_memory_usage(&root.0).unwrap();
        assert_eq!(memory.ram_total, 100000);
        assert_eq!(memory.ram_used, 75000);
        assert_eq!(memory.swap_total, 8000);
        assert_eq!(memory.swap_used, 0);
    }
}
