//! Native filesystem and block-device inventory for the Disk Usage plasmoid.

use inotify::{Inotify, WatchMask};
use serde::Serialize;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::ffi::CString;
use std::fs;
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::sync::mpsc::SyncSender;
use std::time::{Duration, Instant, SystemTime};
use zbus::blocking::Connection;
use zbus::zvariant::{OwnedObjectPath, OwnedValue};

const UDISKS2_DEST: &str = "org.freedesktop.UDisks2";
const UDISKS2_MANAGER_PATH: &str = "/org/freedesktop/UDisks2/Manager";
const UDISKS2_MANAGER_IFACE: &str = "org.freedesktop.UDisks2.Manager";
const UDISKS2_BLOCK_DEVICES_PREFIX: &str = "/org/freedesktop/UDisks2/block_devices/";

const UNRESTRICTED_FS: &[&str] = &[
    "ramfs",
    "proc",
    "sysfs",
    "devtmpfs",
    "devpts",
    "cgroup",
    "cgroup2",
    "pstore",
    "bpf",
    "tracefs",
    "debugfs",
    "securityfs",
    "efivarfs",
    "configfs",
    "fusectl",
    "hugetlbfs",
    "mqueue",
    "autofs",
    "binfmt_misc",
    "nsfs",
    "rpc_pipefs",
    "swap",
];
const IGNORED_FS: &[&str] = &["tmpfs", "squashfs", "overlay", "erofs"];
const NETWORK_FS: &[&str] = &["nfs", "nfs4", "cifs", "smb3", "sshfs"];
const BAD_STATES: &[&str] = &["offline", "transport-offline", "dead", "deleted", "faulty"];
const IGNORED_LABELS: &[&str] = &["EFI", "ESP", "BOOT", "BOOT_EFI", "BIOS_RVY", "RECOVERY"];
const GENERIC_PARTLABELS: &[&str] = &[
    "microsoft reserved partition",
    "basic data partition",
    "efi system partition",
    "linux filesystem",
    "linux swap",
    "bios boot partition",
];

#[derive(Clone, Debug, Default, PartialEq, Serialize)]
pub struct Snapshot {
    pub disks: Vec<DiskRow>,
    pub issues: Vec<DiskIssue>,
    #[serde(skip)]
    pub health_devices: Vec<String>,
    #[serde(skip)]
    pub tbw_devices: Vec<String>,
    #[serde(skip)]
    pub external_smart_devices: Vec<String>,
}

#[derive(Clone, Debug, PartialEq, Serialize)]
pub struct DiskRow {
    pub id: String,
    pub kname: String,
    pub device: String,
    pub name: String,
    pub model: String,
    pub fstype: String,
    pub external: bool,
    pub auto_external: bool,
    pub mounted: bool,
    pub mounts: Vec<String>,
    pub total: u64,
    pub used: u64,
    pub available: u64,
    pub percent: u64,
    pub failed: bool,
    pub error: String,
    pub tbw: String,
    pub smart_error: String,
    #[serde(skip)]
    pub smart_kname: String,
    #[serde(skip)]
    pub(crate) smart_knames: Vec<String>,
}

#[derive(Clone, Debug, PartialEq, Serialize)]
pub struct DiskIssue {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub id: Option<String>,
    pub disk: String,
    pub reason: String,
}

#[derive(Clone, Debug, Eq, PartialEq)]
struct Mount {
    fs_root: String,
    mount_point: String,
    major_minor: String,
    fs_type: String,
    source: String,
}

#[derive(Clone, Debug, Default)]
struct UdevInfo {
    fs_type: String,
    uuid: String,
    partuuid: String,
    ptuuid: String,
    label: String,
    partlabel: String,
    model: String,
    serial: String,
    wwn: String,
    transport: String,
    hotplug: bool,
    removable: bool,
}

#[derive(Clone, Debug)]
struct BlockNode {
    name: String,
    device: String,
    parent: Option<String>,
    slaves: Vec<String>,
    major_minor: String,
    size: u64,
    state: String,
    info: UdevInfo,
}

impl Snapshot {
    pub fn to_value(&self) -> serde_json::Value {
        serde_json::json!({"disks": self.disks, "issues": self.issues})
    }

    /// Stable partition/device identifiers mapped to the physical SMART kernel
    /// names backing them. Disk Usage stores identifiers in its settings while
    /// SMART probes use transient kernel names such as `sdb`.
    pub fn device_knames(&self) -> BTreeMap<String, Vec<String>> {
        let mut identities: BTreeMap<String, Vec<String>> = BTreeMap::new();
        for row in &self.disks {
            if row.id.is_empty() || row.smart_knames.is_empty() {
                continue;
            }
            let names = identities.entry(row.id.clone()).or_default();
            for name in &row.smart_knames {
                if !names.contains(name) {
                    names.push(name.clone());
                }
            }
        }
        for names in identities.values_mut() {
            names.sort();
        }
        identities
    }
}

pub struct DiskCollector {
    nodes: Vec<BlockNode>,
    failed_mounts: Vec<FailedMount>,
    failed_mounts_refreshed: Option<Instant>,
    topology_dirty: bool,
    fstab: HashMap<String, String>,
    fstab_mounts: HashSet<String>,
    fstab_stamp: Option<Option<(Option<SystemTime>, u64)>>,
}

impl DiskCollector {
    pub fn new() -> Result<Self, String> {
        let nodes = read_block_nodes(Path::new("/sys/class/block"), Path::new("/run/udev/data"))?;
        Ok(Self {
            nodes,
            failed_mounts: Vec::new(),
            failed_mounts_refreshed: None,
            topology_dirty: false,
            fstab: HashMap::new(),
            fstab_mounts: HashSet::new(),
            fstab_stamp: None,
        })
    }

    fn refresh_fstab_if_changed(&mut self) {
        let path = Path::new("/etc/fstab");
        let stamp = fs::metadata(path)
            .ok()
            .map(|meta| (meta.modified().ok(), meta.len()));
        if self.fstab_stamp == Some(stamp) {
            return;
        }
        self.fstab = if stamp.is_some() {
            read_fstab(path)
        } else {
            HashMap::new()
        };
        self.fstab_mounts = self.fstab.keys().cloned().collect();
        self.fstab_stamp = Some(stamp);
    }

    /// Capacity and mount state are refreshed frequently; static topology and udev metadata are
    /// only re-read after a block-device event.
    pub fn collect(
        &mut self,
        topology_changed: bool,
        configured_external_ids: &HashSet<String>,
    ) -> Result<Snapshot, String> {
        self.topology_dirty |= topology_changed;
        if self.topology_dirty {
            self.nodes =
                read_block_nodes(Path::new("/sys/class/block"), Path::new("/run/udev/data"))?;
            self.topology_dirty = false;
        }
        if topology_changed
            || self
                .failed_mounts_refreshed
                .is_none_or(|last| last.elapsed() >= Duration::from_secs(30))
        {
            self.failed_mounts = self.failed_systemd_mounts();
            self.failed_mounts_refreshed = Some(Instant::now());
        }
        self.refresh_fstab_if_changed();
        let mounts_text = fs::read_to_string("/proc/self/mountinfo")
            .map_err(|err| format!("could not read /proc/self/mountinfo: {err}"))?;
        let mounts = parse_mountinfo(&mounts_text, &self.fstab_mounts);
        if unknown_block_mounts(&mounts, &self.nodes) {
            self.nodes =
                read_block_nodes(Path::new("/sys/class/block"), Path::new("/run/udev/data"))?;
        }
        let present_block_devices = present_block_device_names();
        if let Some(present) = &present_block_devices {
            let cached = self
                .nodes
                .iter()
                .map(|node| node.name.as_str())
                .collect::<HashSet<_>>();
            if cached.iter().any(|name| !present.contains(*name))
                || present.iter().any(|name| !cached.contains(name.as_str()))
            {
                self.nodes =
                    read_block_nodes(Path::new("/sys/class/block"), Path::new("/run/udev/data"))?;
            }
        }
        let mut snapshot = build_snapshot(
            &mounts,
            &self.fstab,
            &self.nodes,
            &self.failed_mounts,
            configured_external_ids,
        );
        if let Some(present) = &present_block_devices {
            retain_present_block_rows(&mut snapshot, present);
        }
        Ok(snapshot)
    }
}

/// Blocks on sysfs topology events and coalesces them into a bounded notification.
pub fn watch_topology(sender: SyncSender<()>) -> ! {
    loop {
        let mut inotify = match Inotify::init() {
            Ok(inotify) => inotify,
            Err(error) => {
                eprintln!("watchers disk usage: could not initialize block event watcher: {error}");
                std::thread::sleep(Duration::from_secs(30));
                continue;
            }
        };
        if let Err(error) = inotify.watches().add(
            "/sys/class/block",
            WatchMask::CREATE | WatchMask::DELETE | WatchMask::MOVED_TO | WatchMask::MOVED_FROM,
        ) {
            eprintln!("watchers disk usage: could not watch /sys/class/block: {error}");
            std::thread::sleep(Duration::from_secs(30));
            continue;
        }
        let mut buffer = [0_u8; 8192];
        loop {
            match inotify.read_events_blocking(&mut buffer) {
                Ok(mut events) => {
                    if events.next().is_some() {
                        // The only caller uses a capacity-one queue. Repeated kernel events for
                        // one device add/remove are intentionally collapsed.
                        let _ = sender.try_send(());
                    }
                }
                Err(error) => {
                    eprintln!("watchers disk usage: block event watch failed: {error}");
                    break;
                }
            }
        }
    }
}

fn parse_mountinfo(text: &str, fstab_mounts: &HashSet<String>) -> Vec<Mount> {
    text.lines()
        .filter_map(|line| {
            let (left, right) = line.split_once(" - ")?;
            let left: Vec<_> = left.split_whitespace().collect();
            let right: Vec<_> = right.split_whitespace().collect();
            if left.len() < 5 || right.len() < 2 {
                return None;
            }
            let mount_point = normalize_path(&unescape(left[4]));
            let fs_type = right[0].to_ascii_lowercase();
            let source = unescape(right[1]);
            let super_options = right
                .get(2)
                .copied()
                .unwrap_or_default()
                .split(',')
                .map(|option| option.trim().to_ascii_lowercase())
                .filter(|option| !option.is_empty())
                .collect::<Vec<_>>();
            if UNRESTRICTED_FS.contains(&fs_type.as_str())
                || has_unrestricted_size_option(&super_options)
                || (!fstab_mounts.contains(&mount_point)
                    && (IGNORED_FS.contains(&fs_type.as_str())
                        || NETWORK_FS.contains(&fs_type.as_str())
                        || (fs_type.starts_with("fuse.") && !source.starts_with("/dev/"))))
            {
                return None;
            }
            Some(Mount {
                fs_root: unescape(left[3]),
                mount_point,
                major_minor: left[2].to_string(),
                fs_type,
                source,
            })
        })
        .collect()
}

fn read_fstab(path: &Path) -> HashMap<String, String> {
    let Ok(text) = fs::read_to_string(path) else {
        return HashMap::new();
    };
    text.lines()
        .filter_map(|line| {
            let line = line.trim();
            if line.is_empty() || line.starts_with('#') {
                return None;
            }
            let fields: Vec<_> = line.split_whitespace().collect();
            if fields.len() < 3 {
                return None;
            }
            let mount_point = normalize_path(&unescape(fields[1]));
            let fs_type = fields[2].to_ascii_lowercase();
            let options = fields
                .get(3)
                .copied()
                .unwrap_or_default()
                .to_ascii_lowercase()
                .split(',')
                .map(str::to_string)
                .collect::<Vec<_>>();
            if !mount_point.starts_with('/')
                || UNRESTRICTED_FS.contains(&fs_type.as_str())
                || options
                    .iter()
                    .any(|option| matches!(option.as_str(), "bind" | "rbind"))
                || has_unrestricted_size_option(&options)
            {
                return None;
            }
            Some((mount_point, unescape(fields[0])))
        })
        .collect()
}

fn read_block_nodes(sysfs: &Path, udev: &Path) -> Result<Vec<BlockNode>, String> {
    let entries = fs::read_dir(sysfs)
        .map_err(|error| format!("could not read {}: {error}", sysfs.display()))?;
    let mut nodes = entries
        .filter_map(Result::ok)
        .filter_map(|entry| block_node(&entry.path(), udev))
        .collect::<Vec<_>>();
    nodes.sort_by(|left, right| left.name.cmp(&right.name));
    Ok(nodes)
}

fn block_node(path: &Path, udev_dir: &Path) -> Option<BlockNode> {
    let name = path.file_name()?.to_string_lossy().into_owned();
    let canonical = fs::canonicalize(path).ok()?;
    let major_minor = fs::read_to_string(canonical.join("dev"))
        .ok()?
        .trim()
        .to_string();
    if major_minor.is_empty() {
        return None;
    }
    let is_partition = canonical.join("partition").exists();
    let parent = if is_partition {
        canonical
            .parent()?
            .file_name()
            .map(|name| name.to_string_lossy().into_owned())
    } else {
        None
    };
    let slaves = fs::read_dir(canonical.join("slaves"))
        .ok()
        .into_iter()
        .flatten()
        .filter_map(Result::ok)
        .map(|entry| entry.file_name().to_string_lossy().into_owned())
        .collect();
    let sectors = fs::read_to_string(canonical.join("size"))
        .ok()
        .and_then(|value| value.trim().parse::<u64>().ok())
        .unwrap_or_default();
    let mut info = read_udev(udev_dir.join(format!("b{major_minor}")));
    if read_clean(canonical.join("removable")) == "1" {
        info.removable = true;
    }
    if has_usb_sysfs_ancestor(&canonical) {
        info.transport = "usb".to_string();
    }
    let model = if info.model.is_empty() {
        read_clean(canonical.join("device/model"))
    } else {
        info.model.clone()
    };
    info.model = model;
    let state = read_clean(canonical.join("device/state")).to_ascii_lowercase();
    Some(BlockNode {
        name: name.clone(),
        device: format!("/dev/{name}"),
        parent,
        slaves,
        major_minor,
        size: sectors.saturating_mul(512),
        state,
        info,
    })
}

fn read_udev(path: PathBuf) -> UdevInfo {
    let mut info = UdevInfo::default();
    let Ok(text) = fs::read_to_string(path) else {
        return info;
    };
    for line in text.lines() {
        let Some((key, value)) = line
            .strip_prefix("E:")
            .and_then(|line| line.split_once('='))
        else {
            continue;
        };
        match key {
            "ID_FS_TYPE" => info.fs_type = value.to_ascii_lowercase(),
            "ID_FS_UUID" => info.uuid = value.to_ascii_lowercase(),
            "ID_PART_ENTRY_UUID" => info.partuuid = value.to_ascii_lowercase(),
            "ID_PART_TABLE_UUID" => info.ptuuid = value.to_ascii_lowercase(),
            "ID_FS_LABEL" => info.label = value.to_string(),
            "ID_PART_ENTRY_NAME" => info.partlabel = value.to_string(),
            "ID_MODEL_FROM_DATABASE" | "ID_MODEL" if info.model.is_empty() => {
                info.model = value.replace('_', " ");
            }
            "ID_SERIAL_SHORT" => info.serial = value.to_string(),
            "ID_WWN" | "ID_WWN_WITH_EXTENSION" if info.wwn.is_empty() => {
                info.wwn = value.to_string();
            }
            "ID_BUS" if info.transport != "usb" => info.transport = value.to_ascii_lowercase(),
            "ID_USB_DRIVER" if !value.is_empty() => info.transport = "usb".to_string(),
            "ID_DRIVE_FLASH_SD" | "ID_DRIVE_THUMB" => info.hotplug = value == "1",
            "ID_DRIVE_REMOVABLE" => info.removable = value == "1",
            _ => {}
        }
    }
    info
}

#[derive(Clone, Debug)]
struct FailedMount {
    what: String,
    unit: String,
}

impl DiskCollector {
    fn failed_systemd_mounts(&mut self) -> Vec<FailedMount> {
        type UnitInfo = (
            String,
            String,
            String,
            String,
            String,
            OwnedObjectPath,
            String,
            String,
            u32,
        );
        let Some(connection) = crate::dbus::system() else {
            return Vec::new();
        };
        let Ok(reply) = connection.call_method(
            Some("org.freedesktop.systemd1"),
            "/org/freedesktop/systemd1",
            Some("org.freedesktop.systemd1.Manager"),
            "ListUnits",
            &(),
        ) else {
            crate::dbus::clear_system();
            return Vec::new();
        };
        let units = reply
            .body()
            .deserialize::<Vec<UnitInfo>>()
            .unwrap_or_default();
        units
            .into_iter()
            .filter_map(|unit| {
                let unit_name = &unit.0;
                if !unit_name.ends_with(".mount") || unit.3 != "failed" {
                    return None;
                }
                let what =
                    systemd_mount_property(&connection, unit.5.as_str(), "What").unwrap_or_default();
                let fs_type = systemd_mount_property(&connection, unit.5.as_str(), "Type")
                    .unwrap_or_default()
                    .to_ascii_lowercase();
                if NETWORK_FS.contains(&fs_type.as_str()) || fs_type.starts_with("fuse.") {
                    return None;
                }
                Some(FailedMount {
                    what,
                    unit: unit_name.clone(),
                })
            })
            .collect()
    }
}

fn systemd_mount_property(connection: &Connection, path: &str, property: &str) -> Option<String> {
    let reply = connection
        .call_method(
            Some("org.freedesktop.systemd1"),
            path,
            Some("org.freedesktop.DBus.Properties"),
            "Get",
            &("org.freedesktop.systemd1.Mount", property),
        )
        .ok()?;
    let value: OwnedValue = reply.body().deserialize().ok()?;
    String::try_from(value).ok()
}

fn present_block_device_names() -> Option<HashSet<String>> {
    udisks2_block_device_names().or_else(sysfs_block_device_names)
}

fn udisks2_block_device_names() -> Option<HashSet<String>> {
    let connection = crate::dbus::system()?;
    let options = HashMap::<String, OwnedValue>::new();
    let reply = match connection.call_method(
        Some(UDISKS2_DEST),
        UDISKS2_MANAGER_PATH,
        Some(UDISKS2_MANAGER_IFACE),
        "GetBlockDevices",
        &(options,),
    ) {
        Ok(reply) => reply,
        Err(zbus::Error::InputOutput(_)) => {
            crate::dbus::clear_system();
            return None;
        }
        Err(_) => return None,
    };
    let objects = reply.body().deserialize::<Vec<OwnedObjectPath>>().ok()?;
    Some(block_device_names_from_paths(
        objects.iter().map(|path| path.as_str()),
    ))
}

fn sysfs_block_device_names() -> Option<HashSet<String>> {
    let entries = fs::read_dir("/sys/class/block").ok()?;
    Some(
        entries
            .filter_map(Result::ok)
            .map(|entry| entry.file_name().to_string_lossy().into_owned())
            .collect(),
    )
}

fn block_device_names_from_paths<'a>(paths: impl Iterator<Item = &'a str>) -> HashSet<String> {
    paths
        .filter_map(|path| {
            path.strip_prefix(UDISKS2_BLOCK_DEVICES_PREFIX)
                .filter(|name| !name.is_empty() && !name.contains('/'))
                .map(str::to_string)
        })
        .collect()
}

/// UDisks2 is the authority for mounted/unmounted block devices. A removable
/// partition can remain in the collector's sysfs cache after it was unmounted
/// and unplugged; filtering its row prevents a dead Mount button from staying
/// on screen when the block-device object no longer exists.
fn retain_present_block_rows(snapshot: &mut Snapshot, present: &HashSet<String>) {
    snapshot
        .disks
        .retain(|row| row.kname.is_empty() || present.contains(&row.kname));
    let active_ids = snapshot
        .disks
        .iter()
        .map(|row| row.id.as_str())
        .collect::<HashSet<_>>();
    snapshot
        .issues
        .retain(|issue| issue.id.as_deref().is_none_or(|id| active_ids.contains(id)));
    snapshot
        .health_devices
        .retain(|name| present.contains(name));
    snapshot.tbw_devices.retain(|name| present.contains(name));
    snapshot
        .external_smart_devices
        .retain(|name| present.contains(name));
}

fn unknown_block_mounts(mounts: &[Mount], nodes: &[BlockNode]) -> bool {
    mounts.iter().any(|mount| {
        mount.source.starts_with("/dev/")
            && !nodes.iter().any(|node| {
                node.major_minor == mount.major_minor
                    || mount
                        .source
                        .strip_prefix("/dev/")
                        .is_some_and(|name| node.name == name)
            })
    })
}

fn failed_mount_matches(what: &str, mount: &Mount, node: Option<&BlockNode>) -> bool {
    if what.is_empty() {
        return false;
    }
    if what == mount.source || what == mount.mount_point {
        return true;
    }
    let Some(node) = node else {
        return false;
    };
    match what.strip_prefix("UUID=") {
        Some(value) if node.info.uuid.eq_ignore_ascii_case(value) => return true,
        _ => {}
    }
    match what.strip_prefix("PARTUUID=") {
        Some(value) if node.info.partuuid.eq_ignore_ascii_case(value) => return true,
        _ => {}
    }
    match what.strip_prefix("LABEL=") {
        Some(value) if node.info.label == value || node.info.partlabel == value => return true,
        _ => {}
    }
    what == node.device
        || what
            .strip_prefix("/dev/")
            .is_some_and(|name| name == node.name)
}

fn build_snapshot(
    mounts: &[Mount],
    fstab: &HashMap<String, String>,
    nodes: &[BlockNode],
    failed_mounts: &[FailedMount],
    configured_external_ids: &HashSet<String>,
) -> Snapshot {
    let by_dev = nodes
        .iter()
        .map(|node| (node.major_minor.as_str(), node))
        .collect::<HashMap<_, _>>();
    let by_name = nodes
        .iter()
        .map(|node| (node.name.as_str(), node))
        .collect::<HashMap<_, _>>();
    let mut rows: BTreeMap<String, DiskRow> = BTreeMap::new();
    let mut mount_records: HashMap<String, Vec<Mount>> = HashMap::new();
    let mut issues = Vec::new();
    let mut matched_failed_mounts = HashSet::new();

    for mount in mounts {
        let node = by_dev.get(mount.major_minor.as_str()).copied().or_else(|| {
            let name = mount.source.strip_prefix("/dev/")?;
            by_name.get(name).copied()
        });
        if let Some(node) = node {
            let backing_disks = physical_disks(node, &by_name);
            let disk = backing_disks.first().copied().unwrap_or(node);
            let row = rows
                .entry(node.name.clone())
                .or_insert_with(|| row_for_node(node, disk, mount, true));
            if row.smart_knames.is_empty() {
                row.smart_knames = backing_disks
                    .iter()
                    .filter(|device| is_smart_device(&device.name))
                    .map(|device| device.name.clone())
                    .collect();
                row.smart_kname = row.smart_knames.first().cloned().unwrap_or_default();
            }
            for backing_disk in &backing_disks {
                if BAD_STATES.contains(&backing_disk.state.as_str()) {
                    append_error(row, &format!("Device state: {}", backing_disk.state));
                }
            }
            if row.fstype == "btrfs" && btrfs_missing_error(&node.info.uuid) {
                append_error(row, "Btrfs device missing");
            }
            for (index, failed) in failed_mounts.iter().enumerate() {
                if failed_mount_matches(&failed.what, mount, Some(node)) {
                    matched_failed_mounts.insert(index);
                    append_error(row, &format!("Mount unit {} failed", failed.unit));
                }
            }
            let record = mount_records.entry(node.name.clone()).or_default();
            if !record
                .iter()
                .any(|existing| existing.mount_point == mount.mount_point)
            {
                record.push(mount.clone());
            }
            continue;
        }

        // Keep configured non-block mounts, including network filesystems. Other transient
        // network and FUSE mounts were filtered while parsing mountinfo.
        if fstab.contains_key(&mount.mount_point) {
            let id = format!("mount:{}", mount.mount_point);
            let mut row = DiskRow {
                id,
                kname: String::new(),
                device: mount.source.clone(),
                name: mount.mount_point.clone(),
                model: String::new(),
                fstype: mount.fs_type.clone(),
                external: NETWORK_FS.contains(&mount.fs_type.as_str()),
                auto_external: NETWORK_FS.contains(&mount.fs_type.as_str()),
                mounted: true,
                mounts: vec![mount.mount_point.clone()],
                total: 0,
                used: 0,
                available: 0,
                percent: 0,
                failed: false,
                error: String::new(),
                tbw: String::new(),
                smart_error: String::new(),
                smart_kname: String::new(),
                smart_knames: Vec::new(),
            };
            if let Some(capacity) = statvfs_capacity(Path::new(&mount.mount_point)) {
                set_capacity(&mut row, capacity);
            } else {
                append_error(
                    &mut row,
                    &format!("Could not read filesystem capacity ({})", mount.mount_point),
                );
            }
            for (index, failed) in failed_mounts.iter().enumerate() {
                if failed_mount_matches(&failed.what, mount, None) {
                    matched_failed_mounts.insert(index);
                    append_error(&mut row, &format!("Mount unit {} failed", failed.unit));
                }
            }
            rows.insert(row.id.clone(), row);
        }
    }

    for (name, records) in &mut mount_records {
        records.sort_by(|left, right| mount_order(left).cmp(&mount_order(right)));
        let Some(row) = rows.get_mut(name) else {
            continue;
        };
        row.mounts = records
            .iter()
            .map(|mount| mount.mount_point.clone())
            .collect();
        if let Some(primary) = records.first() {
            row.name = partition_name(
                &primary.mount_point,
                useful_label(&by_name.get(name.as_str()).copied().unwrap().info),
                row.external,
                &row.device,
            );
        }
        let mut capacity_error = None;
        for mount in records.iter() {
            if let Some(capacity) = statvfs_capacity(Path::new(&mount.mount_point)) {
                set_capacity(row, capacity);
                capacity_error = None;
                break;
            }
            capacity_error = Some(format!(
                "Could not read filesystem capacity ({})",
                mount.mount_point
            ));
        }
        if let Some(error) = capacity_error {
            append_error(row, &error);
        }
    }

    // Marking one partition external (mounted or unmounted) also excludes the
    // sibling partitions and physical disk backing it from SMART health checks.
    let mut user_external_knames: HashSet<String> = rows
        .values()
        .filter(|row| configured_external_ids.contains(&row.id))
        .flat_map(|row| row.smart_knames.iter().cloned())
        .collect();
    for node in nodes {
        if configured_external_ids.contains(&partition_id(node)) {
            for disk in physical_disks(node, &by_name) {
                if is_smart_device(&disk.name) {
                    user_external_knames.insert(disk.name.clone());
                }
            }
        }
    }

    // The old widget included unmounted removable partitions and reported an unhealthy physical
    // disk even when no filesystem on it was mounted.
    for node in nodes {
        let backing_disks = physical_disks(node, &by_name);
        let disk = backing_disks.first().copied().unwrap_or(node);
        let auto_external = is_external(&disk.info) || is_external(&node.info);
        let node_id = partition_id(node);
        let external = auto_external
            || configured_external_ids.contains(&node_id)
            || backing_disks
                .iter()
                .any(|backing| user_external_knames.contains(&backing.name));
        if node.parent.is_some()
            && external
            && node.size > 0
            && !node.info.fs_type.is_empty()
            && !is_hidden_fs(&node.info.fs_type)
            && !rows.contains_key(&node.name)
        {
            let mount = Mount {
                fs_root: String::new(),
                mount_point: String::new(),
                major_minor: node.major_minor.clone(),
                fs_type: node.info.fs_type.clone(),
                source: node.device.clone(),
            };
            let mut row = row_for_node(node, disk, &mount, false);
            row.auto_external = auto_external;
            row.external = external;
            row.smart_knames = backing_disks
                .iter()
                .filter(|device| is_smart_device(&device.name))
                .map(|device| device.name.clone())
                .collect();
            row.smart_kname = row.smart_knames.first().cloned().unwrap_or_default();
            row.name = partition_name("", useful_label(&node.info), true, &node.device);
            row.total = node.size;
            row.available = node.size;
            rows.insert(node.name.clone(), row);
        }
        if node.parent.is_none()
            && BAD_STATES.contains(&node.state.as_str())
            && !rows
                .values()
                .any(|row| row.smart_knames.iter().any(|name| name == &node.name))
        {
            issues.push(DiskIssue {
                id: Some(format!("dev:{}", node.device)),
                disk: node.device.clone(),
                reason: format!("Device state: {}", node.state),
            });
        }
    }
    for row in rows.values_mut() {
        if configured_external_ids.contains(&row.id)
            || row
                .smart_knames
                .iter()
                .any(|name| user_external_knames.contains(name))
        {
            row.external = true;
        }
    }

    for (index, failed) in failed_mounts.iter().enumerate() {
        if !matched_failed_mounts.contains(&index) {
            issues.push(DiskIssue {
                id: None,
                disk: if failed.what.is_empty() {
                    failed.unit.clone()
                } else {
                    failed.what.clone()
                },
                reason: format!("Mount unit {} failed", failed.unit),
            });
        }
    }

    let mut external_names: HashSet<String> = nodes
        .iter()
        .filter(|node| {
            node.parent.is_none() && is_smart_device(&node.name) && is_external(&node.info)
        })
        .map(|node| node.name.clone())
        .collect();
    for row in rows.values().filter(|row| row.external) {
        external_names.extend(row.smart_knames.iter().cloned());
    }
    external_names.extend(user_external_knames.iter().cloned());
    let mut external_smart_devices = external_names.iter().cloned().collect::<Vec<_>>();
    external_smart_devices.sort();
    external_smart_devices.dedup();

    let mut tbw_devices = rows
        .values()
        .filter(|row| row.mounted && !row.external && !row.smart_kname.is_empty())
        .flat_map(|row| {
            row.smart_knames
                .iter()
                .filter(|name| !external_names.contains(name.as_str()))
                .cloned()
        })
        .collect::<Vec<_>>();
    tbw_devices.sort();
    tbw_devices.dedup();

    let mut health_devices = nodes
        .iter()
        .filter(|node| {
            node.parent.is_none()
                && node.slaves.is_empty()
                && !node.name.starts_with("loop")
                && !node.name.starts_with("zram")
                && !node.name.starts_with("ram")
                && !node.name.starts_with("fd")
                && (node.size > 0 || BAD_STATES.contains(&node.state.as_str()))
                && !is_external(&node.info)
                && !external_names.contains(&node.name)
        })
        .map(|node| node.name.clone())
        .collect::<Vec<_>>();
    health_devices.sort();
    health_devices.dedup();

    let mut disks = rows.into_values().collect::<Vec<_>>();
    disks.sort_by(|a, b| {
        (
            !a.mounts.iter().any(|mount| mount == "/"),
            a.external,
            a.kname.is_empty(),
            &a.name,
        )
            .cmp(&(
                !b.mounts.iter().any(|mount| mount == "/"),
                b.external,
                b.kname.is_empty(),
                &b.name,
            ))
    });

    for disk in &disks {
        if disk.failed {
            issues.push(DiskIssue {
                id: Some(disk.id.clone()),
                disk: disk.name.clone(),
                reason: disk.error.clone(),
            });
        }
    }
    Snapshot {
        disks,
        issues,
        health_devices,
        tbw_devices,
        external_smart_devices,
    }
}

fn physical_disks<'a>(
    node: &'a BlockNode,
    by_name: &HashMap<&str, &'a BlockNode>,
) -> Vec<&'a BlockNode> {
    fn visit<'a>(
        node: &'a BlockNode,
        by_name: &HashMap<&str, &'a BlockNode>,
        seen: &mut HashSet<String>,
        result: &mut Vec<&'a BlockNode>,
    ) {
        if !seen.insert(node.name.clone()) {
            return;
        }
        if let Some(parent) = node
            .parent
            .as_deref()
            .and_then(|name| by_name.get(name).copied())
        {
            visit(parent, by_name, seen, result);
        } else if !node.slaves.is_empty() {
            for slave in &node.slaves {
                if let Some(device) = by_name.get(slave.as_str()).copied() {
                    visit(device, by_name, seen, result);
                }
            }
        } else {
            result.push(node);
        }
    }
    let mut result = Vec::new();
    visit(node, by_name, &mut HashSet::new(), &mut result);
    result
}

fn is_smart_device(name: &str) -> bool {
    !name.starts_with("loop")
        && !name.starts_with("zram")
        && !name.starts_with("ram")
        && !name.starts_with("fd")
        && !name.starts_with("dm-")
        && !name.starts_with("md")
}

fn row_for_node(node: &BlockNode, disk: &BlockNode, mount: &Mount, mounted: bool) -> DiskRow {
    let external = is_external(&disk.info) || is_external(&node.info);
    let fstype = if node.info.fs_type.is_empty() {
        mount.fs_type.clone()
    } else {
        node.info.fs_type.clone()
    };
    DiskRow {
        id: partition_id(node),
        kname: node.name.clone(),
        device: node.device.clone(),
        name: partition_name(
            &mount.mount_point,
            useful_label(&node.info).or_else(|| useful_label(&disk.info)),
            external,
            &node.device,
        ),
        model: disk.info.model.clone(),
        fstype,
        external,
        auto_external: external,
        mounted,
        mounts: if mounted && !mount.mount_point.is_empty() {
            vec![mount.mount_point.clone()]
        } else {
            Vec::new()
        },
        total: 0,
        used: 0,
        available: 0,
        percent: 0,
        failed: false,
        error: String::new(),
        tbw: String::new(),
        smart_error: String::new(),
        smart_kname: disk.name.clone(),
        smart_knames: vec![disk.name.clone()]
            .into_iter()
            .filter(|name| is_smart_device(name))
            .collect(),
    }
}

fn partition_name(
    mount_point: &str,
    label: Option<String>,
    external: bool,
    device: &str,
) -> String {
    if external {
        format!(
            "{} (Ext)",
            label.unwrap_or_else(|| {
                if mount_point.is_empty() {
                    device.to_string()
                } else {
                    mount_point.to_string()
                }
            })
        )
    } else if !mount_point.is_empty() {
        mount_point.to_string()
    } else {
        label.unwrap_or_else(|| device.to_string())
    }
}

fn mount_order(mount: &Mount) -> (bool, bool, usize, &str) {
    (
        mount.mount_point != "/",
        mount.fs_root != "/",
        mount.mount_point.len(),
        &mount.mount_point,
    )
}

fn set_capacity(row: &mut DiskRow, capacity: Capacity) {
    row.total = capacity.total;
    row.used = capacity.used;
    row.available = capacity.available;
    row.percent = capacity.percent;
}

fn partition_id(node: &BlockNode) -> String {
    if !node.info.partuuid.is_empty() {
        format!("partuuid:{}", node.info.partuuid)
    } else if !node.info.uuid.is_empty() {
        format!("uuid:{}", node.info.uuid)
    } else if !node.info.ptuuid.is_empty() {
        format!("ptuuid:{}", node.info.ptuuid)
    } else if !node.info.wwn.is_empty() {
        format!("wwn:{}", node.info.wwn)
    } else if !node.info.serial.is_empty() {
        format!("serial:{}", node.info.serial)
    } else {
        format!("dev:{}", node.device)
    }
}

fn useful_label(info: &UdevInfo) -> Option<String> {
    let label = info.label.trim();
    if !label.is_empty() && !IGNORED_LABELS.contains(&label.to_ascii_uppercase().as_str()) {
        return Some(label.to_string());
    }
    let partlabel = info.partlabel.trim();
    if !partlabel.is_empty()
        && !IGNORED_LABELS.contains(&partlabel.to_ascii_uppercase().as_str())
        && !GENERIC_PARTLABELS.contains(&partlabel.to_ascii_lowercase().as_str())
    {
        return Some(partlabel.to_string());
    }
    None
}

fn is_external(info: &UdevInfo) -> bool {
    info.hotplug || info.removable || info.transport == "usb"
}

fn has_usb_sysfs_ancestor(path: &Path) -> bool {
    path.components().any(|component| {
        let text = component.as_os_str().to_string_lossy();
        text.starts_with("usb") && text.as_bytes().get(3).is_some_and(u8::is_ascii_digit)
    })
}

fn is_hidden_fs(fs_type: &str) -> bool {
    UNRESTRICTED_FS.contains(&fs_type)
        || IGNORED_FS.contains(&fs_type)
        || matches!(
            fs_type,
            "crypto_luks" | "bitloc" | "lvm2_member" | "linux_raid_member"
        )
}

fn btrfs_missing_error(uuid: &str) -> bool {
    if uuid.is_empty() {
        return false;
    }
    let dir = Path::new("/sys/fs/btrfs")
        .join(uuid.to_ascii_lowercase())
        .join("devinfo");
    let Ok(entries) = fs::read_dir(dir) else {
        return false;
    };
    entries.filter_map(Result::ok).any(|entry| {
        fs::read_to_string(entry.path().join("missing")).is_ok_and(|value| value.trim() == "1")
    })
}

fn append_error(row: &mut DiskRow, message: &str) {
    if row.error.split("; ").any(|existing| existing == message) {
        return;
    }
    if !row.error.is_empty() {
        row.error.push_str("; ");
    }
    row.error.push_str(message);
    row.failed = true;
}

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
struct Capacity {
    total: u64,
    used: u64,
    available: u64,
    percent: u64,
}

fn capacity_from_blocks(
    blocks: u64,
    free_blocks: u64,
    available_blocks: u64,
    block_size: u64,
) -> Capacity {
    let total = blocks.saturating_mul(block_size);
    let used = blocks
        .saturating_sub(free_blocks)
        .saturating_mul(block_size);
    let available = available_blocks.saturating_mul(block_size);
    let usable = used.saturating_add(available);
    let percent = match usable {
        0 if total > 0 => 100,
        0 => 0,
        usable => (used.saturating_mul(100).saturating_add(usable / 2) / usable).min(100),
    };
    Capacity {
        total,
        used,
        available,
        percent,
    }
}

fn statvfs_capacity(path: &Path) -> Option<Capacity> {
    let path = CString::new(path.as_os_str().as_bytes()).ok()?;
    let mut stats = unsafe { std::mem::zeroed::<libc::statvfs>() };
    if unsafe { libc::statvfs(path.as_ptr(), &mut stats) } != 0 {
        return None;
    }
    let block_size = if stats.f_frsize == 0 {
        stats.f_bsize
    } else {
        stats.f_frsize
    } as u64;
    Some(capacity_from_blocks(
        stats.f_blocks as u64,
        stats.f_bfree as u64,
        stats.f_bavail as u64,
        block_size,
    ))
}

fn has_unrestricted_size_option(options: &[String]) -> bool {
    options.iter().any(|option| {
        let Some(value) = option.strip_prefix("size=") else {
            return false;
        };
        let value = value
            .trim()
            .trim_end_matches(['k', 'm', 'g', 't', 'p', 'e', 'i', 'b', '%']);
        !value.is_empty() && value.bytes().all(|byte| byte == b'0')
    })
}

fn normalize_path(path: &str) -> String {
    let normalized = Path::new(path).components().collect::<PathBuf>();
    normalized.to_string_lossy().into_owned()
}

use rust_common::fs_util::unescape_octal as unescape;

fn read_clean(path: PathBuf) -> String {
    fs::read_to_string(path)
        .map(|value| value.split_whitespace().collect::<Vec<_>>().join(" "))
        .unwrap_or_default()
}

#[cfg(test)]
mod tests {
    use super::{
        block_device_names_from_paths, build_snapshot, capacity_from_blocks,
        has_unrestricted_size_option, parse_mountinfo, read_fstab, retain_present_block_rows,
        unescape, unknown_block_mounts, BlockNode, Mount, UdevInfo,
    };
    use std::collections::{HashMap, HashSet};

    #[test]
    fn mountinfo_unescapes_spaces_and_filters_unconfigured_transient_mounts() {
        let input = "36 25 8:1 / /mount/My\\040Disk rw,relatime - ext4 /dev/sda1 rw\n37 25 0:44 / /run rw,nosuid - tmpfs tmpfs rw,size=1g\n";
        let mounts = parse_mountinfo(input, &HashSet::new());
        assert_eq!(mounts.len(), 1);
        assert_eq!(mounts[0].mount_point, "/mount/My Disk");
        assert_eq!(mounts[0].source, "/dev/sda1");
        assert_eq!(unescape("/a\\134b"), "/a\\b");
    }

    #[test]
    fn capacity_uses_available_blocks_after_reserved_space() {
        let capacity = capacity_from_blocks(100, 20, 10, 4096);
        assert_eq!(capacity.total, 409_600);
        assert_eq!(capacity.used, 327_680);
        assert_eq!(capacity.available, 40_960);
        assert_eq!(capacity.percent, 89);
    }

    #[test]
    fn filters_only_zero_sized_mounts() {
        assert!(has_unrestricted_size_option(&["size=0".into()]));
        assert!(has_unrestricted_size_option(&["size=000%".into()]));
        assert!(!has_unrestricted_size_option(&["size=1g".into()]));
        assert!(!has_unrestricted_size_option(&["size=2%".into()]));
    }

    #[test]
    fn fstab_skips_unrestricted_tmpfs_sizes() {
        let path = std::env::temp_dir().join(format!(
            "watchers-fstab-test-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::write(
            &path,
            "tmpfs /run/volatile tmpfs defaults,size=000% 0 0\n/dev/sda1 /mnt/data ext4 defaults 0 2\n",
        )
        .unwrap();
        let mounts = read_fstab(&path);
        assert!(!mounts.contains_key("/run/volatile"));
        assert_eq!(
            mounts.get("/mnt/data").map(String::as_str),
            Some("/dev/sda1")
        );
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn includes_unmounted_external_filesystem_partitions() {
        let disk = BlockNode {
            name: "sdb".into(),
            device: "/dev/sdb".into(),
            parent: None,
            slaves: Vec::new(),
            major_minor: "8:16".into(),
            size: 2_000_000,
            state: "running".into(),
            info: UdevInfo {
                model: "USB Disk".into(),
                transport: "usb".into(),
                ..UdevInfo::default()
            },
        };
        let partition = BlockNode {
            name: "sdb1".into(),
            device: "/dev/sdb1".into(),
            parent: Some("sdb".into()),
            slaves: Vec::new(),
            major_minor: "8:17".into(),
            size: 1_000_000,
            state: String::new(),
            info: UdevInfo {
                fs_type: "ext4".into(),
                label: "Backup".into(),
                partuuid: "abcd".into(),
                ..UdevInfo::default()
            },
        };
        let snapshot = build_snapshot(
            &[],
            &HashMap::new(),
            &[disk, partition],
            &[],
            &HashSet::new(),
        );
        let row = snapshot
            .disks
            .iter()
            .find(|row| row.device == "/dev/sdb1")
            .unwrap();
        assert!(!row.mounted);
        assert!(row.external);
        assert_eq!(row.total, 1_000_000);
        assert_eq!(row.available, 1_000_000);
        assert_eq!(row.name, "Backup (Ext)");
        assert_eq!(row.id, "partuuid:abcd");
        assert_eq!(row.smart_kname, "sdb");
        assert_eq!(snapshot.tbw_devices, Vec::<String>::new());
        assert_eq!(snapshot.health_devices, Vec::<String>::new());
        assert_eq!(snapshot.external_smart_devices, vec!["sdb"]);
    }

    #[test]
    fn excludes_user_marked_external_disk_but_keeps_internal_smart_health() {
        let internal = BlockNode {
            name: "sda".into(),
            device: "/dev/sda".into(),
            parent: None,
            slaves: Vec::new(),
            major_minor: "8:0".into(),
            size: 4_000_000,
            state: "running".into(),
            info: UdevInfo {
                model: "Internal SSD".into(),
                transport: "sata".into(),
                ..UdevInfo::default()
            },
        };
        let marked_external = BlockNode {
            name: "sdb".into(),
            device: "/dev/sdb".into(),
            parent: None,
            slaves: Vec::new(),
            major_minor: "8:16".into(),
            size: 2_000_000,
            state: "running".into(),
            info: UdevInfo {
                model: "External Dock".into(),
                transport: "sata".into(),
                ..UdevInfo::default()
            },
        };
        let marked_partition = BlockNode {
            name: "sdb1".into(),
            device: "/dev/sdb1".into(),
            parent: Some("sdb".into()),
            slaves: Vec::new(),
            major_minor: "8:17".into(),
            size: 1_000_000,
            state: String::new(),
            info: UdevInfo {
                fs_type: "ext4".into(),
                label: "Archive".into(),
                partuuid: "external-partition".into(),
                ..UdevInfo::default()
            },
        };
        let sibling_partition = BlockNode {
            name: "sdb2".into(),
            device: "/dev/sdb2".into(),
            parent: Some("sdb".into()),
            slaves: Vec::new(),
            major_minor: "8:18".into(),
            size: 1_000_000,
            state: String::new(),
            info: UdevInfo {
                fs_type: "ext4".into(),
                label: "Archive Two".into(),
                partuuid: "external-partition-two".into(),
                ..UdevInfo::default()
            },
        };
        let configured = HashSet::from(["partuuid:external-partition".to_string()]);
        let snapshot = build_snapshot(
            &[],
            &HashMap::new(),
            &[internal, marked_external, marked_partition, sibling_partition],
            &[],
            &configured,
        );
        assert_eq!(snapshot.health_devices, vec!["sda"]);
        assert_eq!(snapshot.external_smart_devices, vec!["sdb"]);
        for row in snapshot
            .disks
            .iter()
            .filter(|row| row.smart_kname == "sdb")
        {
            assert!(row.external);
        }
        assert_eq!(
            snapshot
                .device_knames()
                .get("partuuid:external-partition")
                .cloned(),
            Some(vec!["sdb".to_string()])
        );
    }

    #[test]
    fn retains_internal_failed_mount_issues_while_excluding_external_health() {
        let internal = BlockNode {
            name: "sda".into(),
            device: "/dev/sda".into(),
            parent: None,
            slaves: Vec::new(),
            major_minor: "8:0".into(),
            size: 4_000_000,
            state: "running".into(),
            info: UdevInfo::default(),
        };
        let internal_partition = BlockNode {
            name: "sda1".into(),
            device: "/dev/sda1".into(),
            parent: Some("sda".into()),
            slaves: Vec::new(),
            major_minor: "8:1".into(),
            size: 4_000_000,
            state: String::new(),
            info: UdevInfo {
                fs_type: "ext4".into(),
                uuid: "internal-fs".into(),
                ..UdevInfo::default()
            },
        };
        let mount = Mount {
            fs_root: "/".into(),
            mount_point: "/mnt/data".into(),
            major_minor: "8:1".into(),
            fs_type: "ext4".into(),
            source: "/dev/sda1".into(),
        };
        let failed = super::FailedMount {
            what: "/dev/sda1".into(),
            unit: "mnt-data.mount".into(),
        };
        let snapshot = build_snapshot(
            &[mount],
            &HashMap::new(),
            &[internal, internal_partition],
            &[failed],
            &HashSet::new(),
        );
        assert_eq!(snapshot.health_devices, vec!["sda"]);
        assert!(snapshot.issues.iter().any(|issue| {
            issue.disk == "/mnt/data" && issue.reason.contains("Mount unit mnt-data.mount failed")
        }));
    }

    #[test]
    fn matches_failed_mount_units_by_device_identity() {
        use super::failed_mount_matches;
        let node = BlockNode {
            name: "nvme0n1p2".into(),
            device: "/dev/nvme0n1p2".into(),
            parent: Some("nvme0n1".into()),
            slaves: Vec::new(),
            major_minor: "259:2".into(),
            size: 1,
            state: String::new(),
            info: UdevInfo {
                uuid: "filesystem-id".into(),
                ..UdevInfo::default()
            },
        };
        let mount = Mount {
            fs_root: "/".into(),
            mount_point: "/mnt/data".into(),
            major_minor: "259:2".into(),
            fs_type: "ext4".into(),
            source: node.device.clone(),
        };
        assert!(failed_mount_matches(
            "UUID=filesystem-id",
            &mount,
            Some(&node)
        ));
        assert!(failed_mount_matches("/dev/nvme0n1p2", &mount, Some(&node)));
        assert!(!failed_mount_matches("UUID=other", &mount, Some(&node)));
    }

    #[test]
    fn detects_usb_sysfs_paths_and_usb_drivers_without_marking_internal_sata_external() {
        use super::{has_usb_sysfs_ancestor, is_external, read_udev};
        use std::path::Path;

        assert!(has_usb_sysfs_ancestor(Path::new(
            "/sys/devices/pci0000:00/0000:00:14.0/usb2/2-3/2-3:1.0/host6/target6:0:0/6:0:0:0/block/sdb"
        )));
        assert!(!has_usb_sysfs_ancestor(Path::new(
            "/sys/devices/pci0000:00/0000:00:17.0/ata1/host0/target0:0:0/0:0:0:0/block/sda"
        )));

        let dir = std::env::temp_dir().join(format!("watchers-udev-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let uasp = dir.join("b8:16");
        std::fs::write(&uasp, "E:ID_BUS=scsi\nE:ID_USB_DRIVER=uas\nE:ID_HOTPLUG=1\n").unwrap();
        let uasp_info = read_udev(uasp);
        assert_eq!(uasp_info.transport, "usb");
        assert!(is_external(&uasp_info));

        // Internal SATA ports with BIOS hotplug enabled must not be treated as external.
        let sata = dir.join("b8:0");
        std::fs::write(&sata, "E:ID_BUS=ata\nE:ID_HOTPLUG=1\n").unwrap();
        let sata_info = read_udev(sata);
        assert_eq!(sata_info.transport, "ata");
        assert!(!is_external(&sata_info));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn mountinfo_keeps_external_drives_and_block_backed_fuse_mounts() {
        let input = "\
40 25 8:17 / /run/media/sample-user/TEST_VOLUME rw,relatime shared:10 - ext4 /dev/sdb1 rw\n\
41 25 8:33 / /run/media/sample-user/FUSE_VOLUME rw,relatime - fuse.exfat-fuse /dev/sdc1 rw\n\
42 25 0:50 / /run/user/1000/doc rw,nosuid,nodev,relatime shared:20 - fuse.portal portal rw\n\
43 25 0:51 / /run/user/1000/gvfs rw,nosuid,nodev,relatime - fuse.gvfsd-fuse gvfsd-fuse rw\n";
        let mounts = parse_mountinfo(input, &HashSet::new());
        assert_eq!(mounts.len(), 2);
        assert_eq!(mounts[0].mount_point, "/run/media/sample-user/TEST_VOLUME");
        assert_eq!(mounts[0].source, "/dev/sdb1");
        assert_eq!(mounts[0].fs_type, "ext4");
        assert_eq!(mounts[1].mount_point, "/run/media/sample-user/FUSE_VOLUME");
        assert_eq!(mounts[1].source, "/dev/sdc1");
        assert_eq!(mounts[1].fs_type, "fuse.exfat-fuse");
    }

    #[test]
    fn discovers_mounted_external_partition_using_its_filesystem_label() {
        let disk = BlockNode {
            name: "sdb".into(),
            device: "/dev/sdb".into(),
            parent: None,
            slaves: Vec::new(),
            major_minor: "8:16".into(),
            size: 2_000_000,
            state: "running".into(),
            info: UdevInfo {
                model: "USB Disk".into(),
                transport: "usb".into(),
                ..UdevInfo::default()
            },
        };
        let partition = BlockNode {
            name: "sdb1".into(),
            device: "/dev/sdb1".into(),
            parent: Some("sdb".into()),
            slaves: Vec::new(),
            major_minor: "8:17".into(),
            size: 1_000_000,
            state: String::new(),
            info: UdevInfo {
                fs_type: "ext4".into(),
                label: "TEST_VOLUME".into(),
                uuid: "test-filesystem-id".into(),
                ..UdevInfo::default()
            },
        };
        let mount_dir = std::env::temp_dir().join(format!(
            "watchers-diskusage-mount-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir_all(&mount_dir).unwrap();
        let mount_point = mount_dir.to_string_lossy().into_owned();
        let mount = Mount {
            fs_root: "/".into(),
            mount_point: mount_point.clone(),
            major_minor: "8:17".into(),
            fs_type: "ext4".into(),
            source: "/dev/sdb1".into(),
        };
        let snapshot = build_snapshot(
            &[mount],
            &HashMap::new(),
            &[disk, partition],
            &[],
            &HashSet::new(),
        );
        let row = snapshot
            .disks
            .iter()
            .find(|row| row.device == "/dev/sdb1")
            .unwrap();
        assert!(row.mounted);
        assert!(row.external);
        assert!(row.auto_external);
        assert_eq!(row.name, "TEST_VOLUME (Ext)");
        assert_eq!(row.mounts, vec![mount_point]);
        assert_eq!(row.fstype, "ext4");
        assert_eq!(row.id, "uuid:test-filesystem-id");
        assert!(!row.failed);
        assert!(snapshot.tbw_devices.is_empty());
        assert_eq!(snapshot.external_smart_devices, vec!["sdb"]);
        let _ = std::fs::remove_dir_all(&mount_dir);
    }

    #[test]
    fn drops_unmounted_external_row_when_udisks2_block_object_disappeared() {
        let disk = BlockNode {
            name: "sdb".into(),
            device: "/dev/sdb".into(),
            parent: None,
            slaves: Vec::new(),
            major_minor: "8:16".into(),
            size: 2_000_000,
            state: "running".into(),
            info: UdevInfo {
                model: "USB Disk".into(),
                transport: "usb".into(),
                ..UdevInfo::default()
            },
        };
        let partition = BlockNode {
            name: "sdb1".into(),
            device: "/dev/sdb1".into(),
            parent: Some("sdb".into()),
            slaves: Vec::new(),
            major_minor: "8:17".into(),
            size: 1_000_000,
            state: String::new(),
            info: UdevInfo {
                fs_type: "ext4".into(),
                label: "REMOVABLE".into(),
                partuuid: "removable-partition".into(),
                ..UdevInfo::default()
            },
        };
        let mut snapshot = build_snapshot(
            &[],
            &HashMap::new(),
            &[disk, partition.clone()],
            &[],
            &HashSet::new(),
        );
        assert!(snapshot.disks.iter().any(|row| row.device == "/dev/sdb1"));

        // Present in UDisks2: an unmounted removable disk stays mountable.
        let connected = HashSet::from(["sdb".to_string(), partition.name.clone()]);
        retain_present_block_rows(&mut snapshot, &connected);
        assert!(snapshot.disks.iter().any(|row| row.device == "/dev/sdb1"));
        assert_eq!(snapshot.external_smart_devices, vec!["sdb"]);

        // Its UDisks2 object is gone after unplugging: the stale row must not
        // leave an unmounted card with a Mount button that cannot work.
        retain_present_block_rows(&mut snapshot, &HashSet::from(["sda".to_string()]));
        assert!(snapshot.disks.is_empty());
        assert!(snapshot.external_smart_devices.is_empty());
        assert!(snapshot.issues.iter().all(|issue| issue.id.is_none()));
    }

    #[test]
    fn extracts_only_udisks2_block_device_object_names() {
        let names = block_device_names_from_paths(
            [
                "/org/freedesktop/UDisks2/block_devices/sdb1",
                "/org/freedesktop/UDisks2/block_devices/nvme0n1p2",
                "/org/freedesktop/UDisks2/drives/USB_Disk_123",
                "/org/freedesktop/UDisks2/block_devices/",
                "/org/freedesktop/UDisks2/block_devices/nested/path",
            ]
            .into_iter(),
        );
        assert_eq!(
            names,
            HashSet::from(["sdb1".to_string(), "nvme0n1p2".to_string()])
        );
    }

    #[test]
    fn detects_mounts_for_block_devices_missing_from_cached_nodes() {
        let internal = BlockNode {
            name: "sda".into(),
            device: "/dev/sda".into(),
            parent: None,
            slaves: Vec::new(),
            major_minor: "8:0".into(),
            size: 4_000_000,
            state: "running".into(),
            info: UdevInfo::default(),
        };
        let external = BlockNode {
            name: "sdb1".into(),
            device: "/dev/sdb1".into(),
            parent: Some("sdb".into()),
            slaves: Vec::new(),
            major_minor: "8:17".into(),
            size: 1_000_000,
            state: String::new(),
            info: UdevInfo {
                fs_type: "ext4".into(),
                label: "TEST_VOLUME".into(),
                ..UdevInfo::default()
            },
        };
        let external_mount = Mount {
            fs_root: "/".into(),
            mount_point: "/run/media/sample-user/TEST_VOLUME".into(),
            major_minor: "8:17".into(),
            fs_type: "ext4".into(),
            source: "/dev/sdb1".into(),
        };
        assert!(unknown_block_mounts(
            std::slice::from_ref(&external_mount),
            std::slice::from_ref(&internal)
        ));
        assert!(!unknown_block_mounts(
            std::slice::from_ref(&external_mount),
            &[internal.clone(), external.clone()]
        ));

        // Matching by source is enough when the kernel reports an anonymous device.
        let by_source = Mount {
            major_minor: "0:99".into(),
            ..external_mount.clone()
        };
        let named_node = BlockNode {
            name: "sdb1".into(),
            ..external.clone()
        };
        assert!(!unknown_block_mounts(&[by_source], &[named_node]));

        // Network mounts are not block devices and must not trigger block rescans.
        let network = Mount {
            fs_root: "/".into(),
            mount_point: "/mnt/share".into(),
            major_minor: "0:50".into(),
            fs_type: "nfs4".into(),
            source: "server:/export".into(),
        };
        assert!(!unknown_block_mounts(&[network], &[internal]));
    }
}
