//! System metrics and device alerts shared by the devices, bottlenecks and alerts plasmoid.

use crate::plasmoids::config::Thresholds;
use crate::plasmoids::diskusage::Snapshot as DiskSnapshot;
use crate::plasmoids::smart::SmartData;
use serde::Serialize;
use serde_json::{json, Value};
use std::collections::HashMap;
use std::ffi::{c_void, CString};
use std::fs::{self, OpenOptions};
use std::os::fd::AsRawFd;
use std::path::{Path, PathBuf};
use std::sync::OnceLock;
use std::time::{Duration, Instant};
use zbus::blocking::Connection;

const UPOWER_DEST: &str = "org.freedesktop.UPower";
const UPOWER_PATH: &str = "/org/freedesktop/UPower";
const UPOWER_IFACE: &str = "org.freedesktop.UPower";
const UPOWER_DEVICE_IFACE: &str = "org.freedesktop.UPower.Device";
const BTRFS_IOCTL_MAGIC: u32 = 0x94;
const BTRFS_SPACE_INFO_NR: u32 = 20;
const BTRFS_GET_DEV_STATS_NR: u32 = 52;
const BTRFS_METADATA_FLAG: u64 = 1 << 2;
const BTRFS_SPACE_HEADER_SIZE: usize = 16;
const BTRFS_SPACE_RECORD_SIZE: usize = 24;
const BTRFS_MAX_SPACES: usize = 128;
const MOUSE_CHARGE_STARTUP_GRACE: Duration = Duration::from_secs(5 * 60);

#[derive(Clone, Debug)]
struct UPowerDeviceMeta {
    native_path: String,
    model: String,
    device_type: u32,
}

#[derive(Clone, Debug)]
pub struct DeviceState {
    cpu_sample: Option<CpuSample>,
    last_mouse_notifications: HashMap<String, Value>,
    cpu_hwmon_path: Option<PathBuf>,
    btrfs_uuids: HashMap<String, Option<String>>,
    upower_meta: HashMap<String, UPowerDeviceMeta>,
    started_at: Instant,
}

impl Default for DeviceState {
    fn default() -> Self {
        Self {
            cpu_sample: None,
            last_mouse_notifications: HashMap::new(),
            cpu_hwmon_path: None,
            btrfs_uuids: HashMap::new(),
            upower_meta: HashMap::new(),
            started_at: Instant::now(),
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
struct CpuSample {
    total: u64,
    io_wait: u64,
}

#[derive(Clone, Debug, Serialize, PartialEq)]
pub struct Battery {
    pub model: String,
    pub percentage: u32,
    pub is_low: bool,
    #[serde(rename = "type")]
    pub battery_type: String,
}

#[derive(Clone, Debug, Default, PartialEq)]
struct MemoryUsage {
    mem_total: u64,
    mem_available: u64,
    swap_total: u64,
    swap_free: u64,
}

impl DeviceState {
    pub fn restore(&mut self, data: &Value) {
        if let Some(notifications) = data
            .get("last_mouse_notifications")
            .and_then(Value::as_object)
        {
            self.last_mouse_notifications = notifications
                .iter()
                .map(|(key, value)| (key.clone(), value.clone()))
                .collect();
        }
    }

    pub fn collect(
        &mut self,
        disks: &DiskSnapshot,
        thresholds: &Thresholds,
        smart: &SmartData,
    ) -> Result<Value, String> {
        let mut alerts = Vec::new();
        if let Some(temp) = self.cached_cpu_temperature_c() {
            if temp > thresholds.cpu_temp_c {
                alerts.push(format!("🔥 CPU: {temp:.1}°C"));
            }
        }
        if let Some((temp, load)) = gpu_stats() {
            if temp > thresholds.gpu_temp_c {
                alerts.push(format!("📟 GPU Temp: {}°C", temp as u32));
            }
            if load > thresholds.gpu_load_pct {
                alerts.push(format!("📈 GPU Load: {}%", load as u32));
            }
        }
        if let Some(io_wait) = self.io_wait_percent(Path::new("/proc/stat")) {
            if io_wait > thresholds.io_wait_pct {
                alerts.push(format!("⏳ IO Wait: {io_wait:.1}%"));
            }
        }

        let memory = memory_usage(Path::new("/proc/meminfo"))
            .ok_or_else(|| "could not read memory statistics from /proc/meminfo".to_string())?;
        let ram_pct = percent(
            memory.mem_total.saturating_sub(memory.mem_available),
            memory.mem_total,
        );
        if ram_pct > thresholds.ram_usage_pct {
            alerts.push(format!("🧠 RAM Full: {}%", ram_pct as u32));
        }
        let swap_used = memory.swap_total.saturating_sub(memory.swap_free);
        let swap_pct = percent(swap_used, memory.swap_total);
        if swap_pct > thresholds.swap_usage_pct {
            alerts.push(format!("🔄 Swapping: {}%", swap_pct as u32));
        }

        let mut seen_devices = HashMap::new();
        for disk in &disks.disks {
            if !matches!(
                disk.fstype.as_str(),
                "vfat" | "ext4" | "btrfs" | "xfs" | "f2fs"
            ) || !disk.mounted
                || seen_devices.contains_key(&disk.device)
            {
                continue;
            }
            seen_devices.insert(disk.device.clone(), ());
            if disk.percent as f64 > thresholds.disk_usage_pct {
                let mount = disk
                    .mounts
                    .first()
                    .map(String::as_str)
                    .unwrap_or(&disk.name);
                alerts.push(format!("💾 {} ({mount}): {}%", disk.device, disk.percent));
            }
            if disk.fstype == "btrfs" {
                for mount in &disk.mounts {
                    if let Some((total, used)) = btrfs_space(Path::new(mount)) {
                        if total > 0
                            && used as f64 * 100.0 / total as f64 > thresholds.btrfs_meta_pct
                        {
                            alerts.push(format!("🗄️ Btrfs Meta Low: {}", disk.device));
                            break;
                        }
                    }
                    if self.btrfs_device_has_errors(Path::new(mount)) {
                        alerts.push(format!("⚠️ {} HW ERRORS!", disk.device));
                        break;
                    }
                }
            }
        }

        alerts.extend(smart.health_alerts.iter().cloned());
        let batteries = self.collect_batteries(thresholds.battery_low_pct);
        self.notify_mouse_charge(&batteries, thresholds.mouse_charged_pct);
        Ok(json!({
            "alerts": alerts,
            "batteries": batteries,
            "last_mouse_notifications": self.last_mouse_notifications,
            "last_disk_health_check": smart.last_health_check_ms.map(ms_to_iso),
            "disk_health_alerts": smart.health_alerts,
            "smart_error": smart.health_error,
        }))
    }

    fn cached_cpu_temperature_c(&mut self) -> Option<f64> {
        if let Some(path) = &self.cpu_hwmon_path {
            if let Ok(raw) = fs::read_to_string(path) {
                if let Ok(value) = raw.trim().parse::<i64>() {
                    return Some(value as f64 / 1000.0);
                }
            }
            self.cpu_hwmon_path = None;
        }
        let found = find_cpu_temp_path(Path::new("/sys/class/hwmon"));
        if let Some((path, temp)) = found {
            self.cpu_hwmon_path = Some(path);
            Some(temp)
        } else {
            None
        }
    }

    fn btrfs_device_has_errors(&mut self, path: &Path) -> bool {
        let key = path.to_string_lossy().into_owned();
        let uuid = self
            .btrfs_uuids
            .entry(key)
            .or_insert_with(|| btrfs_uuid_for_mount(path))
            .clone();
        let Some(uuid) = uuid else {
            return false;
        };
        btrfs_device_has_errors_for_uuid(path, &uuid)
    }

    fn io_wait_percent(&mut self, path: &Path) -> Option<f64> {
        let current = parse_cpu_sample(&fs::read_to_string(path).ok()?)?;
        let previous = self.cpu_sample.replace(current)?;
        let total = current.total.saturating_sub(previous.total);
        let wait = current.io_wait.saturating_sub(previous.io_wait);
        (total > 0).then_some(wait as f64 * 100.0 / total as f64)
    }

    fn notify_mouse_charge(&mut self, batteries: &[Battery], threshold: f64) {
        let suppress = self.started_at.elapsed() < MOUSE_CHARGE_STARTUP_GRACE;
        for percentage in self.mouse_charge_events(batteries, threshold, suppress) {
            self.notify_mouse_charged(percentage);
        }
    }

    fn mouse_charge_events(
        &mut self,
        batteries: &[Battery],
        threshold: f64,
        suppress: bool,
    ) -> Vec<u32> {
        let mut notifications = Vec::new();
        for battery in batteries {
            let key = battery.model.to_ascii_lowercase();
            if battery.battery_type == "mouse" && (battery.percentage as f64) >= threshold {
                if !self.last_mouse_notifications.contains_key(&key) {
                    if !suppress {
                        notifications.push(battery.percentage);
                    }
                    self.last_mouse_notifications.insert(
                        key,
                        json!({
                            "timestamp": iso_timestamp(now_seconds()),
                            "percentage": battery.percentage,
                        }),
                    );
                }
            } else if battery.battery_type == "mouse"
                && (battery.percentage as f64) < threshold - 3.0
            {
                self.last_mouse_notifications.remove(&key);
            }
        }
        notifications
    }
}

fn percent(used: u64, total: u64) -> f64 {
    if total == 0 {
        0.0
    } else {
        used as f64 * 100.0 / total as f64
    }
}

fn memory_usage(path: &Path) -> Option<MemoryUsage> {
    let text = fs::read_to_string(path).ok()?;
    let mut usage = MemoryUsage::default();
    for line in text.lines() {
        let (key, value) = line.split_once(':')?;
        let value = value.split_whitespace().next()?.parse::<u64>().ok()?;
        match key {
            "MemTotal" => usage.mem_total = value,
            "MemAvailable" => usage.mem_available = value,
            "SwapTotal" => usage.swap_total = value,
            "SwapFree" => usage.swap_free = value,
            _ => {}
        }
    }
    (usage.mem_total > 0).then_some(usage)
}

fn parse_cpu_sample(text: &str) -> Option<CpuSample> {
    let line = text.lines().find(|line| line.starts_with("cpu "))?;
    let values = line
        .split_whitespace()
        .skip(1)
        .map(str::parse::<u64>)
        .collect::<Result<Vec<_>, _>>()
        .ok()?;
    if values.len() < 8 {
        return None;
    }
    Some(CpuSample {
        // Guest and guest_nice are already included in user and nice respectively.
        total: values.iter().take(8).copied().sum(),
        io_wait: values[4],
    })
}

fn find_cpu_temp_path(root: &Path) -> Option<(PathBuf, f64)> {
    let entries = fs::read_dir(root).ok()?;
    let mut candidates = Vec::new();
    for entry in entries.filter_map(Result::ok) {
        let path = entry.path();
        let sensor = fs::read_to_string(path.join("name"))
            .unwrap_or_default()
            .trim()
            .to_ascii_lowercase();
        let Ok(files) = fs::read_dir(&path) else {
            continue;
        };
        for file in files.filter_map(Result::ok) {
            let name = file.file_name().to_string_lossy().into_owned();
            if !name.starts_with("temp") || !name.ends_with("_input") {
                continue;
            }
            let input_path = file.path();
            let Ok(value) = fs::read_to_string(&input_path) else {
                continue;
            };
            let Ok(value) = value.trim().parse::<i64>() else {
                continue;
            };
            let label = input_path.with_file_name(name.replace("_input", "_label"));
            let label = fs::read_to_string(label)
                .unwrap_or_default()
                .trim()
                .to_ascii_lowercase();
            let priority = if label.contains("package id 0") {
                0
            } else if label.contains("tctl")
                || (sensor.contains("k10temp") && label.contains("cpu"))
            {
                1
            } else if label.contains("core 0") || sensor.contains("zenpower") {
                2
            } else {
                4
            };
            if priority < 4 {
                candidates.push((priority, input_path, value as f64 / 1000.0));
            }
        }
    }
    candidates.sort_by_key(|(priority, _, _)| *priority);
    candidates.into_iter().next().map(|(_, path, temp)| (path, temp))
}

fn gpu_stats() -> Option<(f64, f64)> {
    nvml_stats().or_else(|| sysfs_gpu_stats(Path::new("/sys/class/drm")))
}

#[repr(C)]
struct NvmlUtilization {
    gpu: u32,
    memory: u32,
}

struct NvmlHandle {
    _library: *mut c_void,
    count: NvmlCount,
    device_at: NvmlDeviceAt,
    temperature: NvmlTemperature,
    utilization: NvmlUtilizationRates,
}

type NvmlCount = unsafe extern "C" fn(*mut u32) -> i32;
type NvmlDeviceAt = unsafe extern "C" fn(u32, *mut *mut c_void) -> i32;
type NvmlTemperature = unsafe extern "C" fn(*mut c_void, u32, *mut u32) -> i32;
type NvmlUtilizationRates = unsafe extern "C" fn(*mut c_void, *mut NvmlUtilization) -> i32;

// SAFETY: NVML is initialized once in OnceLock and its device query entry points are safe to
// share across calls while the loaded library handle stays open for the daemon's lifetime.
unsafe impl Send for NvmlHandle {}
unsafe impl Sync for NvmlHandle {}

fn nvml_instance() -> Option<&'static NvmlHandle> {
    static NVML: OnceLock<Option<NvmlHandle>> = OnceLock::new();
    NVML.get_or_init(|| {
        type InitFn = unsafe extern "C" fn() -> i32;

        let library = CString::new("libnvidia-ml.so.1").ok()?;
        let handle = unsafe { libc::dlopen(library.as_ptr(), libc::RTLD_NOW | libc::RTLD_LOCAL) };
        if handle.is_null() {
            return None;
        }
        let init = unsafe { libc::dlsym(handle, c"nvmlInit_v2".as_ptr()) };
        let count = unsafe { libc::dlsym(handle, c"nvmlDeviceGetCount_v2".as_ptr()) };
        let device_at = unsafe { libc::dlsym(handle, c"nvmlDeviceGetHandleByIndex_v2".as_ptr()) };
        let temperature = unsafe { libc::dlsym(handle, c"nvmlDeviceGetTemperature".as_ptr()) };
        let utilization = unsafe { libc::dlsym(handle, c"nvmlDeviceGetUtilizationRates".as_ptr()) };
        if [init, count, device_at, temperature, utilization]
            .iter()
            .any(|symbol| symbol.is_null())
        {
            unsafe { libc::dlclose(handle) };
            return None;
        }
        let init: InitFn = unsafe { std::mem::transmute(init) };
        if unsafe { init() } != 0 {
            unsafe { libc::dlclose(handle) };
            return None;
        }
        Some(NvmlHandle {
            _library: handle,
            count: unsafe { std::mem::transmute::<*mut c_void, NvmlCount>(count) },
            device_at: unsafe { std::mem::transmute::<*mut c_void, NvmlDeviceAt>(device_at) },
            temperature: unsafe {
                std::mem::transmute::<*mut c_void, NvmlTemperature>(temperature)
            },
            utilization: unsafe {
                std::mem::transmute::<*mut c_void, NvmlUtilizationRates>(utilization)
            },
        })
    })
    .as_ref()
}

fn nvml_stats() -> Option<(f64, f64)> {
    let nvml = nvml_instance()?;
    let mut device_count = 0;
    let mut maximum = None;
    if unsafe { (nvml.count)(&mut device_count) } == 0 {
        for index in 0..device_count {
            let mut device = std::ptr::null_mut();
            let mut temperature_c = 0;
            let mut rates = NvmlUtilization { gpu: 0, memory: 0 };
            if unsafe { (nvml.device_at)(index, &mut device) } == 0
                && unsafe { (nvml.temperature)(device, 0, &mut temperature_c) } == 0
                && unsafe { (nvml.utilization)(device, &mut rates) } == 0
            {
                let current = (temperature_c as f64, rates.gpu as f64);
                maximum = Some(maximum.map_or(current, |previous: (f64, f64)| {
                    (previous.0.max(current.0), previous.1.max(current.1))
                }));
            }
        }
    }
    maximum
}

fn sysfs_gpu_stats(root: &Path) -> Option<(f64, f64)> {
    let entries = fs::read_dir(root).ok()?;
    let mut maximum: Option<(f64, f64)> = None;
    for entry in entries.filter_map(Result::ok) {
        let card = entry.file_name().to_string_lossy().to_string();
        if !card.starts_with("card") || card[4..].contains('-') || card[4..].parse::<u32>().is_err()
        {
            continue;
        }
        let device = entry.path().join("device");
        let load = fs::read_to_string(device.join("gpu_busy_percent"))
            .ok()
            .and_then(|value| value.trim().parse::<f64>().ok());
        let temperature = fs::read_dir(device.join("hwmon"))
            .ok()
            .into_iter()
            .flatten()
            .filter_map(Result::ok)
            .filter_map(|sensor| fs::read_to_string(sensor.path().join("temp1_input")).ok())
            .filter_map(|value| value.trim().parse::<f64>().ok())
            .map(|value| value / 1000.0)
            .reduce(f64::max);
        if let (Some(temperature), Some(load)) = (temperature, load) {
            let current = (temperature, load);
            maximum = Some(maximum.map_or(current, |previous| {
                (previous.0.max(current.0), previous.1.max(current.1))
            }));
        }
    }
    maximum
}

impl DeviceState {
    fn notify_mouse_charged(&mut self, percentage: u32) {
        let Some(connection) = crate::dbus::session() else {
            return;
        };
        let actions: Vec<String> = Vec::new();
        let hints = HashMap::<String, zbus::zvariant::OwnedValue>::new();
        let result = connection.call_method(
            Some("org.freedesktop.Notifications"),
            "/org/freedesktop/Notifications",
            Some("org.freedesktop.Notifications"),
            "Notify",
            &(
                "Watchers",
                0_u32,
                "battery",
                format!("Mouse charged at {percentage}%"),
                "",
                actions,
                hints,
                -1_i32,
            ),
        );
        if matches!(result, Err(zbus::Error::InputOutput(_))) {
            crate::dbus::clear_session();
        }
    }

    fn collect_batteries(&mut self, low_threshold: f64) -> Vec<Battery> {
        let (mut batteries, _mouse_in_upower) = self.upower_batteries();
        batteries.extend(logitech_batteries());
        if batteries.is_empty() {
            batteries = sysfs_batteries();
        }
        normalize_batteries(batteries, low_threshold)
    }
}

fn normalize_batteries(batteries: Vec<Battery>, low_threshold: f64) -> Vec<Battery> {
    let mut deduplicated: Vec<Battery> = Vec::new();
    for mut battery in batteries {
        battery.battery_type = device_type(&battery.model).to_string();
        if let Some(existing) = deduplicated.iter_mut().find(|existing| {
            let model = battery.model.to_ascii_lowercase();
            let other = existing.model.to_ascii_lowercase();
            model.contains(&other)
                || other.contains(&model)
                || (battery.battery_type != "battery"
                    && battery.battery_type == existing.battery_type
                    && (matches!(model.as_str(), "mouse" | "headset")
                        || matches!(other.as_str(), "mouse" | "headset")))
        }) {
            if battery.model.len() > existing.model.len() {
                *existing = battery;
            }
        } else {
            deduplicated.push(battery);
        }
    }
    deduplicated.retain(|battery| {
        let model = battery.model.to_ascii_lowercase();
        !model.contains("primary")
            && !model.starts_with("unknown")
            && !model.contains("unified battery")
    });
    for battery in &mut deduplicated {
        battery.is_low = battery.percentage as f64 <= low_threshold;
    }
    deduplicated
}

impl DeviceState {
    fn upower_batteries(&mut self) -> (Vec<Battery>, bool) {
        let Some(connection) = crate::dbus::system() else {
            return (Vec::new(), false);
        };
        let Ok(reply) = connection.call_method(
            Some(UPOWER_DEST),
            UPOWER_PATH,
            Some(UPOWER_IFACE),
            "EnumerateDevices",
            &(),
        ) else {
            crate::dbus::clear_system();
            return (Vec::new(), false);
        };
        let Ok(paths) = reply
            .body()
            .deserialize::<Vec<zbus::zvariant::OwnedObjectPath>>()
        else {
            return (Vec::new(), false);
        };
        let active_paths: std::collections::HashSet<&str> =
            paths.iter().map(|path| path.as_str()).collect();
        self.upower_meta.retain(|path, _| active_paths.contains(path.as_str()));
        let mut mouse_present = false;
        let batteries = paths
            .into_iter()
            .filter_map(|path| {
                let path_text = path.as_str();
                if ["BAT", "line_power", "macsmc", "DisplayDevice"]
                    .iter()
                    .any(|skip| path_text.contains(skip))
                {
                    return None;
                }
                let present = dbus_get_property::<bool>(
                    &connection,
                    UPOWER_DEST,
                    path_text,
                    UPOWER_DEVICE_IFACE,
                    "IsPresent",
                )
                .unwrap_or(true);
                if !present {
                    return None;
                }
                let meta = self
                    .upower_meta
                    .entry(path_text.to_owned())
                    .or_insert_with(|| UPowerDeviceMeta {
                        native_path: dbus_get_property::<String>(
                            &connection,
                            UPOWER_DEST,
                            path_text,
                            UPOWER_DEVICE_IFACE,
                            "NativePath",
                        )
                        .unwrap_or_default(),
                        model: dbus_get_property::<String>(
                            &connection,
                            UPOWER_DEST,
                            path_text,
                            UPOWER_DEVICE_IFACE,
                            "Model",
                        )
                        .unwrap_or_default()
                        .trim()
                        .to_string(),
                        device_type: dbus_get_property::<u32>(
                            &connection,
                            UPOWER_DEST,
                            path_text,
                            UPOWER_DEVICE_IFACE,
                            "Type",
                        )
                        .unwrap_or_default(),
                    });
                mouse_present |= meta.device_type == 5
                    || meta.native_path.to_ascii_lowercase().contains("mouse")
                    || meta.model.to_ascii_lowercase().contains("mouse")
                    || meta.model.to_ascii_lowercase().contains("input-mouse");
                let percentage = dbus_get_property::<f64>(
                    &connection,
                    UPOWER_DEST,
                    path_text,
                    UPOWER_DEVICE_IFACE,
                    "Percentage",
                )
                .ok()?;
                if !percentage.is_finite() || !(0.0..=100.0).contains(&percentage) {
                    return None;
                }
                let model = if meta.model.is_empty() {
                    meta.native_path.clone()
                } else {
                    meta.model.clone()
                };
                Some(Battery {
                    model,
                    percentage: percentage.round() as u32,
                    is_low: false,
                    battery_type: String::new(),
                })
            })
            .collect();
        (batteries, mouse_present)
    }
}

fn dbus_get_property<T>(
    connection: &Connection,
    dest: &str,
    path: &str,
    iface: &str,
    property: &str,
) -> zbus::Result<T>
where
    T: TryFrom<zbus::zvariant::OwnedValue>,
    T::Error: Into<zbus::Error>,
{
    let reply = connection.call_method(
        Some(dest),
        path,
        Some("org.freedesktop.DBus.Properties"),
        "Get",
        &(iface, property),
    )?;
    let value: zbus::zvariant::OwnedValue = reply.body().deserialize()?;
    T::try_from(value).map_err(Into::into)
}

fn sysfs_batteries() -> Vec<Battery> {
    let Ok(entries) = fs::read_dir("/sys/class/power_supply") else {
        return Vec::new();
    };
    entries
        .filter_map(Result::ok)
        .filter_map(|entry| {
            let path = entry.path();
            if fs::read_to_string(path.join("type")).ok()?.trim() != "Battery" {
                return None;
            }
            let percentage = fs::read_to_string(path.join("capacity"))
                .ok()?
                .trim()
                .parse::<u32>()
                .ok()?;
            let model = ["model_name", "manufacturer"]
                .iter()
                .filter_map(|name| {
                    fs::read_to_string(path.join(name))
                        .ok()
                        .map(|value| value.trim().to_string())
                })
                .filter(|value| !value.is_empty())
                .collect::<Vec<_>>()
                .join(" ");
            Some(Battery {
                model: if model.is_empty() {
                    entry.file_name().to_string_lossy().into_owned()
                } else {
                    model
                },
                percentage,
                is_low: false,
                battery_type: String::new(),
            })
        })
        .collect()
}

fn logitech_batteries() -> Vec<Battery> {
    crate::logitech::cached_batteries()
        .into_iter()
        .map(|battery| Battery {
            model: battery.model,
            percentage: battery.percentage,
            is_low: false,
            battery_type: String::new(),
        })
        .collect()
}

fn device_type(model: &str) -> &'static str {
    let value = model.to_ascii_lowercase();
    if [
        "headset",
        "headphones",
        "headphone",
        "ear",
        "arctis",
        "hs",
        "xm5",
        "audio",
    ]
    .iter()
    .any(|part| value.contains(part))
    {
        "headset"
    } else if [
        "mouse",
        "mice",
        "g502",
        "superlight",
        "mx ",
        "mous",
        "pointer",
    ]
    .iter()
    .any(|part| value.contains(part))
    {
        "mouse"
    } else {
        "battery"
    }
}

fn btrfs_space(path: &Path) -> Option<(u64, u64)> {
    let file = OpenOptions::new().read(true).open(path).ok()?;
    let mut bytes = vec![0_u8; BTRFS_SPACE_HEADER_SIZE + BTRFS_MAX_SPACES * BTRFS_SPACE_RECORD_SIZE];
    unsafe {
        (bytes.as_mut_ptr() as *mut u64).write_unaligned(BTRFS_MAX_SPACES as u64)
    };
    let request = ioctl_request(
        3,
        BTRFS_IOCTL_MAGIC,
        BTRFS_SPACE_INFO_NR,
        BTRFS_SPACE_HEADER_SIZE as u32,
    );
    // SAFETY: `bytes` is writable, correctly sized for the kernel's header plus 128 space
    // records, and `file` is an open descriptor for a mounted filesystem path.
    let result = unsafe {
        libc::ioctl(
            file.as_raw_fd(),
            request as libc::c_ulong,
            bytes.as_mut_ptr(),
        )
    };
    if result != 0 {
        return None;
    }
    parse_btrfs_space(&bytes)
}

fn parse_btrfs_space(bytes: &[u8]) -> Option<(u64, u64)> {
    if bytes.len() < BTRFS_SPACE_HEADER_SIZE {
        return None;
    }
    let count = unsafe {
        bytes
            .as_ptr()
            .add(8)
            .cast::<u64>()
            .read_unaligned()
    } as usize;
    let count = count.min(BTRFS_MAX_SPACES);
    let mut total = 0_u64;
    let mut used = 0_u64;
    for index in 0..count {
        let offset = BTRFS_SPACE_HEADER_SIZE + index * BTRFS_SPACE_RECORD_SIZE;
        if offset + BTRFS_SPACE_RECORD_SIZE > bytes.len() {
            break;
        }
        let flags = unsafe { bytes.as_ptr().add(offset).cast::<u64>().read_unaligned() };
        if flags & BTRFS_METADATA_FLAG == 0 {
            continue;
        }
        let bytes_total = unsafe {
            bytes
                .as_ptr()
                .add(offset + 8)
                .cast::<u64>()
                .read_unaligned()
        };
        let bytes_used = unsafe {
            bytes
                .as_ptr()
                .add(offset + 16)
                .cast::<u64>()
                .read_unaligned()
        };
        total = total.saturating_add(bytes_total);
        used = used.saturating_add(bytes_used);
    }
    (total > 0).then_some((total, used))
}

fn btrfs_device_has_errors_for_uuid(path: &Path, uuid: &str) -> bool {
    let directory = Path::new("/sys/fs/btrfs").join(uuid).join("devinfo");
    let Ok(entries) = fs::read_dir(directory) else {
        return false;
    };
    let Ok(file) = OpenOptions::new().read(true).open(path) else {
        return false;
    };
    let request = ioctl_request(3, BTRFS_IOCTL_MAGIC, BTRFS_GET_DEV_STATS_NR, 64);
    entries.filter_map(Result::ok).any(|entry| {
        let devid = fs::read_to_string(entry.path().join("devid"))
            .ok()
            .and_then(|value| value.trim().parse::<u64>().ok());
        let Some(devid) = devid else {
            return false;
        };
        let mut stats = [0_u64; 8];
        stats[0] = devid;
        stats[1] = 5;
        // SAFETY: the eight-word buffer matches btrfs_ioctl_get_dev_stats' 64-byte layout;
        // flags are zero, so the kernel reads the device id and writes the five counters.
        if unsafe {
            libc::ioctl(
                file.as_raw_fd(),
                request as libc::c_ulong,
                stats.as_mut_ptr(),
            )
        } != 0
        {
            return false;
        }
        stats[3..8].iter().any(|value| *value > 0)
    })
}

fn btrfs_uuid_for_mount(path: &Path) -> Option<String> {
    let mount = fs::read_to_string("/proc/self/mountinfo").ok()?;
    let target = path.to_string_lossy();
    let line = mount.lines().find(|line| {
        line.split_once(" - ").is_some_and(|(left, _)| {
            let fields = left.split_whitespace().collect::<Vec<_>>();
            fields
                .get(4)
                .is_some_and(|mountpoint| unescape_mount(mountpoint) == target)
        })
    })?;
    let (_, right) = line.split_once(" - ")?;
    let source = right.split_whitespace().nth(1)?;
    let device = source.strip_prefix("/dev/")?;
    fs::read_to_string(format!("/sys/class/block/{device}/uuid"))
        .ok()
        .map(|value| value.trim().to_ascii_lowercase())
        .or_else(|| {
            let id = fs::read_to_string(format!("/sys/class/block/{device}/dev")).ok()?;
            let udev = fs::read_to_string(format!("/run/udev/data/b{}", id.trim())).ok()?;
            udev.lines().find_map(|line| {
                line.strip_prefix("E:ID_FS_UUID=")
                    .map(str::to_ascii_lowercase)
            })
        })
}

use rust_common::fs_util::unescape_octal as unescape_mount;
use rust_common::time::format_utc_iso_ms as ms_to_iso;

const fn ioctl_request(direction: u32, kind: u32, number: u32, size: u32) -> u64 {
    ((direction as u64) << 30) | ((size as u64) << 16) | ((kind as u64) << 8) | number as u64
}

fn now_seconds() -> u64 {
    rust_common::time::now_epoch_secs().max(0) as u64
}

fn iso_timestamp(seconds: u64) -> String {
    rust_common::time::format_utc_iso(seconds as i64)
}

#[cfg(test)]
mod tests {
    use super::{
        memory_usage, normalize_batteries, parse_btrfs_space, parse_cpu_sample, percent, Battery,
        DeviceState, BTRFS_METADATA_FLAG, BTRFS_SPACE_HEADER_SIZE, BTRFS_SPACE_RECORD_SIZE,
    };
    use std::fs;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT: AtomicU64 = AtomicU64::new(0);

    #[test]
    fn btrfs_space_sums_metadata_block_groups_and_respects_kernel_count() {
        let mut bytes = vec![0_u8; BTRFS_SPACE_HEADER_SIZE + 4 * BTRFS_SPACE_RECORD_SIZE];
        bytes[0..8].copy_from_slice(&128_u64.to_ne_bytes());
        bytes[8..16].copy_from_slice(&4_u64.to_ne_bytes());
        let record = |index: usize| BTRFS_SPACE_HEADER_SIZE + index * BTRFS_SPACE_RECORD_SIZE;
        let mut write_record = |index: usize, flags: u64, total: u64, used: u64| {
            let offset = record(index);
            bytes[offset..offset + 8].copy_from_slice(&flags.to_ne_bytes());
            bytes[offset + 8..offset + 16].copy_from_slice(&total.to_ne_bytes());
            bytes[offset + 16..offset + 24].copy_from_slice(&used.to_ne_bytes());
        };
        write_record(0, 1 << 0, 1_000, 900);
        write_record(1, 1 << 1, 200, 199);
        write_record(2, BTRFS_METADATA_FLAG, 1_000, 750);
        write_record(3, BTRFS_METADATA_FLAG | (1 << 5), 500, 300);
        assert_eq!(parse_btrfs_space(&bytes), Some((1_500, 1_050)));

        // Only the first two reported records are valid; trailing metadata records
        // must not be read when total_spaces says there are two.
        bytes[8..16].copy_from_slice(&2_u64.to_ne_bytes());
        assert_eq!(parse_btrfs_space(&bytes), None);
        assert_eq!(parse_btrfs_space(&bytes[..8]), None);
    }

    #[test]
    fn computes_io_wait_from_proc_cpu_counters() {
        let before = parse_cpu_sample("cpu 100 0 30 500 20 0 0 0\n").unwrap();
        let after = parse_cpu_sample("cpu 110 0 35 545 30 0 0 0\n").unwrap();
        assert_eq!(
            percent(after.io_wait - before.io_wait, after.total - before.total),
            100.0 / 7.0
        );
    }

    #[test]
    fn parses_memory_available_and_swap_values() {
        let path = std::env::temp_dir().join(format!(
            "watchers-meminfo-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        fs::write(
            &path,
            "MemTotal: 1000 kB\nMemAvailable: 100 kB\nSwapTotal: 500 kB\nSwapFree: 200 kB\n",
        )
        .unwrap();
        let usage = memory_usage(&path).unwrap();
        assert_eq!(usage.mem_total - usage.mem_available, 900);
        assert_eq!(usage.swap_total - usage.swap_free, 300);
        fs::remove_file(path).unwrap();
    }

    #[test]
    fn normalizes_logitech_battery_as_mouse_and_marks_low_battery() {
        let battery = |percentage| Battery {
            model: "G502 X PLUS".to_string(),
            percentage,
            is_low: false,
            battery_type: String::new(),
        };
        let ok = normalize_batteries(vec![battery(58)], 20.0);
        assert_eq!(ok.len(), 1);
        assert_eq!(ok[0].model, "G502 X PLUS");
        assert_eq!(ok[0].percentage, 58);
        assert_eq!(ok[0].battery_type, "mouse");
        assert!(!ok[0].is_low);

        let low = normalize_batteries(vec![battery(15)], 20.0);
        assert!(low[0].is_low);
    }

    #[test]
    fn suppresses_boot_mouse_charge_alert_and_seeds_notification_state() {
        let battery = |percentage| Battery {
            model: "G502 X PLUS".to_string(),
            percentage,
            is_low: false,
            battery_type: "mouse".to_string(),
        };
        let mut state = DeviceState::default();
        let threshold = 82.0;

        let mut fresh = DeviceState::default();
        fresh.notify_mouse_charge(&[battery(95)], threshold);
        assert!(fresh.last_mouse_notifications.contains_key("g502 x plus"));

        assert!(state
            .mouse_charge_events(&[battery(90)], threshold, true)
            .is_empty());
        assert!(state.last_mouse_notifications.contains_key("g502 x plus"));

        // The seeded state keeps the mouse quiet after the grace period too.
        assert!(state
            .mouse_charge_events(&[battery(90)], threshold, false)
            .is_empty());
    }

    #[test]
    fn alerts_when_mouse_charge_crosses_threshold_after_grace() {
        let battery = |percentage| Battery {
            model: "G502 X PLUS".to_string(),
            percentage,
            is_low: false,
            battery_type: "mouse".to_string(),
        };
        let mut state = DeviceState::default();
        let threshold = 82.0;

        assert_eq!(
            state.mouse_charge_events(&[battery(90)], threshold, false),
            vec![90]
        );
        assert!(state
            .mouse_charge_events(&[battery(90)], threshold, false)
            .is_empty());
        assert!(state
            .mouse_charge_events(&[battery(78)], threshold, false)
            .is_empty());
        assert!(!state.last_mouse_notifications.contains_key("g502 x plus"));
        assert_eq!(
            state.mouse_charge_events(&[battery(85)], threshold, false),
            vec![85]
        );
    }
}
