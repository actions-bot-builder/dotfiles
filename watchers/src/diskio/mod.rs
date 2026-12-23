//! SSD write-churn watcher (`watchers diskio`, part of `watchers daemon`).
//!
//! Records a churn event when one application writes to the watched SSD filesystems faster
//! than the configured sustained rate. Events are appended to
//! `~/.cache/disk-churn.json` (no desktop notifications) and the Bottleneck plasmoid renders
//! that file as a scrollable list. "Application" means the systemd unit at the
//! top of the stack: `app-firefox-*.scope` covers every Firefox process, `docker.service`
//! (or each `docker-*.scope` with the systemd cgroup driver) covers the whole container
//! tree, a Flatpak scope covers its helpers. KDE can split one app across a transient scope
//! and a transient service (Chrome, VS Code); those units are summed by app identity before
//! the threshold check, so the warning is still about the whole app.
//!
//! Why cgroups and not /proc: cgroup-v2 `io.stat` is recursive (the kernel's rstat flush
//! aggregates every descendant), so one small read per unit replaces scanning hundreds of
//! PIDs. Both btrfs and ext4 support cgroup writeback, so buffered writes are attributed to
//! the app that dirtied the pages, not to the flusher thread.
//!
//! Why a sample interval and not pure events: `io.stat` is not pollable and has no inotify
//! support; PSI (`io.pressure`) only reports stalls, not bytes. The loop therefore sleeps in
//! `poll()` and wakes twice per kind of work: the sample timer, and mount-table changes
//! (`/proc/self/mountinfo` is pollable, so a newly mounted filesystem is picked up
//! without any polling for it). Between ticks the thread costs 0% CPU; a tick is a bounded
//! cgroupfs walk plus one `io.stat` read per unit, never a /proc scan.
//!
//! Requirements and caveats:
//! * The io controller must be enabled. Install systemd's `DefaultIOAccounting=yes` drop-ins
//!   with `sudo bash watchers/io-accounting-setup.sh --system`, then run
//!   `make -C watchers install-io-accounting` for the user manager. The daemon enables `+io`
//!   wherever it has write permission and logs once when accounting is still off.
//! * `io.stat` is keyed by the request queue's whole disk, not by the partition a filesystem
//!   is mounted from. A mount on `/dev/nvme0n1p2` is therefore matched against the
//!   `nvme0n1` counter. Partitions on the same physical disk share that counter, so writes
//!   to a sibling partition are included; watching one mount already covers the disk.
//! * Stacked devices are counted once: a filesystem on LUKS/dm is matched against the dm
//!   device's own counter, not both the dm device and the disk below it. On device-mapper
//!   the kernel may attribute some writeback to the root cgroup; that share is invisible to
//!   any per-app accounting.
//! * btrfs metadata/CoW overhead written by kernel workers outside an app's cgroup is not
//!   attributed either; the numbers are a lower bound on real SSD writes.
//!
//! Rules live in `~/.config/watchers/disk-io-watcher.json` (JSONC, reloaded on save).

mod cgroup;
mod churn;
pub mod config;

use std::collections::{HashMap, HashSet, VecDeque};
use std::fs::File;
use std::os::unix::io::AsRawFd;
use std::path::Path;
use std::time::{Duration, Instant};

use cgroup::Devices;
use config::config;

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        None | Some("daemon") => run_daemon(),
        Some("once") => {
            if let Err(err) = config::init() {
                eprintln!("watchers diskio: {err}");
                return 1;
            }
            once()
        }
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => {
            eprintln!("watchers: unknown diskio command '{other}'");
            print_usage();
            2
        }
    }
}

fn print_usage() {
    eprintln!(
        "Usage: watchers diskio [command]

Commands:
  daemon (default)  watch per-app SSD writes and record churn in ~/.cache/disk-churn.json
  once              print per-app write totals (cumulative since each app started)

Rules live in ~/.config/watchers/disk-io-watcher.json (JSONC, reloaded on save).
Requires cgroup-v2 IO accounting: sudo bash watchers/io-accounting-setup.sh --system; then
  make -C watchers install-io-accounting"
    );
}

pub fn run_daemon() -> ! {
    // A malformed rules file must be loud instead of silently falling back: it decides
    // which mounts are watched and what counts as churn.
    if let Err(err) = config::init() {
        eprintln!("watchers diskio: {err}");
        std::process::exit(1);
    }
    config::spawn_reload_watcher();
    loop {
        if let Err(err) = run_once() {
            eprintln!("watchers diskio: {err}; retrying in 2s");
            std::thread::sleep(Duration::from_secs(2));
        }
    }
}

/// Sliding window of cumulative counters for one unit. A handful of (Instant, u64) pairs
/// per app is the whole memory cost of the watcher.
#[derive(Default)]
struct AppHistory {
    samples: VecDeque<(Instant, u64)>,
}

impl AppHistory {
    /// Records a cumulative counter and returns (bytes, span) over the window. A counter
    /// that went backwards means the cgroup was recreated (app restart): start over.
    fn record(&mut self, now: Instant, bytes: u64, window: Duration) -> Option<(u64, Duration)> {
        if self.samples.back().is_some_and(|(_, last)| bytes < *last) {
            self.samples.clear();
        }
        self.samples.push_back((now, bytes));
        while self.samples.len() > 2 && now.duration_since(self.samples[0].0) > window {
            self.samples.pop_front();
        }
        let (t0, b0) = *self.samples.front()?;
        let (t1, b1) = *self.samples.back()?;
        let span = t1.duration_since(t0);
        if span.is_zero() {
            return None;
        }
        Some((b1 - b0, span))
    }
}

/// Rates of every unit that shares one logical app, summed before the threshold check. KDE
/// can split one application across a transient scope (`app-...-<pid>.scope`) and a transient
/// service (`app-...@<id>.service`) while its child processes stay in the unit that started
/// them; warning per unit would miss an app that churns above the limit only when both halves
/// are added together.
#[derive(Default)]
struct GroupRate {
    delta: u64,
    span: Duration,
    units: Vec<String>,
}

impl GroupRate {
    fn add(&mut self, delta: u64, span: Duration, unit: &str) {
        self.delta += delta;
        if span > self.span {
            self.span = span;
        }
        self.units.push(unit.to_string());
    }

    fn mb_per_min(&self) -> f64 {
        self.delta as f64 / (1024.0 * 1024.0) * 60.0 / self.span.as_secs_f64()
    }
}

fn open_mountinfo() -> Result<File, String> {
    File::open("/proc/self/mountinfo")
        .map_err(|err| format!("could not open /proc/self/mountinfo: {err}"))
}

fn log_devices(devices: &Devices) {
    if devices.is_empty() {
        eprintln!("watchers diskio: no configured mount or device is available here yet; waiting");
    } else {
        let watched = if devices.mounts.is_empty() {
            "configured devices".to_string()
        } else {
            devices.mounts.join(", ")
        };
        eprintln!(
            "watchers diskio: watching {watched} ({} device(s))",
            devices.set.len()
        );
    }
    for mount in &devices.missing {
        eprintln!("watchers diskio: {mount} is not mounted here (yet); skipping");
    }
    for device in &devices.missing_devices {
        eprintln!("watchers diskio: {device} is not a block device here (yet); skipping");
    }
}

fn run_once() -> Result<(), String> {
    let cfg = config();
    let mut devices = cgroup::resolve_devices(&cfg.mounts, &cfg.devices)?;
    log_devices(&devices);
    cgroup::enable_io_controllers(Path::new(cgroup::CGROUP_ROOT));

    // Kept open only as a poll target: the kernel signals mount-table changes on it.
    let mut mountinfo = open_mountinfo()?;
    let mut apps: HashMap<String, AppHistory> = HashMap::new();
    let mut cooldowns: HashMap<String, Instant> = HashMap::new();
    let mut accounting_warned = false;
    let mut watched_mounts = cfg.mounts.clone();
    let mut watched_devices = cfg.devices.clone();

    loop {
        let cfg = config();
        // A shared config may name mounts or devices that only exist on another machine.
        // Retry while anything is missing so plugging a disk in (or unmounting/remounting)
        // starts being counted without a daemon restart.
        let rescan = !devices.missing.is_empty()
            || !devices.missing_devices.is_empty()
            || devices.is_empty();
        if cfg.mounts != watched_mounts || cfg.devices != watched_devices || rescan {
            match cgroup::resolve_devices(&cfg.mounts, &cfg.devices) {
                Ok(resolved) => {
                    watched_mounts = cfg.mounts.clone();
                    watched_devices = cfg.devices.clone();
                    if resolved != devices {
                        log_devices(&resolved);
                    }
                    devices = resolved;
                }
                Err(err) => eprintln!("watchers diskio: {err}; keeping previous devices"),
            }
        }

        if devices.is_empty() {
            // Nothing to count on this machine yet; the retry at the top of the loop picks
            // the mount/device up when it appears.
            apps.clear();
            cooldowns.clear();
        } else {
            let now = Instant::now();
            let samples = cgroup::walk(Path::new(cgroup::CGROUP_ROOT), &devices.set);
            let window = Duration::from_secs(cfg.window_secs.max(cfg.interval_secs));
            let cooldown = Duration::from_secs(cfg.cooldown_secs);
            let mut seen: HashSet<String> = HashSet::new();
            let mut seen_groups: HashSet<String> = HashSet::new();
            let mut groups: HashMap<String, GroupRate> = HashMap::new();
            let mut any_io = false;

            for sample in &samples {
                let Some(bytes) = sample.wbytes else { continue };
                any_io = true;
                if cfg.is_ignored(&sample.unit) {
                    continue;
                }
                let group = app_key(&sample.unit);
                seen.insert(sample.unit.clone());
                seen_groups.insert(group.clone());
                let history = apps.entry(sample.unit.clone()).or_default();
                if let Some((delta, span)) = history.record(now, bytes, window) {
                    groups
                        .entry(group)
                        .or_default()
                        .add(delta, span, &sample.unit);
                }
            }
            // Units whose cgroup vanished (app exited) drop out with their history.
            apps.retain(|unit, _| seen.contains(unit));

            for (group, rate) in &groups {
                let mb_per_min = rate.mb_per_min();
                let total_mb = rate.delta as f64 / (1024.0 * 1024.0);

                let due = cooldowns
                    .get(group)
                    .is_none_or(|at| now.duration_since(*at) >= cooldown);

                // Require:
                // 1. Cooldown has elapsed
                // 2. Window has been observed for at least 80% of window_secs (prevents 0s/10s micro-spikes)
                // 3. Sustained rate exceeds warn_mb_per_min
                // 4. Absolute written amount exceeds warn_min_mb (e.g. 1000 MB)
                let min_span = Duration::from_secs((cfg.window_secs as f64 * 0.8) as u64);
                if due
                    && rate.span >= min_span
                    && mb_per_min >= cfg.warn_mb_per_min as f64
                    && total_mb >= cfg.warn_min_mb as f64
                {
                    cooldowns.insert(group.clone(), now);
                    record_churn(group, rate, &devices);
                }
            }
            cooldowns.retain(|group, _| seen_groups.contains(group));

            if !any_io && !samples.is_empty() && !accounting_warned {
                accounting_warned = true;
                eprintln!(
                    "watchers diskio: cgroup io accounting is disabled, so per-app writes are invisible; install the system defaults with 'sudo bash watchers/io-accounting-setup.sh --system', then run 'make -C watchers install-io-accounting' (a re-login may be needed)"
                );
            }
        }

        // Sleep until the next sample, or until the mount table changes.
        let mut fds = [libc::pollfd {
            fd: mountinfo.as_raw_fd(),
            events: libc::POLLPRI,
            revents: 0,
        }];
        let timeout_ms = (cfg.interval_secs.clamp(1, 3600) * 1000) as libc::c_int;
        let ret = unsafe { libc::poll(fds.as_mut_ptr(), 1, timeout_ms) };
        if ret < 0 {
            let err = std::io::Error::last_os_error();
            if err.kind() == std::io::ErrorKind::Interrupted {
                continue;
            }
            return Err(format!("poll on mountinfo failed: {err}"));
        }
        if ret > 0 && fds[0].revents & (libc::POLLERR | libc::POLLPRI | libc::POLLHUP) != 0 {
            // Re-opening re-arms the kernel's mount-event condition.
            mountinfo = open_mountinfo()?;
            match cgroup::resolve_devices(&cfg.mounts, &cfg.devices) {
                Ok(resolved) => {
                    if resolved != devices {
                        log_devices(&resolved);
                    }
                    devices = resolved;
                }
                Err(err) => eprintln!("watchers diskio: {err}; keeping previous devices"),
            }
        }
    }
}

/// Logs the detection and appends it to the churn list the plasmoid renders. The export is
/// best effort: a read-only cache directory must not stop the watcher from sampling.
fn record_churn(group: &str, rate: &GroupRate, devices: &Devices) {
    let label = group_label(group, &rate.units);
    eprintln!(
        "watchers diskio: {label} wrote {:.0} MiB/min over {:.0}s ({}; {})",
        rate.mb_per_min(),
        rate.span.as_secs_f64(),
        human_bytes(rate.delta),
        rate.units.join(", ")
    );
    let entry = churn::ChurnEntry {
        label,
        app: group.to_string(),
        mb_per_min: rate.mb_per_min().round() as u64,
        written_bytes: rate.delta,
        span_secs: rate.span.as_secs(),
        detected_at_ms: 0,
        mounts: devices.mounts.clone(),
        units: rate.units.clone(),
    };
    let Some(path) = churn::default_path() else {
        eprintln!("watchers diskio: no cache directory resolved; writing no churn log");
        return;
    };
    if let Err(err) = churn::record(&path, entry) {
        eprintln!(
            "watchers diskio: could not record churn in {}: {err}",
            path.display()
        );
    }
}

/// The app a unit belongs to. Units in `app.slice` are grouped by the application, not by
/// the unit systemd happened to create for each launch: KDE can put the browser process in
/// one transient scope and its renderers/extensions in a transient service, so Chrome and
/// VS Code otherwise look like two apps. Everything outside `app.slice` stays per-unit so
/// unrelated services (`foo.service` vs `foo-1.service`) never merge.
fn app_key(unit: &str) -> String {
    if !unit.contains("/app.slice/") {
        return unit.to_string();
    }
    let label = app_label(unit);
    let mut key: String = label
        .chars()
        .filter(|c| c.is_ascii_alphanumeric())
        .map(|c| c.to_ascii_lowercase())
        .collect();
    // `google-chrome` and `com.google.Chrome` are the same browser; likewise for vendor
    // prefixes on other desktop IDs.
    for prefix in ["google", "microsoft"] {
        if let Some(rest) = key.strip_prefix(prefix) {
            if !rest.is_empty() {
                key = rest.to_string();
            }
            break;
        }
    }
    // Browser-generated PWAs use `chrome-<extension-id>-Default`/`-Profile_N`; count them
    // with the browser they belong to instead of inventing one app per PWA.
    if key.starts_with("chrome") {
        "chrome".to_string()
    } else if key.starts_with("chromium") {
        "chromium".to_string()
    } else if key.starts_with("firefox") {
        "firefox".to_string()
    } else {
        key
    }
}

/// Human-facing name for a group: the shortest label among its units wins, which turns
/// `google-chrome` + `com.google.Chrome` into `Chrome` and keeps single units unchanged.
fn group_label(group: &str, units: &[String]) -> String {
    if group.contains('/') {
        return units
            .first()
            .map(|unit| app_label(unit))
            .unwrap_or_else(|| group.to_string());
    }
    units
        .iter()
        .map(|unit| app_label(unit))
        .filter(|label| !label.is_empty())
        .min_by_key(|label| label.len())
        .unwrap_or_else(|| group.to_string())
}

/// `app-firefox-1234.scope` -> `firefox`, `docker-<64hex>.scope` -> `docker <12hex>`,
/// `docker.service` -> `docker`, `app-google\\x2dchrome@<id>.service` -> `google-chrome`,
/// `app-com.google.Chrome-1234.scope` -> `Chrome`.
fn app_label(unit: &str) -> String {
    let name = unit.rsplit('/').next().unwrap_or(unit);
    let is_app = name.starts_with("app-");
    let base = name
        .strip_suffix(".scope")
        .or_else(|| name.strip_suffix(".service"))
        .unwrap_or(name);
    let base = base.strip_prefix("app-").unwrap_or(base);
    let base = unescape_unit_name(base);
    // Transient units carry a launch UUID or a trigger suffix; the app name ends before it.
    let mut base = base.split('@').next().unwrap_or(&base);
    if let Some(id) = base.strip_prefix("docker-") {
        if id.len() >= 12 && id.chars().all(|c| c.is_ascii_hexdigit()) {
            return format!("docker {}", &id[..12]);
        }
    }
    // Only app launchers append `-<pid>`; a numeric tail elsewhere is part of the name
    // (e.g. tmux-spawn UUIDs or session-2.scope).
    if is_app {
        if let Some((head, tail)) = base.rsplit_once('-') {
            if !tail.is_empty() && tail.chars().all(|c| c.is_ascii_digit()) {
                base = head;
            }
        }
    }
    if base.starts_with("chrome-") {
        return "chrome".to_string();
    }
    if base.starts_with("chromium-") {
        return "chromium".to_string();
    }
    if base.starts_with("firefox-") {
        return "firefox".to_string();
    }
    // Desktop IDs are reverse-DNS (`com.microsoft.VSCodeInsiders`); the last component is
    // the recognizable application name.
    if let Some((_, last)) = base.rsplit_once('.') {
        if !last.is_empty() {
            return last.to_string();
        }
    }
    base.to_string()
}

/// systemd escapes unusual bytes in unit names (`google-chrome` becomes `google\x2dchrome`
/// in the cgroup path). Restore the printable ones so labels and app keys are readable.
fn unescape_unit_name(name: &str) -> String {
    if !name.contains("\\x") {
        return name.to_string();
    }
    let mut out = String::with_capacity(name.len());
    let mut rest = name;
    while let Some(index) = rest.find("\\x") {
        out.push_str(&rest[..index]);
        let tail = &rest[index + 2..];
        let bytes = tail.as_bytes();
        if bytes.len() >= 2 {
            if let (Some(high), Some(low)) = (hex_value(bytes[0]), hex_value(bytes[1])) {
                out.push((high * 16 + low) as char);
                rest = &tail[2..];
                continue;
            }
        }
        out.push_str("\\x");
        rest = tail;
    }
    out.push_str(rest);
    out
}

fn hex_value(byte: u8) -> Option<u8> {
    match byte {
        b'0'..=b'9' => Some(byte - b'0'),
        b'a'..=b'f' => Some(byte - b'a' + 10),
        b'A'..=b'F' => Some(byte - b'A' + 10),
        _ => None,
    }
}

fn human_bytes(bytes: u64) -> String {
    const UNITS: [&str; 5] = ["B", "KiB", "MiB", "GiB", "TiB"];
    let mut value = bytes as f64;
    let mut unit = 0;
    while value >= 1024.0 && unit < UNITS.len() - 1 {
        value /= 1024.0;
        unit += 1;
    }
    if unit == 0 {
        format!("{bytes} B")
    } else {
        format!("{value:.1} {}", UNITS[unit])
    }
}

/// One diagnostic pass: cumulative writes per app, no history, no churn log.
fn once() -> i32 {
    let cfg = config();
    let devices = match cgroup::resolve_devices(&cfg.mounts, &cfg.devices) {
        Ok(devices) => devices,
        Err(err) => {
            eprintln!("watchers diskio: {err}");
            return 1;
        }
    };
    if devices.is_empty() {
        eprintln!(
            "watchers diskio: none of the configured mounts or devices are available on this machine"
        );
        for mount in &devices.missing {
            eprintln!("watchers diskio: {mount} is not mounted here");
        }
        for device in &devices.missing_devices {
            eprintln!("watchers diskio: {device} is not a block device here");
        }
        return 0;
    }
    cgroup::enable_io_controllers(Path::new(cgroup::CGROUP_ROOT));
    let samples = cgroup::walk(Path::new(cgroup::CGROUP_ROOT), &devices.set);
    let mut totals: HashMap<String, (u64, Vec<String>)> = HashMap::new();
    let mut any_io = false;
    for sample in &samples {
        if let Some(bytes) = sample.wbytes {
            any_io = true;
            let entry = totals.entry(app_key(&sample.unit)).or_default();
            entry.0 += bytes;
            entry.1.push(sample.unit.clone());
        }
    }
    let mut rows: Vec<_> = totals.into_iter().collect();
    rows.sort_by_key(|(_, (bytes, _))| std::cmp::Reverse(*bytes));
    let watched = if devices.mounts.is_empty() {
        "configured devices".to_string()
    } else {
        devices.mounts.join(", ")
    };
    println!("Watched: {watched}");
    for (group, (bytes, units)) in &rows {
        let label = group_label(group, units);
        let suffix = if units.len() > 1 {
            format!(" ({} units)", units.len())
        } else {
            String::new()
        };
        println!("{:>10}  {label}{suffix}", human_bytes(*bytes));
    }
    if !any_io {
        eprintln!(
            "No io.stat found: IO accounting is off. Run: make -C watchers install-io-accounting"
        );
        return 1;
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rate_window_spans_samples_and_resets_on_recreated_cgroups() {
        let mut history = AppHistory::default();
        let t0 = Instant::now();
        let window = Duration::from_secs(60);
        assert!(history.record(t0, 1000, window).is_none());
        let (delta, span) = history
            .record(
                t0 + Duration::from_secs(10),
                1000 + 50 * 1024 * 1024,
                window,
            )
            .unwrap();
        assert_eq!(delta, 50 * 1024 * 1024);
        assert_eq!(span, Duration::from_secs(10));
        // Counter went backwards: the cgroup was recreated, history starts over.
        assert!(history
            .record(t0 + Duration::from_secs(20), 10, window)
            .is_none());
    }

    #[test]
    fn old_samples_fall_out_of_the_window() {
        let mut history = AppHistory::default();
        let t0 = Instant::now();
        let window = Duration::from_secs(60);
        for step in 0..=8 {
            history.record(t0 + Duration::from_secs(step * 10), step * 1000, window);
        }
        let (_, span) = history
            .record(t0 + Duration::from_secs(90), 9000, window)
            .unwrap();
        assert!(span <= window + Duration::from_secs(10));
        assert!(history.samples.len() <= 8);
    }

    #[test]
    fn unit_names_become_app_labels() {
        assert_eq!(
            app_label(
                "user.slice/user-1000.slice/user@1000.service/app.slice/app-firefox-1234.scope"
            ),
            "firefox"
        );
        assert_eq!(app_label("system.slice/docker.service"), "docker");
        assert_eq!(
            app_label("system.slice/docker-0123456789abcdef0123.scope"),
            "docker 0123456789ab"
        );
        assert_eq!(app_label("system.slice/plex.service"), "plex");
        assert_eq!(
            app_label("user.slice/user-1000.slice/user@1000.service/app.slice/app-google\\x2dchrome@b49.service"),
            "google-chrome"
        );
        assert_eq!(
            app_label("user.slice/user-1000.slice/user@1000.service/app.slice/app-com.google.Chrome-7959.scope"),
            "Chrome"
        );
        assert_eq!(
            app_label("user.slice/user-1000.slice/user@1000.service/app.slice/app-com.microsoft.VSCodeInsiders-3868.scope"),
            "VSCodeInsiders"
        );
        assert_eq!(
            app_label("user.slice/user-1000.slice/user@1000.service/app.slice/app-chrome-abcdefghijklmnop-Default@b49.service"),
            "chrome"
        );
        assert_eq!(
            app_label("user.slice/user-1000.slice/user@1000.service/app.slice/app-org.kde.dolphin-828508.scope"),
            "dolphin"
        );
        assert_eq!(
            app_label("user.slice/user-1000.slice/session-2.scope"),
            "session-2"
        );
        assert_eq!(
            app_label("user.slice/user-1000.slice/user@1000.service/app.slice/tmux-spawn-ea777d5a-4cc3-499a-ba9c-097769748458.scope"),
            "tmux-spawn-ea777d5a-4cc3-499a-ba9c-097769748458"
        );
    }

    #[test]
    fn one_app_split_across_a_scope_and_a_service_is_one_group() {
        const APP: &str = "user.slice/user-1000.slice/user@1000.service/app.slice/";
        let chrome_service =
            format!("{APP}app-google\\x2dchrome@b49b7b6e37f4403ba5d417cffebac129.service");
        let chrome_scope = format!("{APP}app-com.google.Chrome-7959.scope");
        let chrome_pwa = format!(
            "{APP}app-chrome-abcdefghijklmnop-Default@b49b7b6e37f4403ba5d417cffebac129.service"
        );
        let vscode_service = format!(
            "{APP}app-com.microsoft.VSCodeInsiders@531ff633db3a48668343a048a215b502.service"
        );
        let vscode_scope = format!("{APP}app-com.microsoft.VSCodeInsiders-3868.scope");

        assert_eq!(app_key(&chrome_service), "chrome");
        assert_eq!(app_key(&chrome_scope), "chrome");
        assert_eq!(app_key(&chrome_pwa), "chrome");
        assert_eq!(app_key(&vscode_service), "vscodeinsiders");
        assert_eq!(app_key(&vscode_scope), "vscodeinsiders");
        assert_ne!(app_key(&vscode_service), app_key(&chrome_service));
        assert_eq!(
            group_label("chrome", &[chrome_service.clone(), chrome_scope.clone()]),
            "Chrome"
        );
        // Units outside app.slice never merge: two unrelated services stay separate.
        assert_ne!(
            app_key("system.slice/foo.service"),
            app_key("system.slice/foo-1.service")
        );
    }

    #[test]
    fn group_rates_add_up_before_the_threshold_check() {
        let mut group = GroupRate::default();
        group.add(50 * 1024 * 1024, Duration::from_secs(10), "a.scope");
        group.add(50 * 1024 * 1024, Duration::from_secs(10), "b.service");
        assert_eq!(group.units.len(), 2);
        assert_eq!(group.mb_per_min(), 600.0);
    }

    #[test]
    fn human_bytes_scale() {
        assert_eq!(human_bytes(512), "512 B");
        assert_eq!(human_bytes(1536), "1.5 KiB");
        assert_eq!(human_bytes(5 * 1024 * 1024), "5.0 MiB");
        assert_eq!(human_bytes(3 * 1024 * 1024 * 1024), "3.0 GiB");
    }
}
