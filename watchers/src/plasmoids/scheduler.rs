//! Bounded collector workers and request routing for the plasmoid data service.

use super::config::MonitorConfig;
use super::devices::DeviceState;
use super::diskusage::{self, DiskCollector, Snapshot as DiskSnapshot};
use super::export::{Publisher, Status};
use super::ipc::{self, Action, ActionReceiver, CompletionSender};
use super::monitor::ServiceMonitor;
use super::pss::{self, Command as PssCommand};
use super::smart::{SmartCache, SmartData};
use serde_json::Value;
use std::collections::{BTreeMap, HashSet};
use std::fs;
use std::os::unix::fs::MetadataExt;
use std::path::Path;
use std::sync::mpsc::{self, Receiver, RecvTimeoutError, SyncSender, TrySendError};
use std::sync::{Arc, RwLock};
use std::thread;
use std::time::{Duration, Instant};
use zbus::blocking::Connection;

const CAPACITY_REFRESH: Duration = Duration::from_secs(15);
const HEARTBEAT_INTERVAL: Duration = Duration::from_secs(30);

#[derive(Clone, Default)]
struct SharedData {
    disks: DiskSnapshot,
    smart: SmartData,
}

enum DiskRequest {
    Refresh(String),
    TopologyChanged,
}

enum SmartRequest {
    Refresh(String, bool),
    SyncExcluded,
}

enum DeviceRequest {
    Refresh(String),
}

struct MountRequest {
    id: String,
    device: String,
    mount: bool,
}

pub fn spawn(
    publisher: Publisher,
    config: MonitorConfig,
    requests: ActionReceiver,
    completions: CompletionSender,
    connection: Connection,
) {
    let shared = Arc::new(RwLock::new(SharedData::default()));
    let (disk_tx, disk_rx) = mpsc::sync_channel(16);
    let (smart_tx, smart_rx) = mpsc::sync_channel(8);
    let (device_tx, device_rx) = mpsc::sync_channel(8);
    let (pss_tx, pss_rx) = mpsc::sync_channel(32);
    let (mount_tx, mount_rx) = mpsc::sync_channel(8);

    start_disk_worker(
        publisher.clone(),
        shared.clone(),
        disk_tx.clone(),
        disk_rx,
        smart_tx.clone(),
        completions.clone(),
    );
    start_smart_worker(
        publisher.clone(),
        shared.clone(),
        config.clone(),
        smart_rx,
        device_tx.clone(),
        completions.clone(),
    );
    start_device_worker(
        publisher.clone(),
        shared.clone(),
        config.clone(),
        device_rx,
        completions.clone(),
    );
    start_service_worker(publisher.clone(), config.clone());
    start_pss_worker(publisher.clone(), pss_rx, completions.clone());
    start_mount_workers(mount_rx, completions);

    let mut heartbeat_at = Instant::now() + HEARTBEAT_INTERVAL;
    loop {
        let timeout = heartbeat_at.saturating_duration_since(Instant::now());
        match requests.recv_timeout(timeout) {
            Ok(action) => route_action(
                action,
                &connection,
                &disk_tx,
                &smart_tx,
                &device_tx,
                &pss_tx,
                &mount_tx,
            ),
            Err(RecvTimeoutError::Disconnected) => return,
            Err(RecvTimeoutError::Timeout) => {}
        }

        if Instant::now() >= heartbeat_at {
            let data = serde_json::json!({"pid": std::process::id()});
            if let Err(error) = publisher.heartbeat(data) {
                eprintln!("watchers plasmoids: heartbeat publication failed: {error}");
            }
            crate::trim_process_heap();
            heartbeat_at = Instant::now() + HEARTBEAT_INTERVAL;
        }
    }
}

fn route_action(
    action: Action,
    connection: &Connection,
    disk: &SyncSender<DiskRequest>,
    smart: &SyncSender<SmartRequest>,
    devices: &SyncSender<DeviceRequest>,
    pss: &SyncSender<PssCommand>,
    mount: &SyncSender<MountRequest>,
) {
    match action {
        Action::Completed {
            request_id,
            success,
            error,
        } => ipc::emit_completion(connection, &request_id, success, &error),
        Action::RefreshDiskUsage(id) => {
            enqueue(connection, disk, DiskRequest::Refresh(id.clone()), Some(&id))
        }
        Action::RefreshSmart(id) => {
            enqueue(connection, smart, SmartRequest::Refresh(id.clone(), true), Some(&id))
        }
        Action::RefreshDevices(id) => {
            enqueue(connection, devices, DeviceRequest::Refresh(id.clone()), Some(&id))
        }
        Action::RequestPssSnapshot(id) => enqueue(
            connection,
            pss,
            PssCommand::Snapshot {
                request_id: id.clone(),
            },
            Some(&id),
        ),
        Action::SubscribePss {
            request_id,
            consumer_id,
        } => enqueue(
            connection,
            pss,
            PssCommand::Subscribe {
                consumer: consumer_id,
                request_id: request_id.clone(),
            },
            Some(&request_id),
        ),
        Action::RenewPss { consumer_id } => enqueue(
            connection,
            pss,
            PssCommand::Renew {
                consumer: consumer_id,
            },
            None,
        ),
        Action::UnsubscribePss { consumer_id } => enqueue(
            connection,
            pss,
            PssCommand::Unsubscribe {
                consumer: consumer_id,
            },
            None,
        ),
        Action::MountDevice { request_id, device } => enqueue(
            connection,
            mount,
            MountRequest {
                id: request_id.clone(),
                device,
                mount: true,
            },
            Some(&request_id),
        ),
        Action::UnmountDevice { request_id, device } => enqueue(
            connection,
            mount,
            MountRequest {
                id: request_id.clone(),
                device,
                mount: false,
            },
            Some(&request_id),
        ),
    }
}

fn enqueue<T>(
    connection: &Connection,
    sender: &SyncSender<T>,
    value: T,
    request_id: Option<&str>,
) {
    if let Err(error) = sender.try_send(value) {
        let label = match error {
            TrySendError::Full(_) => "collector queue is full",
            TrySendError::Disconnected(_) => "collector is unavailable",
        };
        eprintln!("watchers plasmoids: could not queue request: {label}");
        if let Some(request_id) = request_id {
            ipc::emit_completion(connection, request_id, false, label);
        }
    }
}

fn start_disk_worker(
    publisher: Publisher,
    shared: Arc<RwLock<SharedData>>,
    event_sender: SyncSender<DiskRequest>,
    requests: Receiver<DiskRequest>,
    smart_sender: SyncSender<SmartRequest>,
    completions: CompletionSender,
) {
    spawn_worker("plasmoids-diskusage", move || {
        let mut last_start_error = String::new();
        let mut collector = loop {
            match DiskCollector::new() {
                Ok(collector) => break collector,
                Err(error) => {
                    if error != last_start_error {
                        eprintln!("watchers disk usage: {error}");
                        let _ = publisher.fail("diskusage", &error);
                        last_start_error = error;
                    }
                    thread::sleep(Duration::from_secs(2));
                }
            }
        };
        let (topology_sender, topology_receiver) = mpsc::sync_channel(1);
        spawn_worker("plasmoids-block-events", move || {
            diskusage::watch_topology(topology_sender)
        });
        let event_sender_for_bridge = event_sender.clone();
        spawn_worker("plasmoids-block-event-bridge", move || {
            while topology_receiver.recv().is_ok() {
                if event_sender_for_bridge
                    .try_send(DiskRequest::TopologyChanged)
                    .is_err()
                {
                    // The disk worker's queue is bounded; a pending refresh will discover the
                    // latest topology shortly even if this particular notification was coalesced.
                }
            }
        });
        let mut next = Instant::now();
        let mut first_run = true;
        let mut last_external_ids: HashSet<String> = HashSet::new();
        let mut last_external_smart: Vec<String> = Vec::new();
        let mut last_device_knames: BTreeMap<String, Vec<String>> = BTreeMap::new();
        loop {
            let timeout = next.saturating_duration_since(Instant::now());
            let request = match requests.recv_timeout(timeout) {
                Ok(request) => Some(request),
                Err(RecvTimeoutError::Timeout) => None,
                Err(RecvTimeoutError::Disconnected) => return,
            };
            let (mut request_ids, mut topology_changed) = match request {
                Some(DiskRequest::Refresh(id)) => (vec![id], false),
                Some(DiskRequest::TopologyChanged) => (Vec::new(), true),
                None => (Vec::new(), false),
            };
            while let Ok(request) = requests.try_recv() {
                match request {
                    DiskRequest::Refresh(id) => request_ids.push(id),
                    DiskRequest::TopologyChanged => topology_changed = true,
                }
            }
            let external_ids = super::config::external_disk_ids();
            match collector.collect(topology_changed, &external_ids) {
                Ok(snapshot) => {
                    let smart = match shared.write() {
                        Ok(mut state) => {
                            state.disks = snapshot.clone();
                            state.smart.clone()
                        }
                        Err(error) => {
                            eprintln!("watchers disk usage: shared state unavailable: {error}");
                            SmartData::default()
                        }
                    };
                    publish_disk(&publisher, &snapshot, &smart);
                    let knames = snapshot.device_knames();
                    if first_run
                        || topology_changed
                        || external_ids != last_external_ids
                        || snapshot.external_smart_devices != last_external_smart
                        || knames != last_device_knames
                    {
                        first_run = false;
                        last_external_ids = external_ids;
                        last_external_smart = snapshot.external_smart_devices.clone();
                        last_device_knames = knames;
                        let _ = smart_sender.try_send(SmartRequest::SyncExcluded);
                    }
                    for id in request_ids {
                        ipc::send_completion(&completions, id, true, String::new());
                    }
                }
                Err(error) => {
                    if let Err(publish_error) = publisher.fail("diskusage", &error) {
                        eprintln!("watchers disk usage: {error}; export failed: {publish_error}");
                    }
                    for id in request_ids {
                        ipc::send_completion(&completions, id, false, error.clone());
                    }
                }
            }
            next = Instant::now() + CAPACITY_REFRESH;
        }
    });
}

fn start_smart_worker(
    publisher: Publisher,
    shared: Arc<RwLock<SharedData>>,
    config: MonitorConfig,
    requests: Receiver<SmartRequest>,
    device_sender: SyncSender<DeviceRequest>,
    completions: CompletionSender,
) {
    spawn_worker("plasmoids-smart", move || {
        let mut cache = SmartCache::default();
        if let Ok(Some(envelope)) = publisher.read("smart") {
            if let Ok(restored) = serde_json::from_value(envelope.data) {
                cache.restore(restored);
            }
        }
        let health_interval = Duration::from_secs(
            (config.thresholds.disk_health_interval_hours.max(0.0) * 3600.0) as u64,
        );
        let mut next = Instant::now();
        let mut force = false;
        let mut sync_only = false;
        let mut pending = Vec::new();
        loop {
            let timeout = next.saturating_duration_since(Instant::now());
            match requests.recv_timeout(timeout) {
                Ok(SmartRequest::Refresh(id, forced)) => {
                    pending.push(id);
                    force |= forced;
                }
                Ok(SmartRequest::SyncExcluded) => {
                    sync_only = true;
                }
                Err(RecvTimeoutError::Timeout) => {}
                Err(RecvTimeoutError::Disconnected) => return,
            }
            while let Ok(request) = requests.try_recv() {
                match request {
                    SmartRequest::Refresh(id, forced) => {
                        pending.push(id);
                        force |= forced;
                    }
                    SmartRequest::SyncExcluded => {
                        sync_only = true;
                    }
                }
            }
            let due = Instant::now() >= next || force;
            if !due && !sync_only {
                continue;
            }
            sync_only = false;

            let configured_external_ids = super::config::external_disk_ids();
            let (mut tbw_devices, mut health_devices, external_smart_devices, device_knames) = shared
                .read()
                .map(|state| {
                    (
                        state.disks.tbw_devices.clone(),
                        state.disks.health_devices.clone(),
                        state.disks.external_smart_devices.clone(),
                        state.disks.device_knames(),
                    )
                })
                .unwrap_or_default();

            let mut immediate_external: HashSet<String> = external_smart_devices.iter().cloned().collect();
            for id in &configured_external_ids {
                if let Some(names) = device_knames.get(id) {
                    immediate_external.extend(names.iter().cloned());
                }
            }
            tbw_devices.retain(|name| !immediate_external.contains(name));
            health_devices.retain(|name| !immediate_external.contains(name));

            let knames_changed = cache.record_device_knames(&device_knames);
            let excluded_knames = cache.excluded_knames(
                &external_smart_devices,
                &configured_external_ids,
                &health_devices,
                &device_knames,
            );
            let pruned = cache.prune_excluded(&excluded_knames, &tbw_devices);

            let mut refreshed = false;
            if due {
                if tbw_devices.is_empty() && health_devices.is_empty() {
                    if force {
                        force = false;
                        let success = !external_smart_devices.is_empty()
                            && cache.data().health_error.is_none();
                        let error = if external_smart_devices.is_empty() {
                            "no block devices are available".into()
                        } else {
                            cache.data().health_error.clone().unwrap_or_default()
                        };
                        for id in pending.drain(..) {
                            ipc::send_completion(&completions, id, success, error.clone());
                        }
                    }
                    next = Instant::now() + Duration::from_secs(15);
                } else {
                    cache.refresh_if_due(&tbw_devices, &health_devices, force, health_interval);
                    force = false;
                    refreshed = true;
                    next = Instant::now() + Duration::from_secs(600);
                }
            }

            if !pruned && !knames_changed && !refreshed {
                continue;
            }

            let data = cache.data().clone();
            match shared.write() {
                Ok(mut state) => {
                    state.smart = data.clone();
                    let disks = state.disks.clone();
                    drop(state);
                    publish_disk(&publisher, &disks, &data);
                }
                Err(error) => {
                    eprintln!("watchers SMART: shared state unavailable: {error}");
                }
            }
            let (status, error) = if let Some(error) = &data.health_error {
                (Status::Degraded, Some(error.clone()))
            } else {
                (Status::Ok, None)
            };
            if let Err(error) = publisher.publish(
                "smart",
                status,
                error,
                serde_json::to_value(&data).unwrap_or(Value::Null),
            ) {
                eprintln!("watchers SMART: could not publish SMART state: {error}");
            }
            let _ = device_sender.try_send(DeviceRequest::Refresh(String::new()));
            for id in pending.drain(..) {
                let success = data.health_error.is_none();
                let error = data.health_error.clone().unwrap_or_default();
                ipc::send_completion(&completions, id, success, error);
            }
        }
    });
}

fn start_device_worker(
    publisher: Publisher,
    shared: Arc<RwLock<SharedData>>,
    config: MonitorConfig,
    requests: Receiver<DeviceRequest>,
    completions: CompletionSender,
) {
    spawn_worker("plasmoids-devices", move || {
        let mut state = DeviceState::default();
        let mut restored_legacy = false;
        if let Ok(Some(envelope)) = publisher.read("devices-alerts") {
            state.restore(&envelope.data);
            restored_legacy = envelope.data.get("last_mouse_notifications").is_some();
        }
        if !restored_legacy {
            if let Some(data) = read_legacy_bottleneck_status() {
                state.restore(&data);
            }
        }
        let mut next = Instant::now();
        loop {
            let timeout = next.saturating_duration_since(Instant::now());
            let mut request_ids = match requests.recv_timeout(timeout) {
                Ok(DeviceRequest::Refresh(id)) => vec![id],
                Err(RecvTimeoutError::Timeout) => Vec::new(),
                Err(RecvTimeoutError::Disconnected) => return,
            };
            while let Ok(DeviceRequest::Refresh(id)) = requests.try_recv() {
                request_ids.push(id);
            }
            let snapshot = shared.read().map(|data| data.clone()).unwrap_or_default();
            match state.collect(&snapshot.disks, &config.thresholds, &snapshot.smart) {
                Ok(data) => {
                    let status = if snapshot.smart.health_error.is_some() {
                        Status::Degraded
                    } else {
                        Status::Ok
                    };
                    let error = snapshot.smart.health_error.clone();
                    if let Err(error) = publisher.publish("devices-alerts", status, error, data) {
                        eprintln!("watchers devices: could not publish monitor data: {error}");
                    }
                    for id in request_ids {
                        if !id.is_empty() {
                            ipc::send_completion(&completions, id, true, String::new());
                        }
                    }
                }
                Err(error) => {
                    let _ = publisher.fail("devices-alerts", &error);
                    for id in request_ids {
                        if !id.is_empty() {
                            ipc::send_completion(&completions, id, false, error.clone());
                        }
                    }
                }
            }
            next = Instant::now() + Duration::from_secs(config.interval_secs);
        }
    });
}

fn start_service_worker(publisher: Publisher, config: MonitorConfig) {
    let publisher_for_monitor = publisher.clone();
    spawn_worker("plasmoids-service-monitor", move || {
        let mut monitor = ServiceMonitor::new();
        let mut last_error = String::new();
        loop {
            let now = now_seconds();
            let uptime = std::fs::read_to_string("/proc/uptime")
                .ok()
                .and_then(|value| value.split_whitespace().next()?.parse::<f64>().ok())
                .unwrap_or_default() as u64;
            match monitor.collect(&config, now, uptime) {
                Ok(_) => last_error.clear(),
                Err(error) => {
                    if error != last_error {
                        eprintln!("watchers service monitor: {error}");
                        let _ = publisher_for_monitor.fail("mytoolbox", &error);
                        last_error = error;
                    }
                }
            }
            thread::sleep(Duration::from_secs(config.interval_secs.max(30)));
        }
    });
    let publisher_for_adapter = publisher.clone();
    spawn_worker("plasmoids-mytoolbox", move || {
        super::mytoolbox::run(publisher_for_adapter)
    });
}

fn start_pss_worker(
    publisher: Publisher,
    requests: Receiver<PssCommand>,
    completions: CompletionSender,
) {
    spawn_worker("plasmoids-pss", move || {
        pss::run(publisher, requests, completions)
    });
}

fn start_mount_workers(requests: Receiver<MountRequest>, completions: CompletionSender) {
    let requests = Arc::new(std::sync::Mutex::new(requests));
    for index in 0..2 {
        let requests = requests.clone();
        let completions = completions.clone();
        spawn_worker(&format!("plasmoids-mount-{index}"), move || loop {
            let request = match requests.lock() {
                Ok(receiver) => receiver.recv(),
                Err(_) => return,
            };
            let Ok(request) = request else {
                return;
            };
            let result = ipc::mount_or_unmount(&request.device, request.mount);
            let (success, error) = match result {
                Ok(()) => (true, String::new()),
                Err(error) => (false, error),
            };
            ipc::send_completion(&completions, request.id, success, error);
        });
    }
}

fn publish_disk(publisher: &Publisher, snapshot: &DiskSnapshot, smart: &SmartData) {
    let mut snapshot = snapshot.clone();
    for disk in &mut snapshot.disks {
        disk.tbw = disk
            .smart_knames
            .iter()
            .filter_map(|name| smart.tbw.get(name))
            .cloned()
            .collect::<Vec<_>>()
            .join(", ");
        disk.smart_error = disk
            .smart_knames
            .iter()
            .filter_map(|name| smart.smart_errors.get(name))
            .cloned()
            .collect::<Vec<_>>()
            .join("; ");
    }
    let mut data = snapshot.to_value();
    if let Value::Object(object) = &mut data {
        object.insert(
            "smart_error".into(),
            serde_json::to_value(&smart.health_error).unwrap_or(Value::Null),
        );
        object.insert(
            "last_disk_health_check".into(),
            serde_json::to_value(smart.last_health_check_ms).unwrap_or(Value::Null),
        );
    }
    let status = if smart.health_error.is_some() {
        Status::Degraded
    } else {
        Status::Ok
    };
    if let Err(error) = publisher.publish("diskusage", status, smart.health_error.clone(), data) {
        eprintln!("watchers disk usage: could not publish data: {error}");
    }
}

fn spawn_worker(name: &str, run: impl FnOnce() + Send + 'static) {
    if let Err(error) = thread::Builder::new().name(name.to_string()).spawn(run) {
        eprintln!("watchers: could not start {name} worker: {error}");
    }
}

fn now_seconds() -> u64 {
    rust_common::time::now_epoch_secs().max(0) as u64
}

fn read_legacy_bottleneck_status() -> Option<Value> {
    let path = Path::new("/tmp/bottleneck-status.json");
    let metadata = fs::symlink_metadata(path).ok()?;
    if metadata.file_type().is_symlink()
        || !metadata.is_file()
        || metadata.uid() != unsafe { libc::getuid() }
    {
        return None;
    }
    serde_json::from_slice(&fs::read(path).ok()?).ok()
}
