//! Best-effort fanotify-based live overlay for search roots.
//!
//! `fanotify(7)` with `FAN_MARK_FILESYSTEM` + `FAN_REPORT_DFID_NAME` lets a single mark
//! cover an entire mounted filesystem and reports the containing directory (as a file
//! handle) plus the changed entry's name for create/delete/rename events. Both ext4 and
//! btrfs implement the NFS export operations required to encode/decode these handles, so
//! this works on the filesystems this app cares about most.
//!
//! This requires `CAP_SYS_ADMIN` (to mark a filesystem) and `CAP_DAC_READ_SEARCH` (to
//! resolve a handle back to a path via `open_by_handle_at`). Most desktop processes have
//! neither, so every entry point here degrades to a no-op overlay instead of failing: the
//! app works exactly as before, it just won't get the instant-visibility benefit unless the
//! binary is granted those capabilities (e.g. `sudo setcap cap_sys_admin,cap_dac_read_search+ep`).
//!
//! The overlay records the latest known state for each path. The refresh can
//! then hide stale arena rows promptly and a later observation of a restored
//! path can clear its tombstone.

use std::collections::VecDeque;
use std::ffi::CString;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd, RawFd};
use std::os::unix::ffi::OsStringExt;
use std::sync::{Arc, RwLock};

use ahash::{AHashMap, AHashSet};
use tracing::{debug, warn};

/// Most recent changed paths the overlay keeps.
///
/// The overlay bridges the gap between a sweep's commit and the next arena
/// rebuild; past this count it drops the oldest paths first. `hdd_index`'s
/// reload threshold is derived from it, so an entry is never evicted before the
/// arena can answer for it.
pub(crate) const OVERLAY_CAP: usize = 20_000;
const READ_BUF_LEN: usize = 64 * 1024;

const METADATA_HDR_LEN: usize = std::mem::size_of::<libc::fanotify_event_metadata>();
const INFO_HDR_LEN: usize = std::mem::size_of::<libc::fanotify_event_info_header>();
const FID_FIXED_LEN: usize = std::mem::size_of::<libc::fanotify_event_info_fid>();
const FILE_HANDLE_FIXED_LEN: usize = std::mem::size_of::<libc::file_handle>();

#[derive(Default)]
struct OverlayState {
    sequence: u64,
    order: VecDeque<String>,
    set: AHashSet<String>,
    removed_order: VecDeque<String>,
    removed: AHashSet<String>,
    removed_sequence: AHashMap<String, u64>,
}

fn is_same_or_descendant(path: &str, ancestor: &str) -> bool {
    path == ancestor
        || if ancestor == "/" {
            path.starts_with('/')
        } else {
            path.strip_prefix(ancestor)
                .is_some_and(|rest| rest.starts_with('/'))
        }
}

fn has_removed_ancestor(path: &str, removed: &AHashSet<String>) -> bool {
    let mut current = path;
    loop {
        if removed.contains(current) {
            return true;
        }
        if current == "/" {
            return false;
        }
        let Some(index) = current.rfind('/') else {
            return false;
        };
        current = if index == 0 { "/" } else { &current[..index] };
    }
}

fn remove_queued_path(queue: &mut VecDeque<String>, path: &str) {
    queue.retain(|queued| queued != path);
}

/// Handle to the live-overlay path set; cheap to clone, safe to use even when the
/// underlying watcher failed to start (it just stays permanently empty).
#[derive(Clone, Default)]
pub struct LiveOverlay {
    state: Arc<RwLock<OverlayState>>,
}

impl LiveOverlay {
    pub fn recent_paths(&self) -> Vec<String> {
        let guard = self.state.read().unwrap_or_else(|p| p.into_inner());
        guard
            .order
            .iter()
            .filter(|path| guard.set.contains(*path) && !has_removed_ancestor(path, &guard.removed))
            .cloned()
            .collect()
    }

    pub fn removed_paths(&self) -> Vec<String> {
        let guard = self.state.read().unwrap_or_else(|p| p.into_inner());
        guard
            .removed_order
            .iter()
            .filter(|path| guard.removed.contains(*path))
            .cloned()
            .collect()
    }

    /// Records a path that exists now (created, moved in, or written).
    pub fn record(&self, path: String) {
        let mut guard = self.state.write().unwrap_or_else(|p| p.into_inner());
        guard.sequence = guard.sequence.wrapping_add(1);
        let mut current = path.as_str();
        loop {
            if guard.removed.remove(current) {
                guard.removed_sequence.remove(current);
                remove_queued_path(&mut guard.removed_order, current);
            }
            if current == "/" {
                break;
            }
            let Some(index) = current.rfind('/') else {
                break;
            };
            current = if index == 0 { "/" } else { &current[..index] };
        }

        // A restored directory makes prior descendant tombstones obsolete.
        if crate::path_identity::decode_path(&path).is_dir() {
            let descendants: Vec<String> = guard
                .removed
                .iter()
                .filter(|removed| is_same_or_descendant(removed, &path))
                .cloned()
                .collect();
            for removed in descendants {
                guard.removed.remove(&removed);
                guard.removed_sequence.remove(&removed);
                remove_queued_path(&mut guard.removed_order, &removed);
            }
        }
        if guard.set.insert(path.clone()) {
            guard.order.push_back(path);
            if guard.order.len() > OVERLAY_CAP {
                if let Some(evicted) = guard.order.pop_front() {
                    guard.set.remove(&evicted);
                }
            }
        }
    }

    /// Records a path that no longer exists, so arena rows for it are dropped
    /// instead of showing a ghost until the next full crawl.
    pub fn record_removed(&self, path: String) {
        let mut guard = self.state.write().unwrap_or_else(|p| p.into_inner());
        guard.sequence = guard.sequence.wrapping_add(1);
        let sequence = guard.sequence;
        guard.set.remove(&path);
        remove_queued_path(&mut guard.order, &path);
        guard.removed_sequence.insert(path.clone(), sequence);
        if guard.removed.insert(path.clone()) {
            guard.removed_order.push_back(path);
            if guard.removed_order.len() > OVERLAY_CAP {
                if let Some(evicted) = guard.removed_order.pop_front() {
                    guard.removed.remove(&evicted);
                    guard.removed_sequence.remove(&evicted);
                }
            }
        }
    }

    /// Sequence before loading a database snapshot. Reconciliation can clear
    /// old tombstones without erasing a newer delete that arrives during load.
    pub fn snapshot_sequence(&self) -> u64 {
        self.state
            .read()
            .unwrap_or_else(|p| p.into_inner())
            .sequence
    }

    /// Clear tombstones for paths that now exist and were already removed when
    /// the snapshot began. Filesystem checks run outside the lock; the sequence
    /// check prevents a newer removal from being undone when the lock is taken.
    pub fn reconcile_existing_paths(&self, through_sequence: u64) {
        let candidates: Vec<String> = {
            let guard = self.state.read().unwrap_or_else(|p| p.into_inner());
            guard
                .removed_order
                .iter()
                .filter(|path| {
                    guard
                        .removed_sequence
                        .get(*path)
                        .is_some_and(|sequence| *sequence <= through_sequence)
                })
                .cloned()
                .collect()
        };
        let restored: Vec<String> = candidates
            .into_iter()
            .filter(|path| crate::path_identity::decode_path(path).exists())
            .collect();
        if restored.is_empty() {
            return;
        }

        let mut guard = self.state.write().unwrap_or_else(|p| p.into_inner());
        for path in restored {
            if guard
                .removed_sequence
                .get(&path)
                .is_some_and(|sequence| *sequence <= through_sequence)
            {
                guard.removed.remove(&path);
                guard.removed_sequence.remove(&path);
                remove_queued_path(&mut guard.removed_order, &path);
            }
        }
    }
}

/// One decoded top-level fanotify event.
struct RawEvent<'a> {
    mask: u64,
    fd: i32,
    info: &'a [u8],
}

/// Walks a raw fanotify read buffer, yielding one item per event.
fn iter_raw_events(buf: &[u8]) -> impl Iterator<Item = RawEvent<'_>> {
    struct Iter<'a> {
        buf: &'a [u8],
    }
    impl<'a> Iterator for Iter<'a> {
        type Item = RawEvent<'a>;
        fn next(&mut self) -> Option<Self::Item> {
            if self.buf.len() < METADATA_HDR_LEN {
                return None;
            }
            let event_len = u32::from_ne_bytes(self.buf[0..4].try_into().ok()?) as usize;
            let metadata_len = u16::from_ne_bytes(self.buf[6..8].try_into().ok()?) as usize;
            let mask = u64::from_ne_bytes(self.buf[8..16].try_into().ok()?);
            let fd = i32::from_ne_bytes(self.buf[16..20].try_into().ok()?);
            if metadata_len < METADATA_HDR_LEN
                || event_len < metadata_len
                || event_len > self.buf.len()
            {
                // malformed/truncated record: stop parsing this buffer defensively
                return None;
            }
            let info = &self.buf[metadata_len..event_len];
            let (_this, rest) = self.buf.split_at(event_len);
            self.buf = rest;
            Some(RawEvent { mask, fd, info })
        }
    }
    Iter { buf }
}

/// Walks the variable-length info records following an event's fixed metadata header.
fn iter_info_records(info: &[u8]) -> impl Iterator<Item = (u8, &[u8])> {
    struct Iter<'a> {
        buf: &'a [u8],
    }
    impl<'a> Iterator for Iter<'a> {
        type Item = (u8, &'a [u8]);
        fn next(&mut self) -> Option<Self::Item> {
            if self.buf.len() < INFO_HDR_LEN {
                return None;
            }
            let info_type = self.buf[0];
            let len = u16::from_ne_bytes(self.buf[2..4].try_into().ok()?) as usize;
            if len < INFO_HDR_LEN || len > self.buf.len() {
                return None;
            }
            let payload = &self.buf[INFO_HDR_LEN..len];
            let (_this, rest) = self.buf.split_at(len);
            self.buf = rest;
            Some((info_type, payload))
        }
    }
    Iter { buf: info }
}

type DfidNamePayload<'a> = (&'a [u8], i32, &'a [u8], &'a [u8]);

/// From a `FAN_EVENT_INFO_TYPE_DFID_NAME` payload (fsid + file_handle + name), extracts the
/// event's fsid, the opaque handle bytes (to hand to `open_by_handle_at`), and the child name.
fn parse_dfid_name_payload(payload: &[u8]) -> Option<DfidNamePayload<'_>> {
    let fsid_len = FID_FIXED_LEN - INFO_HDR_LEN;
    if payload.len() < fsid_len + FILE_HANDLE_FIXED_LEN {
        return None;
    }
    let fsid = &payload[..fsid_len];
    let rest = &payload[fsid_len..];
    let handle_bytes = u32::from_ne_bytes(rest[0..4].try_into().ok()?) as usize;
    let handle_type = i32::from_ne_bytes(rest[4..8].try_into().ok()?);
    let handle_start = FILE_HANDLE_FIXED_LEN;
    let handle_end = handle_start.checked_add(handle_bytes)?;
    if rest.len() < handle_end {
        return None;
    }
    let handle_data = &rest[handle_start..handle_end];
    let name_bytes = &rest[handle_end..];
    let nul_pos = name_bytes.iter().position(|&b| b == 0)?;
    let name = &name_bytes[..nul_pos];
    Some((fsid, handle_type, handle_data, name))
}

fn fanotify_init_group() -> std::io::Result<OwnedFd> {
    let flags = libc::FAN_CLASS_NOTIF | libc::FAN_REPORT_DFID_NAME | libc::FAN_CLOEXEC;
    let fd = unsafe { libc::fanotify_init(flags, libc::O_RDONLY as u32) };
    if fd < 0 {
        return Err(std::io::Error::last_os_error());
    }
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

fn statfs_fsid_bytes(fd: RawFd) -> std::io::Result<[u8; 8]> {
    let mut st: libc::statfs = unsafe { std::mem::zeroed() };
    if unsafe { libc::fstatfs(fd, &mut st) } != 0 {
        return Err(std::io::Error::last_os_error());
    }
    Ok(unsafe { std::mem::transmute_copy(&st.f_fsid) })
}

/// Opens `root` (used both as the fanotify mark anchor and later as the `open_by_handle_at`
/// mount fd) and adds a filesystem-wide mark for create/delete/rename events on it.
fn mark_filesystem(fan_fd: RawFd, root: &str) -> std::io::Result<(OwnedFd, [u8; 8])> {
    let mask: u64 = libc::FAN_CREATE
        | libc::FAN_DELETE
        | libc::FAN_MOVED_FROM
        | libc::FAN_MOVED_TO
        | libc::FAN_ONDIR;

    let c_path = CString::new(crate::path_identity::decode_bytes(root))
        .map_err(|_| std::io::Error::from(std::io::ErrorKind::InvalidInput))?;

    let anchor_raw = unsafe { libc::open(c_path.as_ptr(), libc::O_PATH | libc::O_CLOEXEC) };
    if anchor_raw < 0 {
        return Err(std::io::Error::last_os_error());
    }
    let anchor_fd = unsafe { OwnedFd::from_raw_fd(anchor_raw) };

    let mark_ret = unsafe {
        libc::syscall(
            libc::SYS_fanotify_mark,
            fan_fd,
            libc::FAN_MARK_ADD | libc::FAN_MARK_FILESYSTEM,
            mask,
            libc::AT_FDCWD,
            c_path.as_ptr(),
        )
    };
    if mark_ret != 0 {
        return Err(std::io::Error::last_os_error());
    }

    let fsid = statfs_fsid_bytes(anchor_fd.as_raw_fd())?;
    Ok((anchor_fd, fsid))
}

/// Resolves a directory file handle to its current absolute path via `open_by_handle_at` +
/// `/proc/self/fd` readlink (the standard way to decode a fanotify FID).
fn resolve_dir_path(mount_fd: RawFd, handle_type: i32, handle_data: &[u8]) -> Option<String> {
    let mut buf = vec![0u8; FILE_HANDLE_FIXED_LEN + handle_data.len()];
    buf[0..4].copy_from_slice(&(handle_data.len() as u32).to_ne_bytes());
    buf[4..8].copy_from_slice(&handle_type.to_ne_bytes());
    buf[FILE_HANDLE_FIXED_LEN..].copy_from_slice(handle_data);

    let dir_raw = unsafe {
        libc::open_by_handle_at(
            mount_fd,
            buf.as_mut_ptr() as *mut libc::file_handle,
            libc::O_PATH | libc::O_CLOEXEC,
        )
    };
    if dir_raw < 0 {
        return None;
    }
    let dir_fd = unsafe { OwnedFd::from_raw_fd(dir_raw) };
    std::fs::read_link(format!("/proc/self/fd/{}", dir_fd.as_raw_fd()))
        .ok()
        .map(|p| crate::path_identity::encode_os_path(&p))
}

fn run_event_loop(fan_fd: OwnedFd, mounts: Vec<([u8; 8], OwnedFd)>, overlay: LiveOverlay) {
    let raw_fan_fd = fan_fd.as_raw_fd();
    let mut buf = vec![0u8; READ_BUF_LEN];
    loop {
        let n = unsafe { libc::read(raw_fan_fd, buf.as_mut_ptr() as *mut libc::c_void, buf.len()) };
        if n < 0 {
            let err = std::io::Error::last_os_error();
            if err.kind() == std::io::ErrorKind::Interrupted {
                continue;
            }
            warn!("fanotify read failed, stopping live overlay: {}", err);
            return;
        }
        if n == 0 {
            return;
        }

        for event in iter_raw_events(&buf[..n as usize]) {
            if event.fd != libc::FAN_NOFD {
                unsafe { libc::close(event.fd) };
            }
            if event.mask & libc::FAN_Q_OVERFLOW != 0 {
                warn!(
                    "fanotify event queue overflowed; live overlay may miss some recent \
                     changes until the next background refresh"
                );
                continue;
            }
            for (info_type, payload) in iter_info_records(event.info) {
                if info_type != libc::FAN_EVENT_INFO_TYPE_DFID_NAME {
                    continue;
                }
                let Some((fsid, handle_type, handle_data, name)) = parse_dfid_name_payload(payload)
                else {
                    continue;
                };
                if name == b"." || name == b".." {
                    continue;
                }
                let Some((_, mount_fd)) = mounts.iter().find(|(f, _)| f == fsid) else {
                    continue;
                };
                let Some(dir_path) =
                    resolve_dir_path(mount_fd.as_raw_fd(), handle_type, handle_data)
                else {
                    continue;
                };
                let mut full_path = crate::path_identity::decode_path(&dir_path);
                full_path.push(std::ffi::OsString::from_vec(name.to_vec()));
                let full_path = crate::path_identity::encode_os_path(&full_path);
                if crate::search::is_excluded_compiled(&full_path) {
                    continue;
                }
                overlay.record(full_path);
            }
        }
    }
}

/// Starts a best-effort live overlay covering `roots`. Always returns a usable handle: if
/// fanotify is unavailable (missing capability, unsupported kernel, ...) the returned overlay
/// simply stays empty forever and callers see no difference from the feature being absent.
pub fn spawn(roots: &[String]) -> LiveOverlay {
    let overlay = LiveOverlay::default();

    let fan_fd = match fanotify_init_group() {
        Ok(fd) => fd,
        Err(e) => {
            debug!(
                "fanotify unavailable ({e}); live file-change overlay disabled (needs \
                 CAP_SYS_ADMIN + CAP_DAC_READ_SEARCH)"
            );
            return overlay;
        }
    };

    let mut seen_devices: AHashSet<u64> = AHashSet::new();
    let mut mounts: Vec<([u8; 8], OwnedFd)> = Vec::new();

    for root in roots {
        let fs_root = crate::path_identity::decode_path(root);
        let Ok(meta) = std::fs::metadata(&fs_root) else {
            continue;
        };
        use std::os::unix::fs::MetadataExt;
        if !seen_devices.insert(meta.dev()) {
            continue;
        }
        match mark_filesystem(fan_fd.as_raw_fd(), root) {
            Ok((anchor_fd, fsid)) => mounts.push((fsid, anchor_fd)),
            Err(e) => debug!("fanotify: could not watch filesystem for {root}: {e}"),
        }
    }

    if mounts.is_empty() {
        debug!("fanotify: no filesystems could be watched; live overlay disabled");
        return overlay;
    }

    let overlay_for_thread = overlay.clone();
    std::thread::Builder::new()
        .name("es-fanotify".into())
        .spawn(move || run_event_loop(fan_fd, mounts, overlay_for_thread))
        .expect("failed to spawn fanotify watcher thread");

    overlay
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn spawn_degrades_gracefully_without_capability() {
        // This sandbox/CI process has no CAP_SYS_ADMIN, so fanotify_init must fail and
        // spawn() must return a harmless, permanently-empty overlay rather than panicking.
        let overlay = spawn(&["/tmp".to_string()]);
        assert!(overlay.recent_paths().is_empty());
    }

    #[test]
    fn live_overlay_records_and_caps_entries() {
        let overlay = LiveOverlay::default();
        overlay.record("/a/one.txt".to_string());
        overlay.record("/a/two.txt".to_string());
        overlay.record("/a/one.txt".to_string()); // duplicate, no growth
        assert_eq!(overlay.recent_paths().len(), 2);
    }

    #[test]
    fn live_overlay_restore_clears_ancestor_tombstones_and_reloads() {
        let tree = tempfile::tempdir().unwrap();
        let directory = tree.path().join("restored");
        let child = directory.join("child.txt");
        std::fs::create_dir_all(&directory).unwrap();
        std::fs::write(&child, "before").unwrap();

        let overlay = LiveOverlay::default();
        let directory_path = directory.to_string_lossy().into_owned();
        let child_path = child.to_string_lossy().into_owned();
        overlay.record(child_path.clone());
        overlay.record_removed(directory_path.clone());
        assert!(overlay.recent_paths().is_empty());
        assert_eq!(overlay.removed_paths(), vec![directory_path.clone()]);

        // A later observation of a descendant proves the directory is back.
        overlay.record(child_path.clone());
        assert_eq!(overlay.removed_paths(), Vec::<String>::new());
        assert!(overlay.recent_paths().contains(&child_path));

        overlay.record_removed(child_path.clone());
        assert_eq!(overlay.removed_paths(), vec![child_path.clone()]);
        let snapshot_sequence = overlay.snapshot_sequence();
        overlay.record_removed(child_path.clone());
        overlay.reconcile_existing_paths(snapshot_sequence);
        assert_eq!(
            overlay.removed_paths(),
            vec![child_path.clone()],
            "a deletion after snapshot start must stay authoritative"
        );

        let before_restore = overlay.snapshot_sequence();
        std::fs::write(&child, "restored").unwrap();
        overlay.reconcile_existing_paths(before_restore);
        assert!(overlay.removed_paths().is_empty());
    }

    #[test]
    fn live_overlay_repeated_path_state_survives_queue_eviction() {
        let overlay = LiveOverlay::default();
        let tree = tempfile::tempdir().unwrap();
        let restored = tree.path().join("reused.txt");
        std::fs::write(&restored, "x").unwrap();
        let restored = restored.to_string_lossy().into_owned();

        overlay.record_removed(restored.clone());
        overlay.record(restored.clone());
        for i in 0..=OVERLAY_CAP {
            overlay.record_removed(format!("/evicted/{i}"));
        }

        assert!(!overlay.removed_paths().contains(&restored));
        assert!(overlay.recent_paths().contains(&restored));
    }

    #[test]
    fn live_overlay_evicts_oldest_past_capacity() {
        let overlay = LiveOverlay::default();
        for i in 0..OVERLAY_CAP + 10 {
            overlay.record(format!("/a/{i}.txt"));
        }
        let paths = overlay.recent_paths();
        assert_eq!(paths.len(), OVERLAY_CAP);
        assert!(!paths.contains(&"/a/0.txt".to_string()));
        assert!(paths.contains(&format!("/a/{}.txt", OVERLAY_CAP + 9)));
    }

    fn build_metadata(mask: u64, info: &[u8]) -> Vec<u8> {
        let event_len = METADATA_HDR_LEN + info.len();
        let mut buf = vec![0u8; event_len];
        buf[0..4].copy_from_slice(&(event_len as u32).to_ne_bytes());
        buf[4] = 0; // vers
        buf[5] = 0; // reserved
        buf[6..8].copy_from_slice(&(METADATA_HDR_LEN as u16).to_ne_bytes());
        buf[8..16].copy_from_slice(&mask.to_ne_bytes());
        buf[16..20].copy_from_slice(&libc::FAN_NOFD.to_ne_bytes());
        buf[20..24].copy_from_slice(&0i32.to_ne_bytes());
        buf[METADATA_HDR_LEN..].copy_from_slice(info);
        buf
    }

    fn build_dfid_name_info(fsid: [u8; 8], handle_type: i32, handle: &[u8], name: &str) -> Vec<u8> {
        let payload_len =
            (FID_FIXED_LEN - INFO_HDR_LEN) + FILE_HANDLE_FIXED_LEN + handle.len() + name.len() + 1;
        let total_len = INFO_HDR_LEN + payload_len;
        let mut buf = vec![0u8; total_len];
        buf[0] = libc::FAN_EVENT_INFO_TYPE_DFID_NAME;
        buf[1] = 0;
        buf[2..4].copy_from_slice(&(total_len as u16).to_ne_bytes());
        let mut off = INFO_HDR_LEN;
        buf[off..off + 8].copy_from_slice(&fsid);
        off += 8;
        buf[off..off + 4].copy_from_slice(&(handle.len() as u32).to_ne_bytes());
        off += 4;
        buf[off..off + 4].copy_from_slice(&handle_type.to_ne_bytes());
        off += 4;
        buf[off..off + handle.len()].copy_from_slice(handle);
        off += handle.len();
        buf[off..off + name.len()].copy_from_slice(name.as_bytes());
        // trailing NUL already zero-initialized
        buf
    }

    #[test]
    fn parses_synthetic_create_event_roundtrip() {
        let fsid = [1u8, 2, 3, 4, 5, 6, 7, 8];
        let handle = [9u8, 9, 9, 9];
        let info = build_dfid_name_info(fsid, 1, &handle, "new_file.txt");
        let raw = build_metadata(libc::FAN_CREATE, &info);

        let events: Vec<_> = iter_raw_events(&raw).collect();
        assert_eq!(events.len(), 1);
        assert_eq!(events[0].mask, libc::FAN_CREATE);
        assert_eq!(events[0].fd, libc::FAN_NOFD);

        let records: Vec<_> = iter_info_records(events[0].info).collect();
        assert_eq!(records.len(), 1);
        assert_eq!(records[0].0, libc::FAN_EVENT_INFO_TYPE_DFID_NAME);

        let (got_fsid, got_type, got_handle, got_name) =
            parse_dfid_name_payload(records[0].1).unwrap();
        assert_eq!(got_fsid, fsid);
        assert_eq!(got_type, 1);
        assert_eq!(got_handle, handle);
        assert_eq!(got_name, b"new_file.txt");
    }

    #[test]
    fn parses_two_events_in_one_buffer() {
        let fsid = [0u8; 8];
        let info_a = build_dfid_name_info(fsid, 1, &[1, 2], "a.txt");
        let info_b = build_dfid_name_info(fsid, 1, &[3, 4], "b.txt");
        let mut raw = build_metadata(libc::FAN_CREATE, &info_a);
        raw.extend(build_metadata(libc::FAN_DELETE, &info_b));

        let events: Vec<_> = iter_raw_events(&raw).collect();
        assert_eq!(events.len(), 2);
        assert_eq!(events[0].mask, libc::FAN_CREATE);
        assert_eq!(events[1].mask, libc::FAN_DELETE);

        let (_, _, _, name_a) =
            parse_dfid_name_payload(iter_info_records(events[0].info).next().unwrap().1).unwrap();
        let (_, _, _, name_b) =
            parse_dfid_name_payload(iter_info_records(events[1].info).next().unwrap().1).unwrap();
        assert_eq!(name_a, b"a.txt");
        assert_eq!(name_b, b"b.txt");
    }

    #[test]
    fn truncated_buffer_yields_no_events() {
        let too_short = vec![0u8; METADATA_HDR_LEN - 1];
        assert_eq!(iter_raw_events(&too_short).count(), 0);
    }

    #[test]
    fn oversized_event_len_is_rejected() {
        let mut raw = build_metadata(libc::FAN_CREATE, &[]);
        // corrupt event_len to claim more bytes than the buffer actually has
        let bogus_len = (raw.len() as u32) + 1000;
        raw[0..4].copy_from_slice(&bogus_len.to_ne_bytes());
        assert_eq!(iter_raw_events(&raw).count(), 0);
    }
}
