//! cgroup-v2 IO sampling: watched-device resolution and a bounded walk of the systemd tree.
//!
//! `io.stat` is recursive in v2 (the kernel's rstat flush aggregates every descendant), so
//! one read per systemd unit covers every process of an app: Chrome's renderers, Docker's
//! containers, a Flatpak's helpers. The walk therefore stops at unit boundaries (anything
//! ending in `.scope` or `.service`, except `user@.service`, which holds the user's own
//! slices) and never opens /proc or enumerates PIDs. Reading a parent slice as well would
//! double count, so slices are only traversed, never sampled.

use std::collections::HashSet;
use std::fs;
use std::os::unix::fs::{FileTypeExt, MetadataExt};
use std::path::Path;

pub const CGROUP_ROOT: &str = "/sys/fs/cgroup";

/// (major, minor) of every block device the watched filesystems live on.
pub type DeviceSet = HashSet<(u32, u32)>;

#[derive(PartialEq, Eq)]
pub struct Devices {
    pub set: DeviceSet,
    /// Configured mounts that resolved to a block device.
    pub mounts: Vec<String>,
    /// Configured mounts not currently in the mount table.
    pub missing: Vec<String>,
    /// Configured extra devices that are not present (or not block devices) here.
    pub missing_devices: Vec<String>,
}

impl Devices {
    pub fn is_empty(&self) -> bool {
        self.set.is_empty()
    }
}

pub struct UnitSample {
    /// Path relative to the cgroup root, e.g. "user.slice/.../app-firefox-123.scope".
    pub unit: String,
    /// Sum of wbytes over the watched devices; None when the unit has no io.stat
    /// (the io controller is not enabled for it).
    pub wbytes: Option<u64>,
}

/// Resolves the watched mounts to block-device numbers.
///
/// mountinfo's `major:minor` field is NOT usable here: btrfs reports an anonymous device
/// there (0:N, one per subvolume). The mount *source* (`/dev/nvme0n1p2`, `/dev/mapper/...`)
/// is stat'd instead, which yields the real block device for btrfs and ext4 alike. Only
/// that exact device is counted, so stacked layers (LUKS underneath) are not double
/// counted. Multi-device btrfs needs its extra members listed in `devices`.
///
/// Entries are allowed to be absent: the same config is used on several machines, so a
/// mount or device that belongs to another machine is reported as missing and skipped
/// instead of making the whole watcher fail. The caller retries while anything is missing.
pub fn resolve_devices(mounts: &[String], extra: &[String]) -> Result<Devices, String> {
    let mountinfo = fs::read_to_string("/proc/self/mountinfo")
        .map_err(|err| format!("could not read /proc/self/mountinfo: {err}"))?;
    let (found, missing) = mount_sources(&mountinfo, mounts);
    let mut set = HashSet::new();
    let mut resolved = Vec::new();
    for (mount, source) in found {
        if let Some(device) = block_device(&source) {
            set.insert(device);
            resolved.push(mount);
        }
    }
    let (extra_devices, missing_devices) = collect_extra_devices(extra, block_device);
    set.extend(extra_devices);
    Ok(Devices {
        set,
        mounts: resolved,
        missing,
        missing_devices,
    })
}

/// Extra devices are optional too: one machine may list a disk that another does not have.
fn collect_extra_devices(
    paths: &[String],
    resolve: impl Fn(&str) -> Option<(u32, u32)>,
) -> (DeviceSet, Vec<String>) {
    let mut set = HashSet::new();
    let mut missing = Vec::new();
    for path in paths {
        match resolve(path) {
            Some(device) => {
                set.insert(device);
            }
            None => missing.push(path.clone()),
        }
    }
    (set, missing)
}

fn block_device(path: &str) -> Option<(u32, u32)> {
    let meta = fs::metadata(path).ok()?;
    if !meta.file_type().is_block_device() {
        return None;
    }
    let rdev = meta.rdev();
    let device = (libc::major(rdev), libc::minor(rdev));
    Some(whole_disk_device(device, Path::new("/sys/dev/block")))
}

/// cgroup-v2 `io.stat` is accounted per request queue, which belongs to the whole disk, not
/// to the partition a filesystem is mounted from. `/sys/dev/block/M:m` resolves partitions
/// to `/sys/devices/.../disk/disk-part`; a partition has a `partition` attribute, and its
/// parent directory's `dev` file is the whole-disk device number. A whole disk (including
/// device-mapper) has no `partition` attribute and keeps its own number.
fn whole_disk_device(device: (u32, u32), sys_dev_block: &Path) -> (u32, u32) {
    let link = sys_dev_block.join(format!("{}:{}", device.0, device.1));
    let Ok(target) = fs::canonicalize(link) else {
        return device;
    };
    if !target.join("partition").exists() {
        return device;
    }
    target
        .parent()
        .and_then(|parent| fs::read_to_string(parent.join("dev")).ok())
        .and_then(|text| parse_device(text.trim()))
        .unwrap_or(device)
}

fn parse_device(text: &str) -> Option<(u32, u32)> {
    let (major, minor) = text.split_once(':')?;
    Some((major.parse().ok()?, minor.parse().ok()?))
}

/// Pure mountinfo parsing, split out so it is testable without a live mount table.
fn mount_sources(mountinfo: &str, mounts: &[String]) -> (Vec<(String, String)>, Vec<String>) {
    let mut found = Vec::new();
    let mut seen: HashSet<String> = HashSet::new();
    for line in mountinfo.lines() {
        let mut fields = line.split(' ');
        // id parent maj:min root mountpoint ...
        let Some(raw_mountpoint) = fields.nth(4) else {
            continue;
        };
        let mountpoint = unescape(raw_mountpoint);
        if !mounts.contains(&mountpoint) || !seen.insert(mountpoint.clone()) {
            continue;
        }
        // Optional fields end at "-", then: fstype source super-options.
        if fields.find(|field| *field == "-").is_none() {
            continue;
        }
        let _fstype = fields.next();
        let Some(source) = fields.next() else {
            continue;
        };
        found.push((mountpoint, unescape(source)));
    }
    let missing = mounts
        .iter()
        .filter(|mount| !seen.contains(*mount))
        .cloned()
        .collect();
    (found, missing)
}

/// mountinfo escapes space/tab/newline/backslash as octal. Replacing `\134` last keeps a
/// literal `\040` in a name (encoded `\134040`) intact.
fn unescape(text: &str) -> String {
    if !text.contains('\\') {
        return text.to_string();
    }
    text.replace("\\040", " ")
        .replace("\\011", "\t")
        .replace("\\012", "\n")
        .replace("\\134", "\\")
}

/// One bounded pass over the systemd cgroup tree. Directory types come from the dirent
/// itself (kernfs fills d_type), so no stat syscall per entry.
pub fn walk(root: &Path, devices: &DeviceSet) -> Vec<UnitSample> {
    let mut out = Vec::new();
    let mut stack = vec![String::new()];
    while let Some(rel) = stack.pop() {
        let dir = if rel.is_empty() {
            root.to_path_buf()
        } else {
            root.join(&rel)
        };
        let Ok(entries) = fs::read_dir(&dir) else {
            continue;
        };
        for entry in entries.flatten() {
            if !entry.file_type().map(|kind| kind.is_dir()).unwrap_or(false) {
                continue;
            }
            let name = entry.file_name();
            let name = name.to_string_lossy();
            let child = if rel.is_empty() {
                name.to_string()
            } else {
                format!("{rel}/{name}")
            };
            if is_unit(&name) {
                let wbytes = fs::read_to_string(entry.path().join("io.stat"))
                    .ok()
                    .map(|text| sum_wbytes(&text, devices));
                out.push(UnitSample {
                    unit: child,
                    wbytes,
                });
            } else if name.ends_with(".slice") || name.starts_with("user@") {
                stack.push(child);
            }
        }
    }
    out
}

fn is_unit(name: &str) -> bool {
    (name.ends_with(".scope") || name.ends_with(".service")) && !name.starts_with("user@")
}

/// Sums `wbytes=` over the watched device lines only; everything else is ignored.
fn sum_wbytes(text: &str, devices: &DeviceSet) -> u64 {
    let mut total = 0u64;
    for line in text.lines() {
        let mut parts = line.split_whitespace();
        let Some(device) = parts.next() else { continue };
        let Some((major, minor)) = device.split_once(':') else {
            continue;
        };
        let (Ok(major), Ok(minor)) = (major.parse::<u32>(), minor.parse::<u32>()) else {
            continue;
        };
        if !devices.contains(&(major, minor)) {
            continue;
        }
        for field in parts {
            if let Some(value) = field.strip_prefix("wbytes=") {
                total += value.parse::<u64>().unwrap_or(0);
            }
        }
    }
    total
}

/// Best effort: enable `+io` wherever this process may write. System-owned levels belong
/// to PID 1 and fail with EACCES; the persistent fix is the systemd drop-in installed by
/// `make -C watchers install-io-accounting`. Failures (including EBUSY from the
/// no-internal-process rule) are intentionally ignored.
pub fn enable_io_controllers(root: &Path) {
    let uid = unsafe { libc::getuid() };
    let user = format!("user.slice/user-{uid}.slice");
    let manager = format!("{user}/user@{uid}.service");
    let dirs = [
        root.to_path_buf(),
        root.join("system.slice"),
        root.join("user.slice"),
        root.join(&user),
        root.join(&manager),
        root.join(format!("{manager}/app.slice")),
        root.join(format!("{manager}/session.slice")),
        root.join(format!("{manager}/background.slice")),
    ];
    for dir in dirs {
        let Ok(controllers) = fs::read_to_string(dir.join("cgroup.controllers")) else {
            continue;
        };
        if !controllers.split_whitespace().any(|c| c == "io") {
            continue;
        }
        let Ok(subtree) = fs::read_to_string(dir.join("cgroup.subtree_control")) else {
            continue;
        };
        if subtree.split_whitespace().any(|c| c == "io") {
            continue;
        }
        let _ = fs::write(dir.join("cgroup.subtree_control"), "+io");
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn devices() -> DeviceSet {
        HashSet::from([(259, 2)])
    }

    #[test]
    fn wbytes_are_summed_only_for_watched_devices() {
        let text = "259:2 rbytes=10 wbytes=100 rio=1 wio=2 dbytes=0 dio=0\n\
                    259:9 rbytes=0 wbytes=999 rio=0 wio=9\n\
                    259:2 rbytes=0 wbytes=50 rio=0 wio=1\n\
                    garbage\n";
        assert_eq!(sum_wbytes(text, &devices()), 150);
        assert_eq!(sum_wbytes("", &devices()), 0);
    }

    #[test]
    fn absent_extra_devices_are_skipped_not_fatal() {
        let paths = vec!["/dev/present".to_string(), "/dev/other-machine".to_string()];
        let (set, missing) =
            collect_extra_devices(&paths, |path| (path == "/dev/present").then_some((259, 0)));
        assert_eq!(set, HashSet::from([(259, 0)]));
        assert_eq!(missing, vec!["/dev/other-machine".to_string()]);

        let (set, missing) = collect_extra_devices(&paths[1..], |_| None);
        assert!(set.is_empty());
        assert_eq!(missing, vec!["/dev/other-machine".to_string()]);
    }

    #[test]
    fn mountinfo_sources_are_matched_and_unescaped() {
        let mountinfo = "\
36 1 0:32 / / rw,relatime shared:1 - btrfs /dev/nvme0n1p2 rw,space_cache=v2
37 1 8:1 / /mnt/example-volume rw,relatime - ext4 /dev/sda1 rw
38 1 0:5 / /tmp rw - tmpfs tmpfs rw
39 1 8:2 / /mnt/with\\040space rw - ext4 /dev/sda2 rw
";
        let mounts = vec![
            "/".to_string(),
            "/mnt/example-volume".to_string(),
            "/mnt/with space".to_string(),
            "/missing".to_string(),
        ];
        let (found, missing) = mount_sources(mountinfo, &mounts);
        assert_eq!(found.len(), 3);
        assert_eq!(found[0], ("/".to_string(), "/dev/nvme0n1p2".to_string()));
        assert_eq!(
            found[1],
            ("/mnt/example-volume".to_string(), "/dev/sda1".to_string())
        );
        assert_eq!(found[2].0, "/mnt/with space");
        assert_eq!(missing, vec!["/missing".to_string()]);
    }

    #[test]
    fn partition_devices_resolve_to_the_whole_disk_used_by_io_stat() {
        use std::os::unix::fs::symlink;

        let root = std::env::temp_dir().join(format!("diskio-devt-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let block = root.join("block");
        let disk = root.join("devices/disk0");
        let part = disk.join("disk0p1");
        let dm = root.join("devices/dm-0");
        fs::create_dir_all(&part).unwrap();
        fs::create_dir_all(&dm).unwrap();
        fs::create_dir_all(&block).unwrap();
        fs::write(disk.join("dev"), "259:0\n").unwrap();
        fs::write(part.join("partition"), "1\n").unwrap();
        fs::write(dm.join("dev"), "253:0\n").unwrap();
        symlink(&disk, block.join("259:0")).unwrap();
        symlink(&part, block.join("259:5")).unwrap();
        symlink(&dm, block.join("253:0")).unwrap();

        // The kernel keys io.stat by the whole disk, so a partition must map to it.
        assert_eq!(whole_disk_device((259, 5), &block), (259, 0));
        assert_eq!(whole_disk_device((259, 0), &block), (259, 0));
        // Device-mapper is its own request queue and must not be folded into a disk.
        assert_eq!(whole_disk_device((253, 0), &block), (253, 0));
        // Unknown devices keep their number instead of disappearing.
        assert_eq!(whole_disk_device((8, 1), &block), (8, 1));

        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn walk_samples_units_and_stops_at_their_boundary() {
        let root = std::env::temp_dir().join(format!("diskio-test-{}", std::process::id()));
        let app = root
            .join("user.slice/user-1000.slice/user@1000.service/app.slice/app-firefox-42.scope");
        let child = app.join("child-cgroup");
        let docker = root.join("system.slice/docker.service");
        let no_accounting = root.join("system.slice/legacy.service");
        fs::create_dir_all(&child).unwrap();
        fs::create_dir_all(&docker).unwrap();
        fs::create_dir_all(&no_accounting).unwrap();
        fs::write(
            app.join("io.stat"),
            "259:2 rbytes=1 wbytes=100\n259:9 wbytes=999\n",
        )
        .unwrap();
        // A descendant of a sampled unit must never be read or counted again.
        fs::write(child.join("io.stat"), "259:2 wbytes=1000000\n").unwrap();
        fs::write(docker.join("io.stat"), "259:2 wbytes=7\n").unwrap();

        let mut samples = walk(&root, &devices());
        samples.sort_by(|a, b| a.unit.cmp(&b.unit));
        assert_eq!(samples.len(), 3);
        assert!(samples
            .iter()
            .any(|s| s.unit.ends_with("app-firefox-42.scope") && s.wbytes == Some(100)));
        assert!(samples
            .iter()
            .any(|s| s.unit == "system.slice/docker.service" && s.wbytes == Some(7)));
        assert!(samples
            .iter()
            .any(|s| s.unit == "system.slice/legacy.service" && s.wbytes.is_none()));
        assert!(!samples.iter().any(|s| s.unit.contains("child-cgroup")));

        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn octal_escapes_round_trip() {
        assert_eq!(unescape("/mnt/plain"), "/mnt/plain");
        assert_eq!(unescape("/mnt/a\\040b"), "/mnt/a b");
        assert_eq!(unescape("/mnt/a\\134b"), "/mnt/a\\b");
    }
}
