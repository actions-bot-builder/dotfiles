//! Direct Logitech HID++ support for the G502 X PLUS.
//!
//! Solaar used to supply the G502 X PLUS battery to the Devices & Alerts plasmoid
//! and keep its onboard profiles disabled. This watcher talks HID++ 2.0 to the
//! receiver's vendor hidraw interface directly: it caches the battery for the
//! plasmoid, re-reads it on receiver connection notifications and periodically,
//! and forces ONBOARD_PROFILES into Host mode (disabled) for G502 devices only.

use std::collections::HashSet;
use std::ffi::c_void;
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::os::fd::{AsRawFd, RawFd};
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicU8, AtomicU64, Ordering};
use std::sync::{Mutex, MutexGuard, PoisonError, TryLockError};
use std::thread;
use serde::{Deserialize, Serialize};
use std::time::{Duration, Instant};

const LOGITECH_VENDOR_ID: u16 = 0x046d;
const HIDRAW_DEVICE_DIR: &str = "/dev";
const HIDRAW_SYSFS_DIR: &str = "/sys/class/hidraw";

const UDEV_RULES_DIR: &str = "/etc/udev/rules.d";
const UDEV_RULE_FILENAME: &str = "60-watchers-logitech-hidraw.rules";
const UDEV_RULE: &str = "\
# Managed by watchers: allow the active session to use Logitech HID++ hidraw nodes.
ACTION==\"remove\", GOTO=\"watchers_logitech_hidraw_end\"
SUBSYSTEM!=\"hidraw\", GOTO=\"watchers_logitech_hidraw_end\"

# USB-connected Logitech receivers and devices.
ATTRS{idVendor}==\"046d\", GOTO=\"watchers_logitech_hidraw_apply\"

# Lenovo nano receiver.
ATTRS{idVendor}==\"17ef\", ATTRS{idProduct}==\"6042\", GOTO=\"watchers_logitech_hidraw_apply\"

# Bluetooth-connected Logitech devices.
KERNELS==\"0005:046D:*\", GOTO=\"watchers_logitech_hidraw_apply\"

GOTO=\"watchers_logitech_hidraw_end\"

LABEL=\"watchers_logitech_hidraw_apply\"
TAG+=\"uaccess\"

LABEL=\"watchers_logitech_hidraw_end\"
";
const SETUP_VERIFY_GRACE: Duration = Duration::from_secs(2);
const UDEV_SETTLE: Duration = Duration::from_millis(400);
const ELEVATION_TIMEOUT: Duration = Duration::from_secs(300);
static ASKPASS_COUNTER: AtomicU64 = AtomicU64::new(1);

const HIDPP_SHORT_REPORT_ID: u8 = 0x10;
const HIDPP_LONG_REPORT_ID: u8 = 0x11;
const HIDPP_SHORT_FRAME_LEN: usize = 7;
const HIDPP_LONG_FRAME_LEN: usize = 20;
const HIDPP_SHORT_PAYLOAD_LEN: usize = 5;
const HIDPP_LONG_PAYLOAD_LEN: usize = 18;

const HIDPP10_ERROR_SUB_ID: u8 = 0x8f;
const HIDPP20_ERROR_SUB_ID: u8 = 0xff;

// Solaar reserves 0x0B. 0x0C keeps our replies distinct from Solaar (0x0B),
// OpenRGB (0x07), LGSTrayEx (0x0A), G HUB (0x0D) and firmware (0x0F).
const SOFTWARE_ID: u8 = 0x0c;
const CLI_SOFTWARE_ID: u8 = 0x0e;
const ROOT_FEATURE_INDEX: u8 = 0;
const DEVICE_INDEX_RECEIVER: u8 = 0xff;
const MAX_DEVICE_INDEX: u8 = 7;

const FEATURE_DEVICE_NAME: u16 = 0x0005;
const FEATURE_UNIFIED_BATTERY: u16 = 0x1004;
const FEATURE_RGB_EFFECTS: u16 = 0x8071;
const FEATURE_ONBOARD_PROFILES: u16 = 0x8100;

const FUNCTION_GET_COUNT_OR_LENGTH: u8 = 0x00;
const FUNCTION_GET_NAME_OR_BATTERY: u8 = 0x10;
const FUNCTION_RGB_GET_INFO: u8 = 0x00;
const FUNCTION_RGB_SET_EFFECT: u8 = 0x10;
const FUNCTION_RGB_SET_SW_CONTROL: u8 = 0x50;
const FUNCTION_SET_ONBOARD_MODE: u8 = 0x10;
const FUNCTION_GET_ONBOARD_MODE: u8 = 0x20;
const FUNCTION_PING: u8 = 0x10;

const RGB_EFFECT_DISABLED: u16 = 0x0000;
const RGB_EFFECT_STATIC: u16 = 0x0001;
const RGB_CONTROL_SOFTWARE: u8 = 0x03;
const RGB_CONTROL_DEVICE: u8 = 0x00;
const RGB_CONTROL_FLAGS: u8 = 0x05;
const RGB_CONFIG_FILE: &str = "logitech-rgb.json";

const ONBOARD_MODE_ONBOARD: u8 = 0x01;
const ONBOARD_MODE_HOST: u8 = 0x02;

const REGISTER_NOTIFICATIONS: u16 = 0x00;
const REGISTER_RECEIVER_CONNECTION: u16 = 0x02;
const NOTIFICATION_FLAGS: u32 = 0x0000_0900; // WIRELESS | SOFTWARE_PRESENT
const TRIGGER_LINK_NOTIFICATIONS: u8 = 0x02;

const RECEIVER_REQUEST_TIMEOUT: Duration = Duration::from_millis(1000);
const DEVICE_REQUEST_TIMEOUT: Duration = Duration::from_secs(4);
const PING_TIMEOUT: Duration = Duration::from_secs(4);
const REFRESH_INTERVAL: Duration = Duration::from_secs(300);
const CACHE_TTL: Duration = Duration::from_secs(360);
const EMPTY_CACHE_TTL: Duration = Duration::from_secs(60);
const RECONNECT_DELAY: Duration = Duration::from_secs(30);
const UDEV_CHECK_INTERVAL: Duration = Duration::from_secs(300);
const NOTIFICATION_SETTLE: Duration = Duration::from_millis(150);

const NOTIFICATION_CONNECT_DISCONNECT: u8 = 0x40;
const NOTIFICATION_DJ_PAIRING: u8 = 0x41;
const NOTIFICATION_CONNECTED: u8 = 0x42;
const NOTIFICATION_POWER: u8 = 0x4b;
const NOTIFICATION_BATTERY_STATUS: u8 = 0x07;
const NOTIFICATION_BATTERY_CHARGE: u8 = 0x0d;

static PING_COUNTER: AtomicU8 = AtomicU8::new(0x31);
static ACTIVE_SOFTWARE_ID: AtomicU8 = AtomicU8::new(SOFTWARE_ID);
static IO_LOCK: Mutex<()> = Mutex::new(());
static SNAPSHOT: Mutex<Snapshot> = Mutex::new(Snapshot::new());

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LogitechBattery {
    pub model: String,
    pub percentage: u32,
}

#[derive(Clone, Debug, Default)]
struct Snapshot {
    batteries: Vec<LogitechBattery>,
    targets: Vec<TargetStatus>,
    updated_at: Option<Instant>,
    last_error: Option<String>,
}

impl Snapshot {
    const fn new() -> Self {
        Self {
            batteries: Vec::new(),
            targets: Vec::new(),
            updated_at: None,
            last_error: None,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
enum OnboardState {
    Unsupported,
    Host,
    Onboard,
    Other(u8),
}

impl OnboardState {
    fn from_mode(mode: u8) -> Self {
        match mode {
            ONBOARD_MODE_HOST => Self::Host,
            ONBOARD_MODE_ONBOARD => Self::Onboard,
            other => Self::Other(other),
        }
    }

    fn is_disabled(&self) -> bool {
        matches!(self, Self::Host)
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct OnboardCheck {
    state: OnboardState,
    changed: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct TargetStatus {
    model: String,
    percentage: Option<u32>,
    onboard: Option<OnboardCheck>,
    onboard_error: Option<String>,
    rgb_status: Option<String>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
enum HidppError {
    Timeout,
    Io(String),
    Protocol(u8),
    Feature(u8),
    InvalidResponse(String),
}

impl std::fmt::Display for HidppError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Timeout => write!(f, "HID++ request timed out"),
            Self::Io(message) => write!(f, "hidraw I/O error: {message}"),
            Self::Protocol(code) => write!(f, "HID++ 1.0 error 0x{code:02x}"),
            Self::Feature(code) => write!(f, "HID++ 2.0 feature error 0x{code:02x}"),
            Self::InvalidResponse(message) => write!(f, "invalid HID++ response: {message}"),
        }
    }
}

fn is_io_error(err: &HidppError) -> bool {
    matches!(err, HidppError::Io(_))
}

fn is_unreachable_error(err: &HidppError) -> bool {
    matches!(
        err,
        HidppError::Timeout | HidppError::Protocol(0x04) | HidppError::Protocol(0x09)
    )
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct Frame {
    report_id: u8,
    device: u8,
    data: Vec<u8>,
}

impl Frame {
    fn parse(raw: &[u8]) -> Option<Self> {
        match raw.first().copied()? {
            HIDPP_SHORT_REPORT_ID if raw.len() >= HIDPP_SHORT_FRAME_LEN => Some(Self {
                report_id: HIDPP_SHORT_REPORT_ID,
                device: raw[1],
                data: raw[2..2 + HIDPP_SHORT_PAYLOAD_LEN].to_vec(),
            }),
            HIDPP_LONG_REPORT_ID if raw.len() >= HIDPP_LONG_FRAME_LEN => Some(Self {
                report_id: HIDPP_LONG_REPORT_ID,
                device: raw[1],
                data: raw[2..2 + HIDPP_LONG_PAYLOAD_LEN].to_vec(),
            }),
            _ => None,
        }
    }
}

enum Reply {
    Data(Vec<u8>),
    Hidpp10Error(u8),
    Hidpp20Error(u8),
    NotForUs,
}

fn peripheral_code(feature_index: u8, function: u8) -> u16 {
    let sw_id = ACTIVE_SOFTWARE_ID.load(Ordering::Relaxed) & 0x0f;
    ((feature_index as u16) << 8) | ((function & 0xf0) as u16) | sw_id as u16
}

fn build_request_frame(
    device: u8,
    code: u16,
    params: &[u8],
    long: bool,
) -> Result<Vec<u8>, String> {
    let (report_id, frame_len, payload_len) = if long {
        (
            HIDPP_LONG_REPORT_ID,
            HIDPP_LONG_FRAME_LEN,
            HIDPP_LONG_PAYLOAD_LEN,
        )
    } else {
        (
            HIDPP_SHORT_REPORT_ID,
            HIDPP_SHORT_FRAME_LEN,
            HIDPP_SHORT_PAYLOAD_LEN,
        )
    };
    if 2 + params.len() > payload_len {
        return Err(format!(
            "HID++ payload of {} bytes is too large for a {} report",
            params.len(),
            if long { "long" } else { "short" }
        ));
    }
    let mut frame = vec![0_u8; frame_len];
    frame[0] = report_id;
    frame[1] = device;
    frame[2..4].copy_from_slice(&code.to_be_bytes());
    frame[4..4 + params.len()].copy_from_slice(params);
    Ok(frame)
}

fn classify_reply(frame: &Frame, device: u8, code: u16) -> Reply {
    if frame.device != device && frame.device != (device ^ 0xff) {
        return Reply::NotForUs;
    }
    let code_bytes = code.to_be_bytes();
    if frame.report_id == HIDPP_SHORT_REPORT_ID
        && frame.data.len() >= 4
        && frame.data[0] == HIDPP10_ERROR_SUB_ID
        && frame.data[1..3] == code_bytes
    {
        return Reply::Hidpp10Error(frame.data[3]);
    }
    if frame.data.len() >= 4
        && frame.data[0] == HIDPP20_ERROR_SUB_ID
        && frame.data[1..3] == code_bytes
    {
        return Reply::Hidpp20Error(frame.data[3]);
    }
    if frame.data.len() >= 2 && frame.data[0..2] == code_bytes {
        return Reply::Data(frame.data[2..].to_vec());
    }
    Reply::NotForUs
}

trait Transport {
    fn request(
        &mut self,
        device: u8,
        code: u16,
        params: &[u8],
        long: bool,
        timeout: Duration,
    ) -> Result<Vec<u8>, HidppError>;
}

struct HidppConnection {
    file: File,
}

impl HidppConnection {
    fn new(file: File) -> Self {
        Self { file }
    }

    fn fd(&self) -> RawFd {
        self.file.as_raw_fd()
    }

    fn poll_readable(&self, timeout: Duration) -> Result<bool, HidppError> {
        let mut pollfd = libc::pollfd {
            fd: self.fd(),
            events: libc::POLLIN,
            revents: 0,
        };
        let timeout_ms = if timeout.is_zero() {
            0
        } else {
            timeout
                .as_millis()
                .min(i32::MAX as u128)
                .max(1)
                .try_into()
                .unwrap_or(i32::MAX)
        };
        loop {
            let result = unsafe { libc::poll(&mut pollfd, 1, timeout_ms) };
            if result < 0 {
                let error = std::io::Error::last_os_error();
                if error.kind() == std::io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(HidppError::Io(error.to_string()));
            }
            if result == 0 {
                return Ok(false);
            }
            if pollfd.revents & libc::POLLIN != 0 {
                return Ok(true);
            }
            if pollfd.revents & (libc::POLLERR | libc::POLLHUP | libc::POLLNVAL) != 0 {
                return Err(HidppError::Io("hidraw device disconnected".to_string()));
            }
            return Ok(false);
        }
    }

    fn read_raw(&self) -> Result<Vec<u8>, HidppError> {
        let mut buffer = [0_u8; 64];
        loop {
            let count = unsafe {
                libc::read(
                    self.fd(),
                    buffer.as_mut_ptr().cast::<c_void>(),
                    buffer.len(),
                )
            };
            if count < 0 {
                let error = std::io::Error::last_os_error();
                if error.kind() == std::io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(HidppError::Io(error.to_string()));
            }
            if count == 0 {
                return Err(HidppError::Io(
                    "hidraw device returned end of file".to_string(),
                ));
            }
            return Ok(buffer[..count as usize].to_vec());
        }
    }

    fn write_frame(&self, frame: &[u8]) -> Result<(), HidppError> {
        let mut written = 0;
        while written < frame.len() {
            let count = unsafe {
                libc::write(
                    self.fd(),
                    frame[written..].as_ptr().cast::<c_void>(),
                    frame.len() - written,
                )
            };
            if count < 0 {
                let error = std::io::Error::last_os_error();
                if error.kind() == std::io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(HidppError::Io(error.to_string()));
            }
            if count == 0 {
                return Err(HidppError::Io(
                    "hidraw device accepted zero bytes".to_string(),
                ));
            }
            written += count as usize;
        }
        Ok(())
    }

    fn read_frame(&self, timeout: Duration) -> Result<Option<Frame>, HidppError> {
        let deadline = Instant::now() + timeout;
        loop {
            let remaining = if timeout.is_zero() {
                Duration::ZERO
            } else {
                let remaining = deadline.saturating_duration_since(Instant::now());
                if remaining.is_zero() {
                    return Ok(None);
                }
                remaining
            };
            if !self.poll_readable(remaining)? {
                return Ok(None);
            }
            let raw = self.read_raw()?;
            if let Some(frame) = Frame::parse(&raw) {
                return Ok(Some(frame));
            }
            if timeout.is_zero() {
                continue;
            }
        }
    }

    fn drain_input(&self) -> Result<(), HidppError> {
        while self.read_frame(Duration::ZERO)?.is_some() {}
        Ok(())
    }

    fn wait_for_frame(&self, timeout: Duration) -> Result<Option<Frame>, HidppError> {
        self.read_frame(timeout)
    }
}

impl Transport for HidppConnection {
    fn request(
        &mut self,
        device: u8,
        code: u16,
        params: &[u8],
        long: bool,
        timeout: Duration,
    ) -> Result<Vec<u8>, HidppError> {
        let frame =
            build_request_frame(device, code, params, long).map_err(HidppError::InvalidResponse)?;
        self.drain_input()?;
        self.write_frame(&frame)?;
        let deadline = Instant::now() + timeout;
        loop {
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                return Err(HidppError::Timeout);
            }
            let Some(frame) = self.read_frame(remaining)? else {
                return Err(HidppError::Timeout);
            };
            match classify_reply(&frame, device, code) {
                Reply::Data(data) => return Ok(data),
                Reply::Hidpp10Error(error) => return Err(HidppError::Protocol(error)),
                Reply::Hidpp20Error(error) => return Err(HidppError::Feature(error)),
                Reply::NotForUs => {}
            }
        }
    }
}

fn parse_hid_id(uevent: &str) -> Option<(u16, u16)> {
    let line = uevent
        .lines()
        .find_map(|line| line.strip_prefix("HID_ID="))?;
    let mut fields = line.trim().split(':');
    let _bus = u32::from_str_radix(fields.next()?, 16).ok()?;
    let vendor = u32::from_str_radix(fields.next()?, 16).ok()?;
    let product = u32::from_str_radix(fields.next()?, 16).ok()?;
    Some((vendor as u16, product as u16))
}

fn is_hidpp_receiver_descriptor(descriptor: &[u8]) -> bool {
    let vendor_page = descriptor
        .windows(3)
        .any(|window| window[0] == 0x06 && u16::from_le_bytes([window[1], window[2]]) == 0xff00);
    let report_id = |id: u8| {
        descriptor
            .windows(2)
            .any(|window| window[0] == 0x85 && window[1] == id)
    };
    vendor_page && report_id(HIDPP_SHORT_REPORT_ID) && report_id(HIDPP_LONG_REPORT_ID)
}

fn receiver_candidates() -> Result<Vec<PathBuf>, String> {
    receiver_candidates_in(Path::new(HIDRAW_SYSFS_DIR))
}

fn receiver_candidates_in(root: &Path) -> Result<Vec<PathBuf>, String> {
    let entries = match fs::read_dir(root) {
        Ok(entries) => entries,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(error) => return Err(format!("could not read {}: {error}", root.display())),
    };
    let mut candidates = Vec::new();
    for entry in entries.filter_map(Result::ok) {
        let sysfs_path = entry.path();
        let Ok(uevent) = fs::read_to_string(sysfs_path.join("device/uevent")) else {
            continue;
        };
        let Some((vendor, _product)) = parse_hid_id(&uevent) else {
            continue;
        };
        if vendor != LOGITECH_VENDOR_ID {
            continue;
        }
        let Ok(descriptor) = fs::read(sysfs_path.join("device/report_descriptor")) else {
            continue;
        };
        if !is_hidpp_receiver_descriptor(&descriptor) {
            continue;
        }
        candidates.push(Path::new(HIDRAW_DEVICE_DIR).join(entry.file_name()));
    }
    candidates.sort();
    Ok(candidates)
}

struct OpenReceiverError {
    path: PathBuf,
    source: std::io::Error,
}

impl OpenReceiverError {
    fn is_permission_denied(&self) -> bool {
        self.source.kind() == std::io::ErrorKind::PermissionDenied
    }
}

impl std::fmt::Display for OpenReceiverError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "could not open {}: {}", self.path.display(), self.source)
    }
}

fn open_receiver(path: &Path) -> Result<HidppConnection, OpenReceiverError> {
    let file = OpenOptions::new()
        .read(true)
        .write(true)
        .open(path)
        .map_err(|source| OpenReceiverError {
            path: path.to_path_buf(),
            source,
        })?;
    Ok(HidppConnection::new(file))
}

fn normalized_udev_rule(text: &str) -> Vec<&str> {
    text.lines()
        .map(str::trim)
        .filter(|line| !line.is_empty() && !line.starts_with('#'))
        .collect()
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum RuleStatus {
    Current,
    Missing,
    Outdated,
}

fn udev_rule_status(rules_dir: &Path) -> Result<RuleStatus, String> {
    let path = rules_dir.join(UDEV_RULE_FILENAME);
    match fs::read_to_string(&path) {
        Ok(content) => {
            if normalized_udev_rule(&content) == normalized_udev_rule(UDEV_RULE) {
                Ok(RuleStatus::Current)
            } else {
                Ok(RuleStatus::Outdated)
            }
        }
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(RuleStatus::Missing),
        Err(error) => Err(format!("could not read {}: {error}", path.display())),
    }
}

fn write_udev_rule(rules_dir: &Path) -> Result<PathBuf, String> {
    fs::create_dir_all(rules_dir)
        .map_err(|error| format!("could not create {}: {error}", rules_dir.display()))?;
    let destination = rules_dir.join(UDEV_RULE_FILENAME);
    let temporary = rules_dir.join(format!(
        ".{UDEV_RULE_FILENAME}.tmp.{}.{}",
        std::process::id(),
        ASKPASS_COUNTER.fetch_add(1, Ordering::Relaxed)
    ));
    let result = (|| -> Result<(), String> {
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temporary)
            .map_err(|error| format!("could not create {}: {error}", temporary.display()))?;
        file.write_all(UDEV_RULE.as_bytes())
            .map_err(|error| format!("could not write {}: {error}", temporary.display()))?;
        file.sync_all()
            .map_err(|error| format!("could not sync {}: {error}", temporary.display()))?;
        fs::set_permissions(&temporary, fs::Permissions::from_mode(0o644))
            .map_err(|error| format!("could not chmod {}: {error}", temporary.display()))?;
        fs::rename(&temporary, &destination).map_err(|error| {
            format!(
                "could not install {} as {}: {error}",
                temporary.display(),
                destination.display()
            )
        })?;
        if let Ok(directory) = File::open(rules_dir) {
            let _ = directory.sync_all();
        }
        Ok(())
    })();
    if result.is_err() {
        let _ = fs::remove_file(&temporary);
    }
    result.map(|()| destination)
}

fn install_udev_rule(rules_dir: &Path) -> Result<bool, String> {
    if udev_rule_status(rules_dir)? == RuleStatus::Current {
        return Ok(false);
    }
    write_udev_rule(rules_dir)?;
    Ok(true)
}

fn run_udevadm(args: &[&str]) -> Result<(), String> {
    let output = Command::new("udevadm")
        .args(args)
        .output()
        .map_err(|error| format!("could not run udevadm {}: {error}", args.join(" ")))?;
    if output.status.success() {
        return Ok(());
    }
    let stderr = String::from_utf8_lossy(&output.stderr).trim().to_string();
    let stdout = String::from_utf8_lossy(&output.stdout).trim().to_string();
    let detail = if !stderr.is_empty() { stderr } else { stdout };
    Err(format!(
        "udevadm {} failed ({}): {detail}",
        args.join(" "),
        output.status
    ))
}

fn reload_hidraw_udev() -> Result<(), String> {
    run_udevadm(&["control", "--reload-rules"])?;
    run_udevadm(&["trigger", "--subsystem-match=hidraw", "--action=add"])?;
    run_udevadm(&["settle", "--timeout=5"])?;
    Ok(())
}

#[derive(Debug, PartialEq, Eq)]
enum ElevationFailure {
    Cancelled(String),
    Unavailable(String),
    Failed(String),
}

impl std::fmt::Display for ElevationFailure {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Cancelled(message) | Self::Unavailable(message) | Self::Failed(message) => {
                write!(f, "{message}")
            }
        }
    }
}

fn command_exists(name: &str) -> bool {
    let Some(paths) = std::env::var_os("PATH") else {
        return false;
    };
    std::env::split_paths(&paths).any(|directory| directory.join(name).is_file())
}

fn has_askpass_program() -> bool {
    ["kdialog", "ksshaskpass", "ssh-askpass", "zenity"]
        .iter()
        .any(|program| command_exists(program))
}

fn service_gui_environment() -> Vec<(String, String)> {
    const KEYS: [&str; 7] = [
        "DISPLAY",
        "WAYLAND_DISPLAY",
        "XAUTHORITY",
        "DBUS_SESSION_BUS_ADDRESS",
        "XDG_RUNTIME_DIR",
        "XDG_CURRENT_DESKTOP",
        "KDE_FULL_SESSION",
    ];
    let Ok(output) = Command::new("systemctl")
        .args(["--user", "show-environment"])
        .output()
    else {
        return Vec::new();
    };
    if !output.status.success() {
        return Vec::new();
    }
    String::from_utf8_lossy(&output.stdout)
        .lines()
        .filter_map(|line| {
            let (key, value) = line.split_once('=')?;
            KEYS.contains(&key).then(|| (key.to_string(), value.to_string()))
        })
        .collect()
}

fn inherit_gui_environment(command: &mut Command) {
    let missing_display =
        std::env::var_os("DISPLAY").is_none() && std::env::var_os("WAYLAND_DISPLAY").is_none();
    let missing_bus = std::env::var_os("DBUS_SESSION_BUS_ADDRESS").is_none();
    if !missing_display && !missing_bus {
        return;
    }
    for (key, value) in service_gui_environment() {
        if std::env::var_os(&key).is_none() {
            command.env(key, value);
        }
    }
}

fn wait_for_child(
    mut child: Child,
    timeout: Duration,
) -> Result<(std::process::ExitStatus, String), String> {
    let deadline = Instant::now() + timeout;
    let status = loop {
        match child.try_wait() {
            Ok(Some(status)) => break status,
            Ok(None) => {
                if Instant::now() >= deadline {
                    let _ = child.kill();
                    let _ = child.wait();
                    return Err(format!(
                        "timed out after {}s waiting for administrator approval",
                        timeout.as_secs()
                    ));
                }
                thread::sleep(Duration::from_millis(100));
            }
            Err(error) => {
                return Err(format!("could not wait for elevation helper: {error}"));
            }
        }
    };
    let mut stderr = String::new();
    if let Some(pipe) = child.stderr.take() {
        let _ = pipe.take(8192).read_to_string(&mut stderr);
    }
    Ok((status, stderr.trim().to_string()))
}

fn run_pkexec(executable: &Path) -> Result<(), ElevationFailure> {
    let mut command = Command::new("pkexec");
    command
        .arg(executable)
        .args(["logitech", "apply-udev-rule"]);
    inherit_gui_environment(&mut command);
    command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::piped());
    let child = command.spawn().map_err(|error| {
        if error.kind() == std::io::ErrorKind::NotFound {
            ElevationFailure::Unavailable("pkexec is not installed".to_string())
        } else {
            ElevationFailure::Failed(format!("could not run pkexec: {error}"))
        }
    })?;
    let (status, stderr) =
        wait_for_child(child, ELEVATION_TIMEOUT).map_err(ElevationFailure::Failed)?;
    if status.success() {
        return Ok(());
    }
    let lower = stderr.to_ascii_lowercase();
    if status.code() == Some(126) || lower.contains("dismissed") || lower.contains("cancel") {
        return Err(ElevationFailure::Cancelled(if stderr.is_empty() {
            "authentication dialog was dismissed".to_string()
        } else {
            stderr
        }));
    }
    if status.code() == Some(127) && lower.contains("authentication agent") {
        return Err(ElevationFailure::Unavailable(if stderr.is_empty() {
            "no polkit authentication agent is available".to_string()
        } else {
            stderr
        }));
    }
    Err(ElevationFailure::Failed(if stderr.is_empty() {
        format!("pkexec exited with {status}")
    } else {
        stderr
    }))
}

struct AskpassScript(PathBuf);

impl Drop for AskpassScript {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.0);
    }
}

fn write_askpass_script() -> Result<AskpassScript, ElevationFailure> {
    const SCRIPT: &str = "#!/bin/sh\n\
if command -v kdialog >/dev/null 2>&1; then\n\
    exec kdialog --title \"watchers Logitech setup\" --password \"watchers needs administrator access to install its Logitech hidraw udev rule\"\n\
fi\n\
if command -v ksshaskpass >/dev/null 2>&1; then\n\
    exec ksshaskpass \"$1\"\n\
fi\n\
if command -v ssh-askpass >/dev/null 2>&1; then\n\
    exec ssh-askpass \"$1\"\n\
fi\n\
if command -v zenity >/dev/null 2>&1; then\n\
    exec zenity --password --title=\"watchers Logitech setup\"\n\
fi\n\
exit 1\n";
    let directory = std::env::var_os("XDG_RUNTIME_DIR")
        .map(PathBuf::from)
        .filter(|path| path.is_dir())
        .unwrap_or_else(std::env::temp_dir);
    for _ in 0..8 {
        let path = directory.join(format!(
            "watchers-askpass-{}-{}.sh",
            std::process::id(),
            ASKPASS_COUNTER.fetch_add(1, Ordering::Relaxed)
        ));
        let mut file = match OpenOptions::new().write(true).create_new(true).open(&path) {
            Ok(file) => file,
            Err(error) if error.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(error) => {
                return Err(ElevationFailure::Failed(format!(
                    "could not create askpass helper {}: {error}",
                    path.display()
                )));
            }
        };
        let write_result = file
            .write_all(SCRIPT.as_bytes())
            .and_then(|()| file.sync_all())
            .and_then(|()| fs::set_permissions(&path, fs::Permissions::from_mode(0o700)));
        if let Err(error) = write_result {
            let _ = fs::remove_file(&path);
            return Err(ElevationFailure::Failed(format!(
                "could not write askpass helper {}: {error}",
                path.display()
            )));
        }
        return Ok(AskpassScript(path));
    }
    Err(ElevationFailure::Failed(
        "could not allocate a unique askpass helper".to_string(),
    ))
}

fn run_sudo_askpass(executable: &Path) -> Result<(), ElevationFailure> {
    let askpass = write_askpass_script()?;
    let mut command = Command::new("sudo");
    command
        .arg("-A")
        .arg("--")
        .arg(executable)
        .args(["logitech", "apply-udev-rule"]);
    command.env("SUDO_ASKPASS", &askpass.0);
    inherit_gui_environment(&mut command);
    command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::piped());
    let child = command.spawn().map_err(|error| {
        if error.kind() == std::io::ErrorKind::NotFound {
            ElevationFailure::Unavailable("sudo is not installed".to_string())
        } else {
            ElevationFailure::Failed(format!("could not run sudo: {error}"))
        }
    })?;
    let (status, stderr) =
        wait_for_child(child, ELEVATION_TIMEOUT).map_err(ElevationFailure::Failed)?;
    drop(askpass);
    if status.success() {
        return Ok(());
    }
    let lower = stderr.to_ascii_lowercase();
    let detail = if stderr.is_empty() {
        format!("sudo exited with {status}")
    } else {
        stderr
    };
    if lower.contains("no password was provided")
        || lower.contains("a terminal is required")
        || lower.contains("dismiss")
        || lower.contains("cancel")
    {
        Err(ElevationFailure::Cancelled(detail))
    } else {
        Err(ElevationFailure::Failed(format!("sudo failed: {detail}")))
    }
}

fn elevate_apply_udev_rule() -> Result<(), ElevationFailure> {
    let executable = std::env::current_exe().map_err(|error| {
        ElevationFailure::Failed(format!("could not resolve watchers executable: {error}"))
    })?;
    match run_pkexec(&executable) {
        Err(ElevationFailure::Unavailable(pkexec_reason)) => {
            if command_exists("sudo") && has_askpass_program() {
                match run_sudo_askpass(&executable) {
                    Err(ElevationFailure::Unavailable(sudo_reason)) => {
                        Err(ElevationFailure::Unavailable(format!(
                            "{pkexec_reason}; {sudo_reason}"
                        )))
                    }
                    other => other,
                }
            } else {
                Err(ElevationFailure::Unavailable(format!(
                    "{pkexec_reason}; sudo askpass needs sudo plus kdialog, zenity, ksshaskpass or ssh-askpass"
                )))
            }
        }
        other => other,
    }
}

fn apply_udev_rule_command() -> i32 {
    if unsafe { libc::geteuid() } != 0 {
        eprintln!(
            "watchers logitech: apply-udev-rule must run as root; watchers requests approval automatically"
        );
        return 1;
    }
    let rules_dir = Path::new(UDEV_RULES_DIR);
    match install_udev_rule(rules_dir) {
        Ok(changed) => {
            if let Err(error) = reload_hidraw_udev() {
                eprintln!("watchers logitech: could not reload udev rules: {error}");
                return 1;
            }
            let path = rules_dir.join(UDEV_RULE_FILENAME);
            if changed {
                println!("watchers logitech: installed {}", path.display());
            } else {
                println!("watchers logitech: verified {}", path.display());
            }
            0
        }
        Err(error) => {
            eprintln!("watchers logitech: could not install udev rule: {error}");
            1
        }
    }
}

fn receiver_read_register<T: Transport>(
    transport: &mut T,
    register: u16,
) -> Result<Vec<u8>, HidppError> {
    let code = 0x8100 | (register & 0x02ff);
    transport.request(
        DEVICE_INDEX_RECEIVER,
        code,
        &[],
        false,
        RECEIVER_REQUEST_TIMEOUT,
    )
}

fn receiver_write_register<T: Transport>(
    transport: &mut T,
    register: u16,
    params: &[u8],
) -> Result<Vec<u8>, HidppError> {
    let code = 0x8000 | (register & 0x02ff);
    transport.request(
        DEVICE_INDEX_RECEIVER,
        code,
        params,
        false,
        RECEIVER_REQUEST_TIMEOUT,
    )
}

fn parse_notification_flags(data: &[u8]) -> Option<u32> {
    if data.len() < 3 {
        return None;
    }
    Some(((data[0] as u32) << 16) | ((data[1] as u32) << 8) | data[2] as u32)
}

fn configure_receiver_notifications<T: Transport>(transport: &mut T) -> Result<(), HidppError> {
    let current = receiver_read_register(transport, REGISTER_NOTIFICATIONS)
        .ok()
        .and_then(|data| parse_notification_flags(&data))
        .unwrap_or(0);
    let flags = current | NOTIFICATION_FLAGS;
    receiver_write_register(
        transport,
        REGISTER_NOTIFICATIONS,
        &[(flags >> 16) as u8, (flags >> 8) as u8, flags as u8],
    )?;
    receiver_write_register(
        transport,
        REGISTER_RECEIVER_CONNECTION,
        &[TRIGGER_LINK_NOTIFICATIONS],
    )?;
    Ok(())
}

fn next_ping_mark() -> u8 {
    PING_COUNTER.fetch_add(1, Ordering::Relaxed)
}

enum PingOutcome {
    Online { major: u8, _minor: u8 },
    Absent,
    Unreachable,
    Io(HidppError),
}

fn ping_with<T: Transport>(transport: &mut T, device: u8, mark: u8) -> PingOutcome {
    let code = peripheral_code(ROOT_FEATURE_INDEX, FUNCTION_PING);
    match transport.request(device, code, &[0, 0, mark], false, PING_TIMEOUT) {
        Ok(data) if data.len() >= 3 && data[2] == mark => PingOutcome::Online {
            major: data[0],
            _minor: data[1],
        },
        Ok(_) => PingOutcome::Unreachable,
        Err(HidppError::Protocol(0x01)) => PingOutcome::Online {
            major: 1,
            _minor: 0,
        },
        Err(HidppError::Protocol(0x08)) => PingOutcome::Absent,
        Err(HidppError::Protocol(0x04))
        | Err(HidppError::Protocol(0x09))
        | Err(HidppError::Timeout) => PingOutcome::Unreachable,
        Err(HidppError::Io(message)) => PingOutcome::Io(HidppError::Io(message)),
        Err(HidppError::Protocol(_))
        | Err(HidppError::Feature(_))
        | Err(HidppError::InvalidResponse(_)) => PingOutcome::Unreachable,
    }
}

fn ping<T: Transport>(transport: &mut T, device: u8) -> PingOutcome {
    ping_with(transport, device, next_ping_mark())
}

fn get_feature_index<T: Transport>(
    transport: &mut T,
    device: u8,
    feature_id: u16,
) -> Result<Option<u8>, HidppError> {
    let code = peripheral_code(ROOT_FEATURE_INDEX, 0x00);
    let data = transport.request(
        device,
        code,
        &feature_id.to_be_bytes(),
        true,
        DEVICE_REQUEST_TIMEOUT,
    )?;
    let index = data.first().copied().unwrap_or(0);
    Ok((index != 0).then_some(index))
}

fn feature_request<T: Transport>(
    transport: &mut T,
    device: u8,
    feature_index: u8,
    function: u8,
    params: &[u8],
) -> Result<Vec<u8>, HidppError> {
    let code = peripheral_code(feature_index, function);
    transport.request(device, code, params, true, DEVICE_REQUEST_TIMEOUT)
}

fn read_device_name<T: Transport>(
    transport: &mut T,
    device: u8,
) -> Result<Option<String>, HidppError> {
    let Some(feature_index) = get_feature_index(transport, device, FEATURE_DEVICE_NAME)? else {
        return Ok(None);
    };
    let length = feature_request(
        transport,
        device,
        feature_index,
        FUNCTION_GET_COUNT_OR_LENGTH,
        &[],
    )?
    .first()
    .copied()
    .unwrap_or(0) as usize;
    if length == 0 || length > 128 {
        return Ok(None);
    }
    let mut name = Vec::with_capacity(length);
    while name.len() < length {
        let offset = name.len() as u8;
        let chunk = feature_request(
            transport,
            device,
            feature_index,
            FUNCTION_GET_NAME_OR_BATTERY,
            &[offset],
        )?;
        if chunk.is_empty() {
            return Ok(None);
        }
        let remaining = length - name.len();
        name.extend_from_slice(&chunk[..chunk.len().min(remaining)]);
    }
    let name = String::from_utf8_lossy(&name)
        .trim_matches('\0')
        .trim()
        .to_string();
    Ok((!name.is_empty()).then_some(name))
}

fn parse_unified_battery(data: &[u8]) -> Option<u32> {
    if data.len() < 2 {
        return None;
    }
    let discharge = data[0];
    let level = data[1];
    let percentage = if discharge != 0 {
        discharge as u32
    } else {
        match level {
            8 => 90,
            4 => 50,
            2 => 20,
            1 => 5,
            _ => 0,
        }
    };
    Some(percentage.min(100))
}

fn read_unified_battery<T: Transport>(
    transport: &mut T,
    device: u8,
) -> Result<Option<u32>, HidppError> {
    let Some(feature_index) = get_feature_index(transport, device, FEATURE_UNIFIED_BATTERY)? else {
        return Ok(None);
    };
    let data = feature_request(
        transport,
        device,
        feature_index,
        FUNCTION_GET_NAME_OR_BATTERY,
        &[],
    )?;
    parse_unified_battery(&data)
        .map(Some)
        .ok_or_else(|| HidppError::InvalidResponse("short unified battery response".to_string()))
}

fn read_onboard_state<T: Transport>(
    transport: &mut T,
    device: u8,
    feature_index: u8,
) -> Result<OnboardState, HidppError> {
    let data = feature_request(
        transport,
        device,
        feature_index,
        FUNCTION_GET_ONBOARD_MODE,
        &[],
    )?;
    let mode = data
        .first()
        .copied()
        .ok_or_else(|| HidppError::InvalidResponse("empty onboard mode response".to_string()))?;
    Ok(OnboardState::from_mode(mode))
}

fn ensure_onboard_profiles_host<T: Transport>(
    transport: &mut T,
    device: u8,
) -> Result<OnboardCheck, HidppError> {
    let Some(feature_index) = get_feature_index(transport, device, FEATURE_ONBOARD_PROFILES)?
    else {
        return Ok(OnboardCheck {
            state: OnboardState::Unsupported,
            changed: false,
        });
    };
    let current = read_onboard_state(transport, device, feature_index)?;
    if current.is_disabled() {
        return Ok(OnboardCheck {
            state: current,
            changed: false,
        });
    }
    feature_request(
        transport,
        device,
        feature_index,
        FUNCTION_SET_ONBOARD_MODE,
        &[ONBOARD_MODE_HOST],
    )?;
    let after = read_onboard_state(transport, device, feature_index)?;
    if !after.is_disabled() {
        return Err(HidppError::InvalidResponse(format!(
            "onboard profiles still enabled after disabling ({after:?})"
        )));
    }
    Ok(OnboardCheck {
        state: after,
        changed: true,
    })
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum RgbSetting {
    Static { r: u8, g: u8, b: u8, alpha: u8 },
    Off,
    Default,
}

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq, Eq)]
#[serde(tag = "mode", rename_all = "snake_case")]
enum StoredRgbConfig {
    Static { color: String },
    Off,
}

impl RgbSetting {
    fn parse(raw: &str) -> Result<Self, String> {
        let trimmed = raw.trim();
        if trimmed.eq_ignore_ascii_case("off") {
            return Ok(Self::Off);
        }
        if trimmed.eq_ignore_ascii_case("default") || trimmed.eq_ignore_ascii_case("release") {
            return Ok(Self::Default);
        }
        let hex = trimmed.strip_prefix('#').unwrap_or(trimmed);
        match hex.len() {
            6 => {
                let r = u8::from_str_radix(&hex[0..2], 16)
                    .map_err(|_| format!("invalid hex color '{raw}'"))?;
                let g = u8::from_str_radix(&hex[2..4], 16)
                    .map_err(|_| format!("invalid hex color '{raw}'"))?;
                let b = u8::from_str_radix(&hex[4..6], 16)
                    .map_err(|_| format!("invalid hex color '{raw}'"))?;
                Ok(Self::Static {
                    r,
                    g,
                    b,
                    alpha: 0xff,
                })
            }
            8 => {
                let r = u8::from_str_radix(&hex[0..2], 16)
                    .map_err(|_| format!("invalid hex color '{raw}'"))?;
                let g = u8::from_str_radix(&hex[2..4], 16)
                    .map_err(|_| format!("invalid hex color '{raw}'"))?;
                let b = u8::from_str_radix(&hex[4..6], 16)
                    .map_err(|_| format!("invalid hex color '{raw}'"))?;
                let alpha = u8::from_str_radix(&hex[6..8], 16)
                    .map_err(|_| format!("invalid hex color '{raw}'"))?;
                Ok(Self::Static { r, g, b, alpha })
            }
            _ => Err(format!(
                "invalid RGB value '{raw}' (expected RRGGBB, RRGGBBAA, off, or default)"
            )),
        }
    }

    fn effective_rgb(self) -> Option<(u8, u8, u8)> {
        match self {
            Self::Static { r, g, b, alpha } => {
                let scale = |channel: u8| -> u8 {
                    ((u16::from(channel) * u16::from(alpha) + 127) / 255) as u8
                };
                let rgb = (scale(r), scale(g), scale(b));
                (rgb != (0, 0, 0)).then_some(rgb)
            }
            Self::Off | Self::Default => None,
        }
    }

    fn describe(self) -> String {
        match self {
            Self::Static { r, g, b, alpha } => {
                if let Some((er, eg, eb)) = self.effective_rgb() {
                    if alpha == 0xff {
                        format!("#{r:02X}{g:02X}{b:02X}")
                    } else {
                        format!(
                            "#{r:02X}{g:02X}{b:02X}{alpha:02X} (effective #{er:02X}{eg:02X}{eb:02X})"
                        )
                    }
                } else {
                    format!("#{r:02X}{g:02X}{b:02X}{alpha:02X} (off)")
                }
            }
            Self::Off => "off".to_string(),
            Self::Default => "default (device controlled)".to_string(),
        }
    }
}

fn rgb_config_path() -> PathBuf {
    if let Ok(path) = std::env::var("WATCHERS_LOGITECH_RGB_FILE") {
        if !path.is_empty() {
            return PathBuf::from(path);
        }
    }
    let base = std::env::var_os("XDG_CONFIG_HOME")
        .filter(|dir| !dir.is_empty())
        .map(PathBuf::from)
        .or_else(|| {
            std::env::var_os("HOME")
                .filter(|home| !home.is_empty())
                .map(|home| PathBuf::from(home).join(".config"))
        })
        .unwrap_or_else(|| PathBuf::from(".config"));
    base.join("watchers").join(RGB_CONFIG_FILE)
}

fn load_rgb_setting_at(path: &Path) -> Result<Option<RgbSetting>, String> {
    let text = match fs::read_to_string(path) {
        Ok(text) => text,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(format!("could not read {}: {error}", path.display())),
    };
    let stored: StoredRgbConfig = serde_json::from_str(&text)
        .map_err(|error| format!("invalid {}: {error}", path.display()))?;
    match stored {
        StoredRgbConfig::Off => Ok(Some(RgbSetting::Off)),
        StoredRgbConfig::Static { color } => RgbSetting::parse(&color).map(Some),
    }
}

fn save_rgb_setting_at(path: &Path, setting: RgbSetting) -> Result<(), String> {
    if setting == RgbSetting::Default {
        match fs::remove_file(path) {
            Ok(()) => return Ok(()),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(()),
            Err(error) => return Err(format!("could not remove {}: {error}", path.display())),
        }
    }
    let stored = match setting {
        RgbSetting::Static { r, g, b, alpha } => StoredRgbConfig::Static {
            color: if alpha == 0xff {
                format!("#{r:02X}{g:02X}{b:02X}")
            } else {
                format!("#{r:02X}{g:02X}{b:02X}{alpha:02X}")
            },
        },
        RgbSetting::Off => StoredRgbConfig::Off,
        RgbSetting::Default => unreachable!(),
    };
    let parent = path
        .parent()
        .ok_or_else(|| format!("{} has no parent directory", path.display()))?;
    fs::create_dir_all(parent)
        .map_err(|error| format!("could not create {}: {error}", parent.display()))?;
    let mut bytes = serde_json::to_vec_pretty(&stored)
        .map_err(|error| format!("could not encode RGB config: {error}"))?;
    bytes.push(b'\n');
    let temporary = parent.join(format!(
        ".{RGB_CONFIG_FILE}.tmp.{}.{}",
        std::process::id(),
        ASKPASS_COUNTER.fetch_add(1, Ordering::Relaxed)
    ));
    let write_res = (|| -> Result<(), String> {
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temporary)
            .map_err(|error| format!("could not create {}: {error}", temporary.display()))?;
        file.write_all(&bytes)
            .and_then(|()| file.sync_all())
            .map_err(|error| format!("could not write {}: {error}", temporary.display()))?;
        fs::set_permissions(&temporary, fs::Permissions::from_mode(0o644))
            .map_err(|error| format!("could not chmod {}: {error}", temporary.display()))?;
        fs::rename(&temporary, path)
            .map_err(|error| format!("could not save {}: {error}", path.display()))
    })();
    if write_res.is_err() {
        let _ = fs::remove_file(&temporary);
    }
    write_res
}

struct RgbClusterEffects {
    cluster: u8,
    disabled_index: u8,
    static_index: u8,
}

fn discover_rgb_clusters<T: Transport>(
    transport: &mut T,
    device: u8,
    feature_index: u8,
) -> Result<Vec<RgbClusterEffects>, HidppError> {
    let info = feature_request(
        transport,
        device,
        feature_index,
        FUNCTION_RGB_GET_INFO,
        &[0xff, 0xff, 0x00],
    )?;
    let cluster_count = info.get(2).copied().unwrap_or(1).clamp(1, 8);
    let mut clusters = Vec::with_capacity(cluster_count as usize);

    for cluster in 0..cluster_count {
        let cluster_info = feature_request(
            transport,
            device,
            feature_index,
            FUNCTION_RGB_GET_INFO,
            &[cluster, 0xff, 0x00],
        )?;
        let effect_count = cluster_info.get(4).copied().unwrap_or(0).min(32);
        let mut disabled_index = None;
        let mut static_index = None;
        for idx in 0..effect_count {
            let effect_info = feature_request(
                transport,
                device,
                feature_index,
                FUNCTION_RGB_GET_INFO,
                &[cluster, idx, 0x00],
            )?;
            if effect_info.len() >= 4 {
                let effect_id = u16::from_be_bytes([effect_info[2], effect_info[3]]);
                match effect_id {
                    RGB_EFFECT_DISABLED => {
                        disabled_index.get_or_insert(idx);
                    }
                    RGB_EFFECT_STATIC => {
                        static_index.get_or_insert(idx);
                    }
                    _ => {}
                }
            }
        }
        clusters.push(RgbClusterEffects {
            cluster,
            disabled_index: disabled_index.unwrap_or(0),
            static_index: static_index.unwrap_or(1),
        });
    }
    Ok(clusters)
}

fn apply_rgb_setting<T: Transport>(
    transport: &mut T,
    device: u8,
    setting: RgbSetting,
) -> Result<Option<String>, HidppError> {
    let Some(feature_index) = get_feature_index(transport, device, FEATURE_RGB_EFFECTS)? else {
        return Ok(None);
    };

    if setting == RgbSetting::Default {
        feature_request(
            transport,
            device,
            feature_index,
            FUNCTION_RGB_SET_SW_CONTROL,
            &[0x01, RGB_CONTROL_DEVICE, 0x00],
        )?;
        return Ok(Some(setting.describe()));
    }

    let clusters = discover_rgb_clusters(transport, device, feature_index)?;
    feature_request(
        transport,
        device,
        feature_index,
        FUNCTION_RGB_SET_SW_CONTROL,
        &[0x01, RGB_CONTROL_SOFTWARE, RGB_CONTROL_FLAGS],
    )?;

    for cluster in clusters {
        let mut params = [0_u8; 13];
        params[0] = cluster.cluster;
        if let Some((r, g, b)) = setting.effective_rgb() {
            params[1] = cluster.static_index;
            params[2] = r;
            params[3] = g;
            params[4] = b;
        } else {
            params[1] = cluster.disabled_index;
        }
        params[12] = 0x01;
        feature_request(
            transport,
            device,
            feature_index,
            FUNCTION_RGB_SET_EFFECT,
            &params,
        )?;
    }

    Ok(Some(setting.describe()))
}

fn is_g502_family(model: &str) -> bool {
    model.trim().to_ascii_lowercase().starts_with("g502")
}

fn notification_requests_refresh(frame: &Frame) -> bool {
    if frame.report_id != HIDPP_SHORT_REPORT_ID && frame.report_id != HIDPP_LONG_REPORT_ID {
        return false;
    }
    let Some(&sub_id) = frame.data.first() else {
        return false;
    };
    if sub_id & 0x80 != 0 {
        return false;
    }
    let address = frame.data.get(1).copied().unwrap_or(0);
    if sub_id == 0 && address & 0x0f == 0 {
        // HID++ no-op notification.
        return false;
    }
    if matches!(
        sub_id,
        NOTIFICATION_CONNECT_DISCONNECT
            | NOTIFICATION_DJ_PAIRING
            | NOTIFICATION_CONNECTED
            | NOTIFICATION_POWER
            | NOTIFICATION_BATTERY_STATUS
            | NOTIFICATION_BATTERY_CHARGE
    ) {
        return true;
    }
    // HID++ 2.0 feature notifications use software ID 0 in the address/function byte.
    address & 0x0f == 0
}

#[derive(Default)]
struct ScanOutcome {
    batteries: Vec<LogitechBattery>,
    targets: Vec<TargetStatus>,
    errors: Vec<String>,
    unreachable: bool,
    receivers_opened: usize,
}

fn deduplicate_batteries(batteries: &mut Vec<LogitechBattery>) {
    let mut unique: Vec<LogitechBattery> = Vec::new();
    for battery in batteries.drain(..) {
        if let Some(existing) = unique
            .iter_mut()
            .find(|existing| existing.model.eq_ignore_ascii_case(&battery.model))
        {
            *existing = battery;
        } else {
            unique.push(battery);
        }
    }
    *batteries = unique;
}

fn deduplicate_targets(targets: &mut Vec<TargetStatus>) {
    let mut unique: Vec<TargetStatus> = Vec::new();
    for target in targets.drain(..) {
        if let Some(existing) = unique
            .iter_mut()
            .find(|existing| existing.model.eq_ignore_ascii_case(&target.model))
        {
            *existing = target;
        } else {
            unique.push(target);
        }
    }
    *targets = unique;
}

fn scan_connected_devices<T: Transport>(transport: &mut T) -> Result<ScanOutcome, HidppError> {
    let saved_rgb = match load_rgb_setting_at(&rgb_config_path()) {
        Ok(setting) => setting,
        Err(error) => {
            eprintln!("watchers logitech: {error}");
            None
        }
    };
    scan_connected_devices_with_rgb(transport, saved_rgb)
}

fn scan_connected_devices_with_rgb<T: Transport>(
    transport: &mut T,
    rgb_override: Option<RgbSetting>,
) -> Result<ScanOutcome, HidppError> {
    let mut scan = ScanOutcome::default();

    // Direct USB HID++ >= 2.0 devices (e.g. wired G502 X PLUS) answer on 0xff;
    // receivers return HID++ 1.0 on 0xff and pair peripherals on slots 1..=7.
    let mut devices = Vec::new();
    match ping(transport, DEVICE_INDEX_RECEIVER) {
        PingOutcome::Online { major, .. } if major >= 2 => {
            devices.push(DEVICE_INDEX_RECEIVER);
        }
        PingOutcome::Io(err) => return Err(err),
        _ => {
            devices.extend(1..=MAX_DEVICE_INDEX);
        }
    }

    for device in devices {
        if device != DEVICE_INDEX_RECEIVER {
            match ping(transport, device) {
                PingOutcome::Online { major, .. } if major >= 2 => {}
                PingOutcome::Online { .. } | PingOutcome::Absent => continue,
                PingOutcome::Unreachable => {
                    scan.unreachable = true;
                    continue;
                }
                PingOutcome::Io(err) => return Err(err),
            }
        }
        let model = match read_device_name(transport, device) {
            Ok(Some(model)) => model,
            Ok(None) => continue,
            Err(err) if is_io_error(&err) => return Err(err),
            Err(err) => {
                scan.errors.push(format!("device {device} name: {err}"));
                if is_unreachable_error(&err) {
                    scan.unreachable = true;
                }
                continue;
            }
        };
        let percentage = match read_unified_battery(transport, device) {
            Ok(percentage) => percentage,
            Err(err) if is_io_error(&err) => return Err(err),
            Err(err) => {
                scan.errors.push(format!("{model}: battery: {err}"));
                if is_unreachable_error(&err) {
                    scan.unreachable = true;
                    continue;
                }
                None
            }
        };
        if let Some(percentage) = percentage {
            scan.batteries.push(LogitechBattery {
                model: model.clone(),
                percentage,
            });
        }
        if is_g502_family(&model) {
            let onboard = match ensure_onboard_profiles_host(transport, device) {
                Ok(check) => Some(check),
                Err(err) if is_io_error(&err) => return Err(err),
                Err(err) => {
                    let message = err.to_string();
                    scan.errors
                        .push(format!("{model}: onboard profiles: {message}"));
                    if is_unreachable_error(&err) {
                        scan.unreachable = true;
                        continue;
                    }
                    scan.targets.push(TargetStatus {
                        model,
                        percentage,
                        onboard: None,
                        onboard_error: Some(message),
                        rgb_status: None,
                    });
                    continue;
                }
            };
            let rgb_status = if let Some(setting) = rgb_override {
                match apply_rgb_setting(transport, device, setting) {
                    Ok(status) => status,
                    Err(err) if is_io_error(&err) => return Err(err),
                    Err(err) => {
                        scan.errors.push(format!("{model}: rgb: {err}"));
                        if is_unreachable_error(&err) {
                            scan.unreachable = true;
                            continue;
                        }
                        Some(format!("error: {err}"))
                    }
                }
            } else {
                None
            };
            scan.targets.push(TargetStatus {
                model,
                percentage,
                onboard,
                onboard_error: None,
                rgb_status,
            });
        }
    }
    deduplicate_batteries(&mut scan.batteries);
    deduplicate_targets(&mut scan.targets);
    Ok(scan)
}

fn scan_receivers() -> ScanOutcome {
    let mut combined = ScanOutcome::default();
    let paths = match receiver_candidates() {
        Ok(paths) => paths,
        Err(error) => {
            combined.errors.push(error);
            return combined;
        }
    };
    for path in paths {
        let mut connection = match open_receiver(&path) {
            Ok(connection) => connection,
            Err(error) => {
                combined.errors.push(error.to_string());
                continue;
            }
        };
        combined.receivers_opened += 1;
        match scan_connected_devices(&mut connection) {
            Ok(mut scan) => {
                combined.batteries.append(&mut scan.batteries);
                combined.targets.append(&mut scan.targets);
                combined.errors.append(&mut scan.errors);
                combined.unreachable |= scan.unreachable;
            }
            Err(error) => combined.errors.push(format!("{}: {error}", path.display())),
        }
    }
    deduplicate_batteries(&mut combined.batteries);
    deduplicate_targets(&mut combined.targets);
    combined
}

fn lock_io() -> MutexGuard<'static, ()> {
    IO_LOCK.lock().unwrap_or_else(PoisonError::into_inner)
}

fn try_lock_io() -> Option<MutexGuard<'static, ()>> {
    match IO_LOCK.try_lock() {
        Ok(guard) => Some(guard),
        Err(TryLockError::Poisoned(error)) => Some(error.into_inner()),
        Err(TryLockError::WouldBlock) => None,
    }
}

fn snapshot_lock() -> MutexGuard<'static, Snapshot> {
    SNAPSHOT.lock().unwrap_or_else(PoisonError::into_inner)
}

fn merge_snapshot(previous: &Snapshot, scan: &ScanOutcome, now: Instant) -> Snapshot {
    if scan.receivers_opened == 0 {
        return Snapshot {
            updated_at: Some(now),
            last_error: scan.errors.first().cloned(),
            ..Snapshot::new()
        };
    }

    let mut batteries = scan.batteries.clone();
    let mut targets = scan.targets.clone();
    if scan.unreachable {
        // A paired wireless device that is asleep cannot answer HID++ requests.
        // Keep its last reading for as long as the receiver stays connected; a
        // device that is actually absent returns UNKNOWN_DEVICE for its slot,
        // which clears the reading below, and an unplugged receiver clears all.
        for old in &previous.batteries {
            if !batteries
                .iter()
                .any(|battery| battery.model.eq_ignore_ascii_case(&old.model))
            {
                batteries.push(old.clone());
            }
        }
        for old in &previous.targets {
            if !targets
                .iter()
                .any(|target| target.model.eq_ignore_ascii_case(&old.model))
            {
                targets.push(old.clone());
            }
        }
    }
    deduplicate_batteries(&mut batteries);
    deduplicate_targets(&mut targets);
    Snapshot {
        batteries,
        targets,
        updated_at: Some(now),
        last_error: scan.errors.first().cloned(),
    }
}

fn apply_scan_to_snapshot(scan: &ScanOutcome) {
    let now = Instant::now();
    let mut snapshot = snapshot_lock();
    let merged = merge_snapshot(&snapshot, scan, now);
    *snapshot = merged;
}

fn mark_unavailable(error: &str) {
    let mut snapshot = snapshot_lock();
    snapshot.batteries.clear();
    snapshot.targets.clear();
    snapshot.updated_at = Some(Instant::now());
    snapshot.last_error = Some(error.to_string());
}

fn snapshot_is_fresh(snapshot: &Snapshot) -> bool {
    let ttl = if snapshot.batteries.is_empty() {
        EMPTY_CACHE_TTL
    } else {
        CACHE_TTL
    };
    snapshot
        .updated_at
        .is_some_and(|updated_at| updated_at.elapsed() < ttl)
}

pub fn cached_batteries() -> Vec<LogitechBattery> {
    {
        let snapshot = snapshot_lock();
        if snapshot_is_fresh(&snapshot) {
            return snapshot.batteries.clone();
        }
    }
    let Some(_guard) = try_lock_io() else {
        return snapshot_lock().batteries.clone();
    };
    {
        let snapshot = snapshot_lock();
        if snapshot_is_fresh(&snapshot) {
            return snapshot.batteries.clone();
        }
    }
    let scan = scan_receivers();
    apply_scan_to_snapshot(&scan);
    snapshot_lock().batteries.clone()
}

#[derive(Default)]
struct DaemonLog {
    last_error: Option<String>,
    last_summary: Option<String>,
}

impl DaemonLog {
    fn error(&mut self, message: String) {
        if self.last_error.as_deref() != Some(message.as_str()) {
            eprintln!("watchers logitech: {message}");
            self.last_error = Some(message);
        }
    }

    fn clear_error(&mut self) {
        self.last_error = None;
    }

    fn summary(&mut self, scan: &ScanOutcome, path: &Path) {
        let mut parts = Vec::new();
        for target in &scan.targets {
            let percentage = target
                .percentage
                .map(|value| format!("{value}%"))
                .unwrap_or_else(|| "battery unknown".to_string());
            let mut summary = format!(
                "{} {percentage}, {}",
                target.model,
                describe_onboard(target)
            );
            if let Some(rgb) = &target.rgb_status {
                summary.push_str(&format!(", RGB {rgb}"));
            }
            parts.push(summary);
        }
        for battery in &scan.batteries {
            if scan
                .targets
                .iter()
                .any(|target| target.model.eq_ignore_ascii_case(&battery.model))
            {
                continue;
            }
            parts.push(format!("{} {}%", battery.model, battery.percentage));
        }
        if parts.is_empty() {
            parts.push(if scan.unreachable {
                "no reachable Logitech devices (keeping last reading)".to_string()
            } else {
                "no connected Logitech devices".to_string()
            });
        }
        let summary = format!("{}: {}", path.display(), parts.join("; "));
        if self.last_summary.as_deref() != Some(summary.as_str()) {
            eprintln!("watchers logitech: {summary}");
            self.last_summary = Some(summary);
        }
    }
}

fn describe_onboard(target: &TargetStatus) -> String {
    match (&target.onboard, &target.onboard_error) {
        (Some(check), _) => match (&check.state, check.changed) {
            (OnboardState::Host, true) => {
                "onboard profiles disabled (host mode, changed)".to_string()
            }
            (OnboardState::Host, false) => "onboard profiles disabled (host mode)".to_string(),
            (OnboardState::Unsupported, _) => "onboard profiles unsupported".to_string(),
            (OnboardState::Onboard, _) => "onboard profiles ACTIVE".to_string(),
            (OnboardState::Other(mode), _) => format!("onboard mode 0x{mode:02x}"),
        },
        (None, Some(error)) => format!("onboard profiles error: {error}"),
        (None, None) => "onboard profiles unknown".to_string(),
    }
}

fn daemon_receiver_session(
    connection: &mut HidppConnection,
    path: &Path,
    logger: &mut DaemonLog,
) -> Result<(), String> {
    let configure = {
        let _guard = lock_io();
        configure_receiver_notifications(connection)
    };
    if let Err(error) = configure {
        if is_io_error(&error) {
            return Err(error.to_string());
        }
        logger.error(format!(
            "{}: could not enable receiver notifications: {error}",
            path.display()
        ));
    }
    let mut next_periodic = Instant::now();
    loop {
        if Instant::now() >= next_periodic {
            let scan = {
                let _guard = lock_io();
                scan_connected_devices(connection)
            };
            let mut scan = match scan {
                Ok(scan) => scan,
                Err(error) => return Err(error.to_string()),
            };
            scan.receivers_opened = 1;
            apply_scan_to_snapshot(&scan);
            if let Some(error) = scan.errors.first() {
                logger.error(format!("{}: {error}", path.display()));
            } else {
                logger.clear_error();
            }
            logger.summary(&scan, path);
            next_periodic = Instant::now() + REFRESH_INTERVAL;
        }
        let timeout = next_periodic.saturating_duration_since(Instant::now());
        if timeout.is_zero() {
            continue;
        }
        match connection.wait_for_frame(timeout) {
            Ok(Some(frame)) => {
                if notification_requests_refresh(&frame) {
                    thread::sleep(NOTIFICATION_SETTLE);
                    next_periodic = Instant::now();
                }
            }
            Ok(None) => next_periodic = Instant::now(),
            Err(error) => return Err(error.to_string()),
        }
    }
}

struct SetupState {
    failures: u32,
    next_attempt: Instant,
    awaiting_verification: bool,
}

impl SetupState {
    fn new() -> Self {
        Self {
            failures: 0,
            next_attempt: Instant::now(),
            awaiting_verification: false,
        }
    }

    fn can_attempt(&self, now: Instant) -> bool {
        now >= self.next_attempt
    }

    fn reset(&mut self, now: Instant) {
        self.failures = 0;
        self.awaiting_verification = false;
        self.next_attempt = now;
    }

    fn on_success(&mut self, now: Instant) {
        self.failures = 0;
        self.awaiting_verification = true;
        self.next_attempt = now + SETUP_VERIFY_GRACE;
    }

    fn on_failure(&mut self, now: Instant) -> Duration {
        self.failures = self.failures.saturating_add(1);
        self.awaiting_verification = false;
        let delay = setup_retry_delay(self.failures);
        self.next_attempt = now + delay;
        delay
    }

    fn on_access_ok(&mut self) {
        self.failures = 0;
        self.awaiting_verification = false;
        self.next_attempt = Instant::now();
    }
}

fn setup_retry_delay(failures: u32) -> Duration {
    const RETRY_DELAYS_SECS: [u64; 4] = [60, 300, 900, 1800];
    let index = failures
        .saturating_sub(1)
        .min((RETRY_DELAYS_SECS.len() - 1) as u32) as usize;
    Duration::from_secs(RETRY_DELAYS_SECS[index])
}

fn try_elevated_setup(reason: &str, logger: &mut DaemonLog, setup: &mut SetupState) -> bool {
    eprintln!("watchers logitech: {reason}; requesting administrator approval");
    match elevate_apply_udev_rule() {
        Ok(()) => {
            setup.on_success(Instant::now());
            logger.clear_error();
            eprintln!(
                "watchers logitech: Logitech hidraw udev rule is installed and udev rules were reloaded"
            );
            true
        }
        Err(error) => {
            let delay = setup.on_failure(Instant::now());
            let status = match &error {
                ElevationFailure::Cancelled(_) => "administrator approval was cancelled",
                ElevationFailure::Unavailable(_) => {
                    "no interactive administrator prompt is available"
                }
                ElevationFailure::Failed(_) => "administrator setup failed",
            };
            logger.error(format!(
                "{reason}; {status}: {error}; retrying in {}s",
                delay.as_secs()
            ));
            false
        }
    }
}

pub fn run_daemon() -> ! {
    let mut logger = DaemonLog::default();
    let mut setup = SetupState::new();
    let mut last_rule_status: Option<RuleStatus> = None;
    let mut next_rule_check = Instant::now();
    loop {
        let rule_status = if last_rule_status == Some(RuleStatus::Current)
            && Instant::now() < next_rule_check
        {
            Some(RuleStatus::Current)
        } else {
            match udev_rule_status(Path::new(UDEV_RULES_DIR)) {
                Ok(status) => {
                    if status == RuleStatus::Current {
                        next_rule_check = Instant::now() + UDEV_CHECK_INTERVAL;
                        if last_rule_status.is_some_and(|previous| previous != RuleStatus::Current)
                            && !setup.awaiting_verification
                        {
                            setup.reset(Instant::now());
                        }
                    }
                    last_rule_status = Some(status);
                    Some(status)
                }
                Err(error) => {
                    last_rule_status = None;
                    let now = Instant::now();
                    if setup.can_attempt(now) {
                        try_elevated_setup(
                            &format!("could not inspect Logitech udev rule: {error}"),
                            &mut logger,
                            &mut setup,
                        );
                    }
                    None
                }
            }
        };
        if let Some(status @ (RuleStatus::Missing | RuleStatus::Outdated)) = rule_status {
            let now = Instant::now();
            if setup.can_attempt(now) {
                let path = Path::new(UDEV_RULES_DIR).join(UDEV_RULE_FILENAME);
                let reason = match status {
                    RuleStatus::Missing => {
                        format!("Logitech udev rule {} is missing", path.display())
                    }
                    RuleStatus::Outdated => {
                        format!("Logitech udev rule {} is out of date", path.display())
                    }
                    RuleStatus::Current => unreachable!(),
                };
                if try_elevated_setup(&reason, &mut logger, &mut setup) {
                    thread::sleep(UDEV_SETTLE);
                    continue;
                }
            }
        }

        let paths = match receiver_candidates() {
            Err(error) => {
                logger.error(error.clone());
                mark_unavailable(&error);
                thread::sleep(RECONNECT_DELAY);
                continue;
            }
            Ok(paths) if paths.is_empty() => {
                let message = "no Logitech receiver found".to_string();
                logger.error(message.clone());
                mark_unavailable(&message);
                thread::sleep(RECONNECT_DELAY);
                continue;
            }
            Ok(paths) => paths,
        };

        let mut open_errors = Vec::new();
        let mut opened = false;
        let mut permission_denied = None;
        for path in paths {
            match open_receiver(&path) {
                Ok(mut connection) => {
                    opened = true;
                    if rule_status == Some(RuleStatus::Current) {
                        setup.on_access_ok();
                    }
                    if let Err(error) =
                        daemon_receiver_session(&mut connection, &path, &mut logger)
                    {
                        let message = format!("{}: {error}", path.display());
                        logger.error(message.clone());
                        mark_unavailable(&message);
                    }
                    break;
                }
                Err(error) => {
                    if error.is_permission_denied() {
                        permission_denied.get_or_insert_with(|| error.to_string());
                    }
                    open_errors.push(error.to_string());
                }
            }
        }
        if !opened {
            let mut setup_logged = false;
            if let Some(reason) = permission_denied {
                let now = Instant::now();
                if setup.awaiting_verification {
                    if now >= setup.next_attempt {
                        let delay = setup.on_failure(now);
                        logger.error(format!(
                            "{reason}; Logitech udev rule was applied but access is still denied; retrying in {}s",
                            delay.as_secs()
                        ));
                        setup_logged = true;
                    }
                } else if setup.can_attempt(now) {
                    setup_logged = true;
                    if try_elevated_setup(&reason, &mut logger, &mut setup) {
                        thread::sleep(UDEV_SETTLE);
                        continue;
                    }
                }
            }
            let message = if open_errors.is_empty() {
                "no Logitech receiver found".to_string()
            } else {
                open_errors.join("; ")
            };
            if !setup_logged {
                logger.error(message.clone());
            }
            mark_unavailable(&message);
        }
        thread::sleep(RECONNECT_DELAY);
    }
}

fn run_once() -> Result<(), String> {
    let _guard = lock_io();
    let scan = scan_receivers();
    apply_scan_to_snapshot(&scan);
    if scan.receivers_opened == 0 {
        if scan.errors.is_empty() {
            return Err("no Logitech receiver found".to_string());
        }
        return Err(scan.errors.join("; "));
    }
    for error in &scan.errors {
        eprintln!("watchers logitech: warning: {error}");
    }
    if scan.targets.is_empty() && scan.batteries.is_empty() {
        println!("no connected Logitech devices found");
        return Ok(());
    }
    for target in &scan.targets {
        let percentage = target
            .percentage
            .map(|value| format!("{value}%"))
            .unwrap_or_else(|| "battery unknown".to_string());
        if let Some(rgb) = &target.rgb_status {
            println!(
                "{}: {}, {}, RGB {}",
                target.model,
                percentage,
                describe_onboard(target),
                rgb
            );
        } else {
            println!(
                "{}: {}, {}",
                target.model,
                percentage,
                describe_onboard(target)
            );
        }
    }
    let mut printed = HashSet::new();
    for target in &scan.targets {
        printed.insert(target.model.to_ascii_lowercase());
    }
    for battery in &scan.batteries {
        if printed.insert(battery.model.to_ascii_lowercase()) {
            println!("{}: {}%", battery.model, battery.percentage);
        }
    }
    Ok(())
}

fn run_rgb(args: &[String]) -> Result<(), String> {
    let config_path = rgb_config_path();
    let Some(arg) = args.first() else {
        let current = load_rgb_setting_at(&config_path)?.unwrap_or(RgbSetting::Default);
        println!("RGB: {} ({})", current.describe(), config_path.display());
        return Ok(());
    };
    if args.len() > 1 {
        return Err("Usage: watchers logitech rgb [<RRGGBB|RRGGBBAA|off|default>]".to_string());
    }

    let setting = RgbSetting::parse(arg)?;
    save_rgb_setting_at(&config_path, setting)?;

    ACTIVE_SOFTWARE_ID.store(CLI_SOFTWARE_ID, Ordering::Relaxed);
    let _guard = lock_io();
    let paths = receiver_candidates()?;
    if paths.is_empty() {
        return Err("no Logitech receiver found".to_string());
    }

    let mut opened = 0usize;
    let mut errors = Vec::new();
    let mut applied = Vec::new();
    for path in paths {
        let mut connection = match open_receiver(&path) {
            Ok(connection) => connection,
            Err(error) => {
                errors.push(error.to_string());
                continue;
            }
        };
        opened += 1;
        match scan_connected_devices_with_rgb(&mut connection, Some(setting)) {
            Ok(scan) => {
                errors.extend(scan.errors);
                for target in scan.targets {
                    if let Some(rgb) = target.rgb_status {
                        applied.push(format!("{}: RGB {rgb}", target.model));
                    }
                }
            }
            Err(error) => errors.push(format!("{}: {error}", path.display())),
        }
    }

    if opened == 0 {
        return Err(errors.join("; "));
    }
    if applied.is_empty() {
        println!(
            "Saved RGB {} (will apply when G502 X PLUS is awake/connected)",
            setting.describe()
        );
        for error in errors {
            eprintln!("watchers logitech: warning: {error}");
        }
        return Ok(());
    }
    for line in applied {
        println!("{line}");
    }
    Ok(())
}

pub fn run(args: &[String]) -> i32 {
    match args.first().map(String::as_str) {
        None | Some("daemon") => run_daemon(),
        Some("once") => match run_once() {
            Ok(()) => 0,
            Err(error) => {
                eprintln!("watchers logitech: {error}");
                1
            }
        },
        Some("rgb") => match run_rgb(&args[1..]) {
            Ok(()) => 0,
            Err(error) => {
                eprintln!("watchers logitech: {error}");
                1
            }
        },
        Some("apply-udev-rule") => apply_udev_rule_command(),
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => {
            eprintln!("watchers logitech: unknown command '{other}'");
            print_usage();
            2
        }
    }
}

fn print_usage() {
    eprintln!(
        "Usage: watchers logitech [command]

Commands:
  daemon (default)  cache the G502 X PLUS battery, keep onboard profiles disabled,
                    re-apply saved RGB on wake, and maintain the hidraw udev rule
  once              one-shot refresh and status output for diagnostics
  rgb [value]       show or set G502 X PLUS color (RRGGBB, RRGGBBAA, off, or default)

The watcher discovers Logitech receivers through /sys/class/hidraw and talks HID++ 2.0
to their vendor hidraw interface. The daemon installs its udev rule automatically."
    );
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hex_bytes(text: &str) -> Vec<u8> {
        let compact: String = text.chars().filter(|c| !c.is_whitespace()).collect();
        assert_eq!(compact.len() % 2, 0);
        (0..compact.len())
            .step_by(2)
            .map(|index| u8::from_str_radix(&compact[index..index + 2], 16).unwrap())
            .collect()
    }

    struct FakeTransport {
        calls: Vec<(u8, u16, Vec<u8>)>,
        onboard_mode: u8,
        unsupported_feature: Option<u16>,
        wired_device: bool,
        rgb_sw_control: Option<(u8, u8)>,
        rgb_last_effect: Option<Vec<u8>>,
    }

    impl FakeTransport {
        fn new(onboard_mode: u8) -> Self {
            Self {
                calls: Vec::new(),
                onboard_mode,
                unsupported_feature: None,
                wired_device: false,
                rgb_sw_control: None,
                rgb_last_effect: None,
            }
        }

        fn onboard_writes(&self) -> usize {
            self.calls
                .iter()
                .filter(|(_, code, _)| *code == peripheral_code(11, FUNCTION_SET_ONBOARD_MODE))
                .count()
        }
    }

    impl Transport for FakeTransport {
        fn request(
            &mut self,
            device: u8,
            code: u16,
            params: &[u8],
            _long: bool,
            _timeout: Duration,
        ) -> Result<Vec<u8>, HidppError> {
            self.calls.push((device, code, params.to_vec()));
            let expected_device = if self.wired_device {
                DEVICE_INDEX_RECEIVER
            } else {
                1
            };
            if code == peripheral_code(ROOT_FEATURE_INDEX, FUNCTION_PING) {
                if device == expected_device {
                    return Ok(vec![4, 2, params[2]]);
                }
                return Err(HidppError::Protocol(0x08));
            }
            if device != expected_device {
                return Err(HidppError::Protocol(0x08));
            }
            if code == peripheral_code(ROOT_FEATURE_INDEX, 0x00) {
                let feature = u16::from_be_bytes([params[0], params[1]]);
                if self.unsupported_feature == Some(feature) {
                    return Ok(vec![0]);
                }
                let index = match feature {
                    FEATURE_DEVICE_NAME => 3,
                    FEATURE_UNIFIED_BATTERY => 6,
                    FEATURE_RGB_EFFECTS => 9,
                    FEATURE_ONBOARD_PROFILES => 11,
                    _ => 0,
                };
                return Ok(vec![index]);
            }
            if code == peripheral_code(3, FUNCTION_GET_COUNT_OR_LENGTH) {
                return Ok(vec![11]);
            }
            if code == peripheral_code(3, FUNCTION_GET_NAME_OR_BATTERY) {
                let name = b"G502 X PLUS";
                let offset = params[0] as usize;
                let end = name.len().min(offset + 6);
                return Ok(name[offset..end].to_vec());
            }
            if code == peripheral_code(6, FUNCTION_GET_NAME_OR_BATTERY) {
                return Ok(vec![0x3b, 4, 0, 0]);
            }
            if code == peripheral_code(11, FUNCTION_GET_ONBOARD_MODE) {
                return Ok(vec![self.onboard_mode]);
            }
            if code == peripheral_code(9, FUNCTION_RGB_GET_INFO) {
                if params == [0xff, 0xff, 0x00] {
                    return Ok(vec![0xff, 0x00, 0x01, 0x00, 0x63, 0x00, 0x26, 0x06]);
                }
                if params == [0x00, 0xff, 0x00] {
                    return Ok(vec![0x00, 0x00, 0x00, 0x01, 0x02]);
                }
                if params == [0x00, 0x00, 0x00] {
                    return Ok(vec![0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00]);
                }
                if params == [0x00, 0x01, 0x00] {
                    return Ok(vec![0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00]);
                }
            }
            if code == peripheral_code(9, FUNCTION_RGB_SET_SW_CONTROL) {
                self.rgb_sw_control = Some((params[1], params[2]));
                return Ok(Vec::new());
            }
            if code == peripheral_code(9, FUNCTION_RGB_SET_EFFECT) {
                self.rgb_last_effect = Some(params.to_vec());
                return Ok(Vec::new());
            }
            if code == peripheral_code(11, FUNCTION_SET_ONBOARD_MODE) {
                self.onboard_mode = params[0];
                return Ok(Vec::new());
            }
            Err(HidppError::InvalidResponse(format!(
                "unexpected request code 0x{code:04x}"
            )))
        }
    }

    #[test]
    fn builds_short_ping_long_feature_and_register_frames() {
        let ping = build_request_frame(
            1,
            peripheral_code(ROOT_FEATURE_INDEX, FUNCTION_PING),
            &[0, 0, 0xab],
            false,
        )
        .unwrap();
        assert_eq!(ping, vec![0x10, 0x01, 0x00, 0x1c, 0x00, 0x00, 0xab]);

        let feature = build_request_frame(
            1,
            peripheral_code(6, FUNCTION_GET_NAME_OR_BATTERY),
            &[],
            true,
        )
        .unwrap();
        assert_eq!(feature.len(), 20);
        assert_eq!(&feature[..4], &[0x11, 0x01, 0x06, 0x1c]);
        assert!(feature[4..].iter().all(|byte| *byte == 0));

        let root = build_request_frame(
            1,
            peripheral_code(ROOT_FEATURE_INDEX, 0x00),
            &FEATURE_UNIFIED_BATTERY.to_be_bytes(),
            true,
        )
        .unwrap();
        assert_eq!(&root[..6], &[0x11, 0x01, 0x00, 0x0c, 0x10, 0x04]);

        let register = build_request_frame(0xff, 0x8002, &[0x02], false).unwrap();
        assert_eq!(register, vec![0x10, 0xff, 0x80, 0x02, 0x02, 0x00, 0x00]);

        assert!(build_request_frame(1, 0x001c, &[0; 4], false).is_err());
        assert!(build_request_frame(1, 0x061c, &[0; 17], true).is_err());
    }

    #[test]
    fn parses_live_hidpp_replies_and_errors() {
        let raw = hex_bytes("1101061c3b040000000000000000000000000000");
        let frame = Frame::parse(&raw).unwrap();
        assert_eq!(frame.report_id, 0x11);
        assert_eq!(frame.device, 1);
        match classify_reply(&frame, 1, peripheral_code(6, FUNCTION_GET_NAME_OR_BATTERY)) {
            Reply::Data(data) => {
                assert_eq!(&data[..2], &[0x3b, 0x04]);
                assert_eq!(parse_unified_battery(&data), Some(59));
            }
            _ => panic!("battery reply was not recognized"),
        }

        let error = Frame::parse(&hex_bytes("10028f001c0800")).unwrap();
        assert_eq!(error.device, 2);
        match classify_reply(
            &error,
            2,
            peripheral_code(ROOT_FEATURE_INDEX, FUNCTION_PING),
        ) {
            Reply::Hidpp10Error(code) => assert_eq!(code, 0x08),
            _ => panic!("HID++ 1.0 error reply was not recognized"),
        }

        let feature_error =
            Frame::parse(&hex_bytes("1101ff061c050000000000000000000000000000")).unwrap();
        match classify_reply(
            &feature_error,
            1,
            peripheral_code(6, FUNCTION_GET_NAME_OR_BATTERY),
        ) {
            Reply::Hidpp20Error(code) => assert_eq!(code, 0x05),
            _ => panic!("HID++ 2.0 error reply was not recognized"),
        }

        let other = Frame::parse(&hex_bytes("1102051c3b040000000000000000000000000000")).unwrap();
        assert!(matches!(
            classify_reply(&other, 1, peripheral_code(6, FUNCTION_GET_NAME_OR_BATTERY)),
            Reply::NotForUs
        ));
        assert!(Frame::parse(&[0x10, 0x01]).is_none());
    }

    #[test]
    fn parses_unified_battery_percentage_and_level_fallbacks() {
        assert_eq!(parse_unified_battery(&[59, 4, 0, 0]), Some(59));
        assert_eq!(parse_unified_battery(&[120, 4, 0, 0]), Some(100));
        assert_eq!(parse_unified_battery(&[0, 8, 0, 0]), Some(90));
        assert_eq!(parse_unified_battery(&[0, 4, 0, 0]), Some(50));
        assert_eq!(parse_unified_battery(&[0, 2, 0, 0]), Some(20));
        assert_eq!(parse_unified_battery(&[0, 1, 0, 0]), Some(5));
        assert_eq!(parse_unified_battery(&[0, 0, 0, 0]), Some(0));
        assert_eq!(parse_unified_battery(&[59]), None);
    }

    #[test]
    fn discovers_only_logitech_hidpp_vendor_interfaces() {
        let receiver = hex_bytes(
            "0600ff0901a101851095067508150026ff000901810009019100c0             0600ff0902a101851195137508150026ff000902810009029100c0",
        );
        assert!(is_hidpp_receiver_descriptor(&receiver));

        let mouse = hex_bytes(
            "05010902a1010901a1009510750115002501050919012910810295             02751016018026ff7f0501093009318106950175081581257f0938",
        );
        assert!(!is_hidpp_receiver_descriptor(&mouse));
        assert_eq!(
            parse_hid_id("DRIVER=hid-generic\nHID_ID=0003:0000046D:0000C547\n"),
            Some((0x046d, 0xc547))
        );
        assert_eq!(parse_hid_id("HID_NAME=nope"), None);
    }

    #[test]
    fn reads_chunked_device_name_and_queries_battery() {
        let mut transport = FakeTransport::new(ONBOARD_MODE_HOST);
        assert_eq!(
            read_device_name(&mut transport, 1).unwrap(),
            Some("G502 X PLUS".to_string())
        );
        let chunk_calls = transport
            .calls
            .iter()
            .filter(|(_, code, _)| *code == peripheral_code(3, FUNCTION_GET_NAME_OR_BATTERY))
            .collect::<Vec<_>>();
        assert_eq!(chunk_calls.len(), 2);
        assert_eq!(chunk_calls[0].2, vec![0]);
        assert_eq!(chunk_calls[1].2, vec![6]);
        assert_eq!(read_unified_battery(&mut transport, 1).unwrap(), Some(59));
    }

    #[test]
    fn enforces_host_mode_only_when_onboard_profiles_are_active() {
        let mut already_host = FakeTransport::new(ONBOARD_MODE_HOST);
        let check = ensure_onboard_profiles_host(&mut already_host, 1).unwrap();
        assert_eq!(check.state, OnboardState::Host);
        assert!(!check.changed);
        assert_eq!(already_host.onboard_writes(), 0);

        let mut active = FakeTransport::new(ONBOARD_MODE_ONBOARD);
        let check = ensure_onboard_profiles_host(&mut active, 1).unwrap();
        assert_eq!(check.state, OnboardState::Host);
        assert!(check.changed);
        assert_eq!(active.onboard_mode, ONBOARD_MODE_HOST);
        assert_eq!(active.onboard_writes(), 1);
        let write = active
            .calls
            .iter()
            .find(|(_, code, _)| *code == peripheral_code(11, FUNCTION_SET_ONBOARD_MODE))
            .unwrap();
        assert_eq!(write.2, vec![ONBOARD_MODE_HOST]);

        let mut missing = FakeTransport::new(ONBOARD_MODE_ONBOARD);
        missing.unsupported_feature = Some(FEATURE_ONBOARD_PROFILES);
        let check = ensure_onboard_profiles_host(&mut missing, 1).unwrap();
        assert_eq!(check.state, OnboardState::Unsupported);
    }

    #[test]
    fn scans_g502_battery_and_leaves_onboard_mode_disabled() {
        let mut transport = FakeTransport::new(ONBOARD_MODE_HOST);
        let scan = scan_connected_devices_with_rgb(&mut transport, None).unwrap();
        assert_eq!(
            scan.batteries,
            vec![LogitechBattery {
                model: "G502 X PLUS".to_string(),
                percentage: 59,
            }]
        );
        assert_eq!(scan.targets.len(), 1);
        let target = &scan.targets[0];
        assert_eq!(target.model, "G502 X PLUS");
        assert_eq!(target.percentage, Some(59));
        assert_eq!(
            target.onboard,
            Some(OnboardCheck {
                state: OnboardState::Host,
                changed: false,
            })
        );
        assert_eq!(transport.onboard_writes(), 0);
    }

    #[test]
    fn filters_g502_family_and_recognizes_notifications() {
        assert!(is_g502_family("G502 X PLUS"));
        assert!(is_g502_family("  g502 hero "));
        assert!(!is_g502_family("MX Master 3S"));
        assert!(!is_g502_family("G Pro X Superlight"));

        let pairing = Frame::parse(&hex_bytes("10014111329940")).unwrap();
        assert!(notification_requests_refresh(&pairing));
        let power = Frame::parse(&hex_bytes("10014b01000000")).unwrap();
        assert!(notification_requests_refresh(&power));
        let feature = Frame::parse(&hex_bytes("1101060000000000000000000000000000000000")).unwrap();
        assert!(notification_requests_refresh(&feature));
        let raw_input = Frame::parse(&hex_bytes("10014903000000")).unwrap();
        assert!(!notification_requests_refresh(&raw_input));
    }

    #[test]
    fn enables_receiver_notifications_without_dropping_existing_flags() {
        struct RegisterTransport {
            calls: Vec<(u8, u16, Vec<u8>)>,
        }
        impl Transport for RegisterTransport {
            fn request(
                &mut self,
                device: u8,
                code: u16,
                params: &[u8],
                _long: bool,
                _timeout: Duration,
            ) -> Result<Vec<u8>, HidppError> {
                self.calls.push((device, code, params.to_vec()));
                if code == 0x8100 {
                    Ok(vec![0x01, 0x09, 0x00])
                } else {
                    Ok(Vec::new())
                }
            }
        }
        let mut transport = RegisterTransport { calls: Vec::new() };
        configure_receiver_notifications(&mut transport).unwrap();
        assert_eq!(
            transport.calls,
            vec![
                (0xff, 0x8100, vec![]),
                (0xff, 0x8000, vec![0x01, 0x09, 0x00]),
                (0xff, 0x8002, vec![0x02]),
            ]
        );
    }

    #[test]
    fn snapshot_keeps_last_reading_through_sleep_and_clears_on_absence() {
        let now = Instant::now();
        let mut fresh = ScanOutcome {
            receivers_opened: 1,
            ..ScanOutcome::default()
        };
        fresh.batteries.push(LogitechBattery {
            model: "G502 X PLUS".to_string(),
            percentage: 58,
        });
        fresh.targets.push(TargetStatus {
            model: "G502 X PLUS".to_string(),
            percentage: Some(58),
            onboard: Some(OnboardCheck {
                state: OnboardState::Host,
                changed: false,
            }),
            onboard_error: None,
            rgb_status: None,
        });
        let initial = merge_snapshot(&Snapshot::new(), &fresh, now);
        assert_eq!(initial.batteries, fresh.batteries);
        assert_eq!(initial.targets.len(), 1);

        // The wireless device can sleep for days between uses; its paired slot
        // times out instead of reporting absence, so the plasmoid keeps its
        // last known battery until the receiver or pairing goes away.
        let asleep = ScanOutcome {
            receivers_opened: 1,
            unreachable: true,
            ..ScanOutcome::default()
        };
        let later = merge_snapshot(&initial, &asleep, now + Duration::from_secs(48 * 60 * 60));
        assert_eq!(later.batteries, initial.batteries);
        assert_eq!(later.targets.len(), 1);

        let unpaired = ScanOutcome {
            receivers_opened: 1,
            ..ScanOutcome::default()
        };
        let cleared = merge_snapshot(&later, &unpaired, now);
        assert!(cleared.batteries.is_empty());
        assert!(cleared.targets.is_empty());

        let unplugged = ScanOutcome {
            receivers_opened: 0,
            errors: vec!["no Logitech receiver found".to_string()],
            ..ScanOutcome::default()
        };
        let cleared_unplug = merge_snapshot(&initial, &unplugged, now);
        assert!(cleared_unplug.batteries.is_empty());
        assert_eq!(
            cleared_unplug.last_error.as_deref(),
            Some("no Logitech receiver found")
        );
    }

    #[test]
    fn snapshot_prefers_a_fresh_reading_over_the_retained_one() {
        let now = Instant::now();
        let mut previous = Snapshot::new();
        previous.batteries.push(LogitechBattery {
            model: "G502 X PLUS".to_string(),
            percentage: 58,
        });
        previous.targets.push(TargetStatus {
            model: "G502 X PLUS".to_string(),
            percentage: Some(58),
            onboard: Some(OnboardCheck {
                state: OnboardState::Host,
                changed: false,
            }),
            onboard_error: None,
            rgb_status: None,
        });
        let mut fresh = ScanOutcome {
            receivers_opened: 1,
            unreachable: true,
            ..ScanOutcome::default()
        };
        fresh.batteries.push(LogitechBattery {
            model: "g502 x plus".to_string(),
            percentage: 44,
        });
        let merged = merge_snapshot(&previous, &fresh, now);
        assert_eq!(
            merged.batteries,
            vec![LogitechBattery {
                model: "g502 x plus".to_string(),
                percentage: 44,
            }]
        );
        assert_eq!(merged.targets.len(), 1);
        assert_eq!(merged.targets[0].model, "G502 X PLUS");
    }

    fn temp_test_dir(label: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!(
            "watchers-logitech-{label}-{}-{}",
            std::process::id(),
            ASKPASS_COUNTER.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn udev_rule_install_is_atomic_current_and_comment_insensitive() {
        let dir = temp_test_dir("udev");
        assert_eq!(udev_rule_status(&dir).unwrap(), RuleStatus::Missing);
        assert!(install_udev_rule(&dir).unwrap());
        assert_eq!(udev_rule_status(&dir).unwrap(), RuleStatus::Current);
        assert!(!install_udev_rule(&dir).unwrap());

        let path = dir.join(UDEV_RULE_FILENAME);
        let mode = fs::metadata(&path).unwrap().permissions().mode() & 0o777;
        assert_eq!(mode, 0o644);
        let content = fs::read_to_string(&path).unwrap();
        assert_eq!(content, UDEV_RULE);
        assert!(content.contains("ATTRS{idVendor}==\"046d\""));
        assert!(content.contains("TAG+=\"uaccess\""));

        fs::write(&path, format!("# local note\n{content}")).unwrap();
        assert_eq!(udev_rule_status(&dir).unwrap(), RuleStatus::Current);
        assert!(!install_udev_rule(&dir).unwrap());

        fs::write(&path, "SUBSYSTEM==\"hidraw\", TAG+=\"uaccess\"\n").unwrap();
        assert_eq!(udev_rule_status(&dir).unwrap(), RuleStatus::Outdated);
        assert!(install_udev_rule(&dir).unwrap());
        assert_eq!(fs::read_to_string(&path).unwrap(), UDEV_RULE);
        assert_eq!(udev_rule_status(&dir).unwrap(), RuleStatus::Current);
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn udev_setup_backoff_waits_for_verification_and_caps_retries() {
        assert_eq!(setup_retry_delay(0), Duration::from_secs(60));
        assert_eq!(setup_retry_delay(1), Duration::from_secs(60));
        assert_eq!(setup_retry_delay(2), Duration::from_secs(300));
        assert_eq!(setup_retry_delay(3), Duration::from_secs(900));
        assert_eq!(setup_retry_delay(4), Duration::from_secs(1800));
        assert_eq!(setup_retry_delay(50), Duration::from_secs(1800));

        let now = Instant::now();
        let mut setup = SetupState::new();
        setup.on_success(now);
        assert!(setup.awaiting_verification);
        assert!(!setup.can_attempt(now + Duration::from_secs(1)));
        assert!(setup.can_attempt(now + SETUP_VERIFY_GRACE));

        let delay = setup.on_failure(now);
        assert_eq!(delay, Duration::from_secs(60));
        assert!(!setup.awaiting_verification);
        assert!(!setup.can_attempt(now + Duration::from_secs(59)));
        assert!(setup.can_attempt(now + Duration::from_secs(60)));

        setup.on_access_ok();
        assert!(setup.can_attempt(Instant::now()));
        assert_eq!(setup.failures, 0);
    }

    #[test]
    fn askpass_helper_is_private_and_removed_on_drop() {
        let script = write_askpass_script().unwrap();
        let path = script.0.clone();
        let content = fs::read_to_string(&path).unwrap();
        assert!(content.starts_with("#!/bin/sh\n"));
        assert!(content.contains("kdialog"));
        assert!(content.contains("zenity"));
        let mode = fs::metadata(&path).unwrap().permissions().mode() & 0o777;
        assert_eq!(mode, 0o700);
        drop(script);
        assert!(!path.exists());
    }

    #[test]
    fn parses_hex_rgb_with_optional_alpha_and_scales_channels() {
        let parsed = RgbSetting::parse("375D767D").unwrap();
        assert_eq!(
            parsed,
            RgbSetting::Static {
                r: 0x37,
                g: 0x5d,
                b: 0x76,
                alpha: 0x7d,
            }
        );
        assert_eq!(parsed.effective_rgb(), Some((27, 46, 58)));
        assert_eq!(
            RgbSetting::parse("#ff8000").unwrap().effective_rgb(),
            Some((255, 128, 0))
        );
        assert_eq!(RgbSetting::parse("375D7600").unwrap().effective_rgb(), None);
        assert_eq!(RgbSetting::parse("off").unwrap(), RgbSetting::Off);
        assert_eq!(RgbSetting::parse("default").unwrap(), RgbSetting::Default);
        assert!(RgbSetting::parse("12345").is_err());
        assert!(RgbSetting::parse("zzzzzz").is_err());
    }

    #[test]
    fn rgb_config_persists_and_clears_on_default() {
        let dir = temp_test_dir("rgb-cfg");
        let path = dir.join(RGB_CONFIG_FILE);
        assert_eq!(load_rgb_setting_at(&path).unwrap(), None);

        let color = RgbSetting::parse("375D767D").unwrap();
        save_rgb_setting_at(&path, color).unwrap();
        assert_eq!(load_rgb_setting_at(&path).unwrap(), Some(color));

        save_rgb_setting_at(&path, RgbSetting::Off).unwrap();
        assert_eq!(load_rgb_setting_at(&path).unwrap(), Some(RgbSetting::Off));

        save_rgb_setting_at(&path, RgbSetting::Default).unwrap();
        assert!(!path.exists());
        assert_eq!(load_rgb_setting_at(&path).unwrap(), None);
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn applies_static_off_and_default_rgb_via_hidpp_and_supports_wired_device() {
        let mut transport = FakeTransport::new(ONBOARD_MODE_HOST);
        let setting = RgbSetting::parse("375D767D").unwrap();
        let scan = scan_connected_devices_with_rgb(&mut transport, Some(setting)).unwrap();
        assert_eq!(transport.rgb_sw_control, Some((RGB_CONTROL_SOFTWARE, RGB_CONTROL_FLAGS)));
        assert_eq!(
            transport.rgb_last_effect.as_deref(),
            Some(&[0, 1, 27, 46, 58, 0, 0, 0, 0, 0, 0, 0, 1][..])
        );
        assert_eq!(
            scan.targets[0].rgb_status.as_deref(),
            Some("#375D767D (effective #1B2E3A)")
        );

        let mut wired = FakeTransport::new(ONBOARD_MODE_HOST);
        wired.wired_device = true;
        let wired_scan = scan_connected_devices_with_rgb(&mut wired, Some(RgbSetting::Off)).unwrap();
        assert_eq!(wired_scan.targets.len(), 1);
        assert_eq!(wired.rgb_sw_control, Some((RGB_CONTROL_SOFTWARE, RGB_CONTROL_FLAGS)));
        assert_eq!(
            wired.rgb_last_effect.as_deref(),
            Some(&[0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1][..])
        );

        let mut release = FakeTransport::new(ONBOARD_MODE_HOST);
        scan_connected_devices_with_rgb(&mut release, Some(RgbSetting::Default)).unwrap();
        assert_eq!(release.rgb_sw_control, Some((RGB_CONTROL_DEVICE, 0x00)));
        assert!(release.rgb_last_effect.is_none());
    }
}
