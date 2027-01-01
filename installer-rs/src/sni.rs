//! Minimal pure-Rust D-Bus session-bus client and StatusNotifierItem server.
//!
//! Keeps `installer-rs` free of heavy D-Bus dependencies and `Cargo.lock` churn
//! while hosting a single KDE Plasma tray icon that blocks silently in the
//! kernel until the user clicks it.

use std::collections::{BTreeMap, VecDeque};
use std::fs;
use std::io::{self, Read, Write};
use std::os::unix::net::UnixStream;
use std::time::Duration;

pub const SNI_PATH: &str = "/StatusNotifierItem";
pub const SNI_IFACE: &str = "org.kde.StatusNotifierItem";
pub const WATCHER_DEST: &str = "org.kde.StatusNotifierWatcher";
pub const WATCHER_PATH: &str = "/StatusNotifierWatcher";

pub const DBUS_DEST: &str = "org.freedesktop.DBus";
pub const DBUS_PATH: &str = "/org/freedesktop/DBus";
pub const DBUS_IFACE: &str = "org.freedesktop.DBus";
pub const PROPERTIES_IFACE: &str = "org.freedesktop.DBus.Properties";
pub const INTROSPECTABLE_IFACE: &str = "org.freedesktop.DBus.Introspectable";
pub const PEER_IFACE: &str = "org.freedesktop.DBus.Peer";

pub const MSG_METHOD_CALL: u8 = 1;
pub const MSG_METHOD_RETURN: u8 = 2;
pub const MSG_ERROR: u8 = 3;
pub const MSG_SIGNAL: u8 = 4;

const FLAG_NO_REPLY_EXPECTED: u8 = 1;

const FIELD_PATH: u8 = 1;
const FIELD_INTERFACE: u8 = 2;
const FIELD_MEMBER: u8 = 3;
const FIELD_ERROR_NAME: u8 = 4;
const FIELD_REPLY_SERIAL: u8 = 5;
const FIELD_DESTINATION: u8 = 6;
const FIELD_SENDER: u8 = 7;
const FIELD_SIGNATURE: u8 = 8;

const MAX_MESSAGE_BYTES: u32 = 16 * 1024 * 1024;
const HANDSHAKE_TIMEOUT: Duration = Duration::from_secs(5);
const DBUS_NAME_FLAG_DO_NOT_QUEUE: u32 = 4;
const WATCHER_MATCH_RULE: &str = "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'";

const SNI_PROPERTY_NAMES: [&str; 16] = [
    "Category",
    "Id",
    "Title",
    "Status",
    "WindowId",
    "IconThemePath",
    "IconName",
    "IconPixmap",
    "OverlayIconName",
    "OverlayIconPixmap",
    "AttentionIconName",
    "AttentionIconPixmap",
    "AttentionMovieName",
    "ToolTip",
    "ItemIsMenu",
    "Menu",
];

const ROOT_INTROSPECT_XML: &str = r#"<!DOCTYPE node PUBLIC "-//freedesktop//DTD D-BUS Object Introspection 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd">
<node>
  <node name="StatusNotifierItem"/>
</node>
"#;

const SNI_INTROSPECT_XML: &str = r#"<!DOCTYPE node PUBLIC "-//freedesktop//DTD D-BUS Object Introspection 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd">
<node>
  <interface name="org.freedesktop.DBus.Peer">
    <method name="Ping"/>
    <method name="GetMachineId">
      <arg type="s" name="machine_uuid" direction="out"/>
    </method>
  </interface>
  <interface name="org.freedesktop.DBus.Introspectable">
    <method name="Introspect">
      <arg type="s" name="xml_data" direction="out"/>
    </method>
  </interface>
  <interface name="org.freedesktop.DBus.Properties">
    <method name="Get">
      <arg type="s" name="interface_name" direction="in"/>
      <arg type="s" name="property_name" direction="in"/>
      <arg type="v" name="value" direction="out"/>
    </method>
    <method name="GetAll">
      <arg type="s" name="interface_name" direction="in"/>
      <arg type="a{sv}" name="properties" direction="out"/>
    </method>
  </interface>
  <interface name="org.kde.StatusNotifierItem">
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="WindowId" type="i" access="read"/>
    <property name="IconThemePath" type="s" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="OverlayIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="AttentionIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionMovieName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <method name="ContextMenu">
      <arg type="i" name="x" direction="in"/>
      <arg type="i" name="y" direction="in"/>
    </method>
    <method name="Activate">
      <arg type="i" name="x" direction="in"/>
      <arg type="i" name="y" direction="in"/>
    </method>
    <method name="SecondaryActivate">
      <arg type="i" name="x" direction="in"/>
      <arg type="i" name="y" direction="in"/>
    </method>
    <method name="Scroll">
      <arg type="i" name="delta" direction="in"/>
      <arg type="s" name="orientation" direction="in"/>
    </method>
    <method name="ProvideXdgActivationToken">
      <arg type="s" name="token" direction="in"/>
    </method>
    <signal name="NewTitle"/>
    <signal name="NewIcon"/>
    <signal name="NewAttentionIcon"/>
    <signal name="NewOverlayIcon"/>
    <signal name="NewToolTip"/>
    <signal name="NewStatus">
      <arg type="s" name="status"/>
    </signal>
  </interface>
</node>
"#;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SniItemConfig {
    pub service_name: String,
    pub id: String,
    pub title: String,
    pub icon_theme_path: String,
    pub icon_name: String,
    pub tooltip_title: String,
    pub tooltip_body: String,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum SniValue {
    Str(String),
    Bool(bool),
    I32(i32),
    ToolTip {
        icon: String,
        title: String,
        body: String,
    },
    EmptyArray,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct DbusMessage {
    pub msg_type: u8,
    pub flags: u8,
    pub serial: u32,
    pub path: Option<String>,
    pub interface: Option<String>,
    pub member: Option<String>,
    pub error_name: Option<String>,
    pub reply_serial: Option<u32>,
    pub destination: Option<String>,
    pub sender: Option<String>,
    pub signature: Option<String>,
    pub body: Vec<u8>,
    pub little_endian: bool,
}

pub struct DbusConnection {
    stream: UnixStream,
    read_buf: Vec<u8>,
    pending: VecDeque<DbusMessage>,
    next_serial: u32,
}

impl DbusConnection {
    pub fn connect(bus_override: Option<&str>) -> Result<Self, String> {
        let mut stream = connect_session_bus(bus_override)?;
        let _ = stream.set_read_timeout(Some(HANDSHAKE_TIMEOUT));
        let _ = stream.set_write_timeout(Some(HANDSHAKE_TIMEOUT));
        authenticate_external(&mut stream)?;
        Ok(Self {
            stream,
            read_buf: Vec::new(),
            pending: VecDeque::new(),
            next_serial: 1,
        })
    }

    pub fn set_read_timeout(&self, timeout: Option<Duration>) -> io::Result<()> {
        self.stream.set_read_timeout(timeout)
    }

    pub fn hello(&mut self) -> Result<String, String> {
        let reply = self.call_method(DBUS_DEST, DBUS_PATH, DBUS_IFACE, "Hello", None, &[])?;
        decode_string(&reply.body, reply.little_endian)
            .ok_or_else(|| "D-Bus Hello returned an invalid unique name".to_owned())
    }

    pub fn request_name(&mut self, name: &str) -> Result<u32, String> {
        let mut body = Vec::with_capacity(name.len() + 16);
        write_string(&mut body, name);
        write_u32(&mut body, DBUS_NAME_FLAG_DO_NOT_QUEUE);
        let reply = self.call_method(
            DBUS_DEST,
            DBUS_PATH,
            DBUS_IFACE,
            "RequestName",
            Some("su"),
            &body,
        )?;
        read_u32_at(&reply.body, 0, reply.little_endian)
            .ok_or_else(|| "D-Bus RequestName returned an invalid status".to_owned())
    }

    pub fn release_name(&mut self, name: &str) -> Result<(), String> {
        let body = encode_string(name);
        let _ = self.send_method_call(
            DBUS_DEST,
            DBUS_PATH,
            DBUS_IFACE,
            "ReleaseName",
            Some("s"),
            &body,
        )?;
        Ok(())
    }

    pub fn add_match(&mut self, rule: &str) -> Result<(), String> {
        let body = encode_string(rule);
        let _ = self.call_method(
            DBUS_DEST,
            DBUS_PATH,
            DBUS_IFACE,
            "AddMatch",
            Some("s"),
            &body,
        )?;
        Ok(())
    }

    pub fn send_method_call(
        &mut self,
        dest: &str,
        path: &str,
        iface: &str,
        member: &str,
        body_sig: Option<&str>,
        body: &[u8],
    ) -> Result<u32, String> {
        let serial = self.next_serial();
        let fields = [
            (FIELD_PATH, HeaderValue::Path(path)),
            (FIELD_DESTINATION, HeaderValue::Str(dest)),
            (FIELD_INTERFACE, HeaderValue::Str(iface)),
            (FIELD_MEMBER, HeaderValue::Str(member)),
        ];
        let bytes = build_message(MSG_METHOD_CALL, 0, serial, &fields, body, body_sig);
        self.write_all(&bytes)?;
        Ok(serial)
    }

    pub fn send_method_return(
        &mut self,
        dest: Option<&str>,
        reply_serial: u32,
        body_sig: Option<&str>,
        body: &[u8],
    ) -> Result<(), String> {
        let serial = self.next_serial();
        let mut fields = Vec::with_capacity(2);
        fields.push((FIELD_REPLY_SERIAL, HeaderValue::U32(reply_serial)));
        if let Some(dest) = dest {
            fields.push((FIELD_DESTINATION, HeaderValue::Str(dest)));
        }
        let bytes = build_message(
            MSG_METHOD_RETURN,
            FLAG_NO_REPLY_EXPECTED,
            serial,
            &fields,
            body,
            body_sig,
        );
        self.write_all(&bytes)
    }

    pub fn send_error(
        &mut self,
        dest: Option<&str>,
        reply_serial: u32,
        error_name: &str,
        message: &str,
    ) -> Result<(), String> {
        let serial = self.next_serial();
        let mut fields = Vec::with_capacity(3);
        fields.push((FIELD_ERROR_NAME, HeaderValue::Str(error_name)));
        fields.push((FIELD_REPLY_SERIAL, HeaderValue::U32(reply_serial)));
        if let Some(dest) = dest {
            fields.push((FIELD_DESTINATION, HeaderValue::Str(dest)));
        }
        let body = encode_string(message);
        let bytes = build_message(
            MSG_ERROR,
            FLAG_NO_REPLY_EXPECTED,
            serial,
            &fields,
            &body,
            Some("s"),
        );
        self.write_all(&bytes)
    }

    pub fn send_signal(
        &mut self,
        path: &str,
        iface: &str,
        member: &str,
        body_sig: Option<&str>,
        body: &[u8],
    ) -> Result<(), String> {
        let serial = self.next_serial();
        let fields = [
            (FIELD_PATH, HeaderValue::Path(path)),
            (FIELD_INTERFACE, HeaderValue::Str(iface)),
            (FIELD_MEMBER, HeaderValue::Str(member)),
        ];
        let bytes = build_message(MSG_SIGNAL, 0, serial, &fields, body, body_sig);
        self.write_all(&bytes)
    }

    pub fn call_method(
        &mut self,
        dest: &str,
        path: &str,
        iface: &str,
        member: &str,
        body_sig: Option<&str>,
        body: &[u8],
    ) -> Result<DbusMessage, String> {
        let serial = self.send_method_call(dest, path, iface, member, body_sig, body)?;
        loop {
            let msg = self
                .read_raw_message()
                .map_err(|err| format!("D-Bus {member} failed: {err}"))?;
            if msg.reply_serial == Some(serial) {
                if msg.msg_type == MSG_ERROR {
                    let detail = decode_string(&msg.body, msg.little_endian).unwrap_or_default();
                    let error_name = msg
                        .error_name
                        .as_deref()
                        .unwrap_or("org.freedesktop.DBus.Error");
                    return Err(if detail.is_empty() {
                        format!("{member}: {error_name}")
                    } else {
                        format!("{member}: {error_name}: {detail}")
                    });
                }
                return Ok(msg);
            }
            self.pending.push_back(msg);
        }
    }

    pub fn next_message(&mut self) -> io::Result<DbusMessage> {
        if let Some(msg) = self.pending.pop_front() {
            return Ok(msg);
        }
        self.read_raw_message()
    }

    fn read_raw_message(&mut self) -> io::Result<DbusMessage> {
        let fixed = self.read_exact_buf(16)?;
        let little_endian = match fixed[0] {
            b'l' => true,
            b'B' => false,
            other => {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidData,
                    format!("invalid D-Bus endianness byte {other:#x}"),
                ));
            }
        };
        let msg_type = fixed[1];
        let flags = fixed[2];
        let body_len = read_u32_at(&fixed, 4, little_endian).ok_or_else(|| {
            io::Error::new(io::ErrorKind::InvalidData, "invalid D-Bus body length")
        })?;
        let serial = read_u32_at(&fixed, 8, little_endian).ok_or_else(|| {
            io::Error::new(io::ErrorKind::InvalidData, "invalid D-Bus serial")
        })?;
        let fields_len = read_u32_at(&fixed, 12, little_endian).ok_or_else(|| {
            io::Error::new(io::ErrorKind::InvalidData, "invalid D-Bus header length")
        })?;
        if body_len > MAX_MESSAGE_BYTES || fields_len > MAX_MESSAGE_BYTES {
            return Err(io::Error::new(
                io::ErrorKind::InvalidData,
                "D-Bus message exceeds maximum allowed size",
            ));
        }
        let header_total = 16usize + fields_len as usize;
        let padded_header = (header_total + 7) & !7;
        let pad_len = padded_header - header_total;
        let fields_bytes = self.read_exact_buf(fields_len as usize)?;
        if pad_len > 0 {
            let _ = self.read_exact_buf(pad_len)?;
        }
        let body = self.read_exact_buf(body_len as usize)?;
        let headers = parse_header_fields(&fields_bytes, little_endian).ok_or_else(|| {
            io::Error::new(io::ErrorKind::InvalidData, "invalid D-Bus header fields")
        })?;
        Ok(DbusMessage {
            msg_type,
            flags,
            serial,
            path: headers.path,
            interface: headers.interface,
            member: headers.member,
            error_name: headers.error_name,
            reply_serial: headers.reply_serial,
            destination: headers.destination,
            sender: headers.sender,
            signature: headers.signature,
            body,
            little_endian,
        })
    }

    fn read_exact_buf(&mut self, n: usize) -> io::Result<Vec<u8>> {
        while self.read_buf.len() < n {
            let mut chunk = [0u8; 4096];
            match self.stream.read(&mut chunk) {
                Ok(0) => {
                    return Err(io::Error::new(
                        io::ErrorKind::UnexpectedEof,
                        "D-Bus connection closed",
                    ));
                }
                Ok(read) => self.read_buf.extend_from_slice(&chunk[..read]),
                Err(err) if err.kind() == io::ErrorKind::Interrupted => continue,
                Err(err) => return Err(err),
            }
        }
        Ok(self.read_buf.drain(..n).collect())
    }

    fn write_all(&mut self, bytes: &[u8]) -> Result<(), String> {
        self.stream
            .write_all(bytes)
            .and_then(|()| self.stream.flush())
            .map_err(|err| format!("D-Bus write failed: {err}"))
    }

    fn next_serial(&mut self) -> u32 {
        let serial = self.next_serial;
        self.next_serial = self.next_serial.wrapping_add(1).max(1);
        serial
    }
}

pub struct SniServer {
    conn: DbusConnection,
    config: SniItemConfig,
}

impl SniServer {
    pub fn connect_and_register(
        config: SniItemConfig,
        bus_override: Option<&str>,
    ) -> Result<Self, String> {
        let mut conn = DbusConnection::connect(bus_override)?;
        let _ = conn.hello()?;
        let result = conn.request_name(&config.service_name)?;
        if !matches!(result, 1 | 4) {
            return Err(format!(
                "could not claim D-Bus name {} (code {result})",
                config.service_name
            ));
        }
        let _ = conn.add_match(WATCHER_MATCH_RULE);
        let server = Self { conn, config };
        let mut server = server;
        // Register fire-and-forget so a synchronous StatusNotifierWatcher
        // querying our properties before replying can never deadlock.
        let _ = server.register_with_watcher();
        let _ = server.conn.set_read_timeout(None);
        Ok(server)
    }

    pub fn service_name(&self) -> &str {
        &self.config.service_name
    }

    fn register_with_watcher(&mut self) -> Result<(), String> {
        let body = encode_string(&self.config.service_name);
        let _ = self.conn.send_method_call(
            WATCHER_DEST,
            WATCHER_PATH,
            WATCHER_DEST,
            "RegisterStatusNotifierItem",
            Some("s"),
            &body,
        )?;
        Ok(())
    }

    /// Serve incoming D-Bus calls until `on_activate` (left click) returns `true`
    /// or the session bus closes.
    pub fn serve(mut self, mut on_activate: impl FnMut() -> bool) {
        loop {
            let Ok(msg) = self.conn.next_message() else {
                return;
            };
            match msg.msg_type {
                MSG_SIGNAL => {
                    if msg.interface.as_deref() == Some(DBUS_IFACE)
                        && msg.member.as_deref() == Some("NameOwnerChanged")
                        && let Some((name, _old_owner, new_owner)) =
                            decode_three_strings(&msg.body, msg.little_endian)
                        && name == WATCHER_DEST
                        && !new_owner.is_empty()
                    {
                        let _ = self.register_with_watcher();
                    }
                }
                MSG_METHOD_CALL => {
                    if self.handle_method_call(&msg, &mut on_activate) {
                        let body = encode_string("Passive");
                        let _ = self.conn.send_signal(
                            SNI_PATH,
                            SNI_IFACE,
                            "NewStatus",
                            Some("s"),
                            &body,
                        );
                        let _ = self.conn.release_name(&self.config.service_name);
                        return;
                    }
                }
                _ => {}
            }
        }
    }

    fn handle_method_call(
        &mut self,
        msg: &DbusMessage,
        on_activate: &mut impl FnMut() -> bool,
    ) -> bool {
        let path = msg.path.as_deref().unwrap_or("");
        let iface = msg.interface.as_deref().unwrap_or("");
        let member = msg.member.as_deref().unwrap_or("");
        let sender = msg.sender.as_deref();
        let wants_reply = msg.flags & FLAG_NO_REPLY_EXPECTED == 0;

        match (iface, member) {
            (PEER_IFACE, "Ping") => {
                if wants_reply {
                    let _ = self.conn.send_method_return(sender, msg.serial, None, &[]);
                }
            }
            (PEER_IFACE, "GetMachineId") => {
                if wants_reply {
                    let id = fs::read_to_string("/etc/machine-id")
                        .ok()
                        .map(|s| s.trim().to_owned())
                        .filter(|s| !s.is_empty())
                        .unwrap_or_else(|| "00000000000000000000000000000000".to_owned());
                    let body = encode_string(&id);
                    let _ = self
                        .conn
                        .send_method_return(sender, msg.serial, Some("s"), &body);
                }
            }
            (INTROSPECTABLE_IFACE, "Introspect") => {
                if wants_reply {
                    let xml = if path == "/" {
                        ROOT_INTROSPECT_XML
                    } else {
                        SNI_INTROSPECT_XML
                    };
                    let body = encode_string(xml);
                    let _ = self
                        .conn
                        .send_method_return(sender, msg.serial, Some("s"), &body);
                }
            }
            (PROPERTIES_IFACE, "Get") if path == SNI_PATH => {
                let parsed = decode_two_strings(&msg.body, msg.little_endian);
                if let Some((prop_iface, prop_name)) = parsed
                    && (prop_iface == SNI_IFACE || prop_iface.is_empty())
                    && is_known_property(&prop_name)
                {
                    if wants_reply {
                        let mut body = Vec::new();
                        write_property_variant(&mut body, &self.config, &prop_name);
                        let _ = self
                            .conn
                            .send_method_return(sender, msg.serial, Some("v"), &body);
                    }
                } else if wants_reply {
                    let _ = self.conn.send_error(
                        sender,
                        msg.serial,
                        "org.freedesktop.DBus.Error.UnknownProperty",
                        "unknown StatusNotifierItem property",
                    );
                }
            }
            (PROPERTIES_IFACE, "GetAll") if path == SNI_PATH => {
                let prop_iface = decode_string(&msg.body, msg.little_endian).unwrap_or_default();
                if prop_iface == SNI_IFACE || prop_iface.is_empty() {
                    if wants_reply {
                        let body = encode_properties_map(&self.config);
                        let _ = self
                            .conn
                            .send_method_return(sender, msg.serial, Some("a{sv}"), &body);
                    }
                } else if wants_reply {
                    let _ = self.conn.send_error(
                        sender,
                        msg.serial,
                        "org.freedesktop.DBus.Error.UnknownInterface",
                        "unknown interface",
                    );
                }
            }
            (PROPERTIES_IFACE, "Set") => {
                if wants_reply {
                    let _ = self.conn.send_error(
                        sender,
                        msg.serial,
                        "org.freedesktop.DBus.Error.PropertyReadOnly",
                        "StatusNotifierItem properties are read-only",
                    );
                }
            }
            (SNI_IFACE, "Activate") if path == SNI_PATH => {
                // Reply before restarting Plasma Shell so the panel does not wait
                // on a response from a process that is tearing down the panel.
                if wants_reply {
                    let _ = self.conn.send_method_return(sender, msg.serial, None, &[]);
                }
                return on_activate();
            }
            (
                SNI_IFACE,
                "ContextMenu" | "SecondaryActivate" | "Scroll" | "ProvideXdgActivationToken",
            ) if path == SNI_PATH => {
                if wants_reply {
                    let _ = self.conn.send_method_return(sender, msg.serial, None, &[]);
                }
            }
            _ => {
                if wants_reply {
                    let _ = self.conn.send_error(
                        sender,
                        msg.serial,
                        "org.freedesktop.DBus.Error.UnknownMethod",
                        &format!("unknown method {iface}.{member} on {path}"),
                    );
                }
            }
        }
        false
    }
}

enum HeaderValue<'a> {
    Path(&'a str),
    Str(&'a str),
    U32(u32),
}

#[derive(Default)]
struct ParsedHeaders {
    path: Option<String>,
    interface: Option<String>,
    member: Option<String>,
    error_name: Option<String>,
    reply_serial: Option<u32>,
    destination: Option<String>,
    sender: Option<String>,
    signature: Option<String>,
}

fn align_buf(buf: &mut Vec<u8>, align: usize) {
    let rem = buf.len() % align;
    if rem != 0 {
        buf.resize(buf.len() + (align - rem), 0);
    }
}

fn align_read(pos: &mut usize, align: usize) {
    let rem = *pos % align;
    if rem != 0 {
        *pos += align - rem;
    }
}

fn write_u32(buf: &mut Vec<u8>, value: u32) {
    align_buf(buf, 4);
    buf.extend_from_slice(&value.to_le_bytes());
}

fn write_i32(buf: &mut Vec<u8>, value: i32) {
    align_buf(buf, 4);
    buf.extend_from_slice(&value.to_le_bytes());
}

fn write_bool(buf: &mut Vec<u8>, value: bool) {
    write_u32(buf, u32::from(value));
}

fn write_string(buf: &mut Vec<u8>, value: &str) {
    align_buf(buf, 4);
    buf.extend_from_slice(&(value.len() as u32).to_le_bytes());
    buf.extend_from_slice(value.as_bytes());
    buf.push(0);
}

fn write_sig(buf: &mut Vec<u8>, sig: &str) {
    buf.push(sig.len() as u8);
    buf.extend_from_slice(sig.as_bytes());
    buf.push(0);
}

fn write_empty_array(buf: &mut Vec<u8>, element_align: usize) {
    write_u32(buf, 0);
    align_buf(buf, element_align);
}

fn is_known_property(name: &str) -> bool {
    SNI_PROPERTY_NAMES.contains(&name)
}

fn write_property_variant(buf: &mut Vec<u8>, config: &SniItemConfig, name: &str) {
    match name {
        "Category" => {
            write_sig(buf, "s");
            write_string(buf, "ApplicationStatus");
        }
        "Id" => {
            write_sig(buf, "s");
            write_string(buf, &config.id);
        }
        "Title" => {
            write_sig(buf, "s");
            write_string(buf, &config.title);
        }
        "Status" => {
            write_sig(buf, "s");
            write_string(buf, "Active");
        }
        "WindowId" => {
            write_sig(buf, "i");
            write_i32(buf, 0);
        }
        "IconThemePath" => {
            write_sig(buf, "s");
            write_string(buf, &config.icon_theme_path);
        }
        "IconName" => {
            write_sig(buf, "s");
            write_string(buf, &config.icon_name);
        }
        "IconPixmap" | "OverlayIconPixmap" | "AttentionIconPixmap" => {
            write_sig(buf, "a(iiay)");
            write_empty_array(buf, 8);
        }
        "OverlayIconName" | "AttentionIconName" | "AttentionMovieName" => {
            write_sig(buf, "s");
            write_string(buf, "");
        }
        "ToolTip" => {
            write_sig(buf, "(sa(iiay)ss)");
            align_buf(buf, 8);
            write_string(buf, &config.icon_name);
            write_empty_array(buf, 8);
            write_string(buf, &config.tooltip_title);
            write_string(buf, &config.tooltip_body);
        }
        "ItemIsMenu" => {
            write_sig(buf, "b");
            write_bool(buf, false);
        }
        "Menu" => {
            write_sig(buf, "o");
            write_string(buf, "/");
        }
        _ => {}
    }
}

fn encode_properties_map(config: &SniItemConfig) -> Vec<u8> {
    let mut body = Vec::with_capacity(512);
    body.extend_from_slice(&0u32.to_le_bytes());
    align_buf(&mut body, 8);
    let array_start = body.len();
    for name in SNI_PROPERTY_NAMES {
        align_buf(&mut body, 8);
        write_string(&mut body, name);
        write_property_variant(&mut body, config, name);
    }
    let array_len = (body.len() - array_start) as u32;
    body[0..4].copy_from_slice(&array_len.to_le_bytes());
    body
}

fn build_message(
    msg_type: u8,
    flags: u8,
    serial: u32,
    fields: &[(u8, HeaderValue<'_>)],
    body: &[u8],
    body_sig: Option<&str>,
) -> Vec<u8> {
    let mut msg = Vec::with_capacity(128 + body.len());
    msg.extend_from_slice(&[b'l', msg_type, flags, 1]);
    msg.extend_from_slice(&(body.len() as u32).to_le_bytes());
    msg.extend_from_slice(&serial.to_le_bytes());
    msg.extend_from_slice(&0u32.to_le_bytes());
    let fields_start = msg.len();
    for (code, value) in fields {
        align_buf(&mut msg, 8);
        msg.push(*code);
        match value {
            HeaderValue::Path(s) => {
                write_sig(&mut msg, "o");
                write_string(&mut msg, s);
            }
            HeaderValue::Str(s) => {
                write_sig(&mut msg, "s");
                write_string(&mut msg, s);
            }
            HeaderValue::U32(v) => {
                write_sig(&mut msg, "u");
                write_u32(&mut msg, *v);
            }
        }
    }
    if let Some(sig) = body_sig.filter(|s| !s.is_empty()) {
        align_buf(&mut msg, 8);
        msg.push(FIELD_SIGNATURE);
        write_sig(&mut msg, "g");
        write_sig(&mut msg, sig);
    }
    let fields_len = (msg.len() - fields_start) as u32;
    msg[12..16].copy_from_slice(&fields_len.to_le_bytes());
    align_buf(&mut msg, 8);
    msg.extend_from_slice(body);
    msg
}

pub fn encode_string(value: &str) -> Vec<u8> {
    let mut buf = Vec::with_capacity(value.len() + 5);
    write_string(&mut buf, value);
    buf
}

pub fn encode_i32_pair(x: i32, y: i32) -> Vec<u8> {
    let mut buf = Vec::with_capacity(8);
    write_i32(&mut buf, x);
    write_i32(&mut buf, y);
    buf
}

pub fn decode_string(body: &[u8], little_endian: bool) -> Option<String> {
    let mut pos = 0;
    read_string(body, &mut pos, little_endian)
}

fn decode_two_strings(body: &[u8], little_endian: bool) -> Option<(String, String)> {
    let mut pos = 0;
    let a = read_string(body, &mut pos, little_endian)?;
    let b = read_string(body, &mut pos, little_endian)?;
    Some((a, b))
}

fn decode_three_strings(body: &[u8], little_endian: bool) -> Option<(String, String, String)> {
    let mut pos = 0;
    let a = read_string(body, &mut pos, little_endian)?;
    let b = read_string(body, &mut pos, little_endian)?;
    let c = read_string(body, &mut pos, little_endian)?;
    Some((a, b, c))
}

pub fn decode_properties_dict(
    body: &[u8],
    little_endian: bool,
) -> Option<BTreeMap<String, SniValue>> {
    let mut pos = 0;
    let array_len = read_u32_at(body, pos, little_endian)? as usize;
    pos += 4;
    align_read(&mut pos, 8);
    let end = pos.checked_add(array_len)?;
    if end > body.len() {
        return None;
    }
    let mut map = BTreeMap::new();
    while pos < end {
        align_read(&mut pos, 8);
        if pos >= end {
            break;
        }
        let key = read_string(body, &mut pos, little_endian)?;
        let sig = read_signature(body, &mut pos)?;
        let value = match sig.as_str() {
            "s" | "o" => SniValue::Str(read_string(body, &mut pos, little_endian)?),
            "b" => {
                align_read(&mut pos, 4);
                let raw = read_u32_at(body, pos, little_endian)?;
                pos += 4;
                SniValue::Bool(raw != 0)
            }
            "i" => {
                align_read(&mut pos, 4);
                let raw = read_u32_at(body, pos, little_endian)? as i32;
                pos += 4;
                SniValue::I32(raw)
            }
            "a(iiay)" => {
                align_read(&mut pos, 4);
                let inner_len = read_u32_at(body, pos, little_endian)? as usize;
                pos += 4;
                align_read(&mut pos, 8);
                pos = pos.checked_add(inner_len)?;
                SniValue::EmptyArray
            }
            "(sa(iiay)ss)" => {
                align_read(&mut pos, 8);
                let icon = read_string(body, &mut pos, little_endian)?;
                align_read(&mut pos, 4);
                let inner_len = read_u32_at(body, pos, little_endian)? as usize;
                pos += 4;
                align_read(&mut pos, 8);
                pos = pos.checked_add(inner_len)?;
                let title = read_string(body, &mut pos, little_endian)?;
                let text = read_string(body, &mut pos, little_endian)?;
                SniValue::ToolTip {
                    icon,
                    title,
                    body: text,
                }
            }
            _ => return None,
        };
        map.insert(key, value);
    }
    Some(map)
}

fn read_u32_at(buf: &[u8], pos: usize, little_endian: bool) -> Option<u32> {
    let end = pos.checked_add(4)?;
    let bytes: [u8; 4] = buf.get(pos..end)?.try_into().ok()?;
    Some(if little_endian {
        u32::from_le_bytes(bytes)
    } else {
        u32::from_be_bytes(bytes)
    })
}

fn read_string(buf: &[u8], pos: &mut usize, little_endian: bool) -> Option<String> {
    align_read(pos, 4);
    let len = read_u32_at(buf, *pos, little_endian)? as usize;
    *pos += 4;
    let end = pos.checked_add(len)?;
    if end >= buf.len() || buf[end] != 0 {
        return None;
    }
    let value = std::str::from_utf8(&buf[*pos..end]).ok()?.to_owned();
    *pos = end + 1;
    Some(value)
}

fn read_signature(buf: &[u8], pos: &mut usize) -> Option<String> {
    let len = *buf.get(*pos)? as usize;
    *pos += 1;
    let end = pos.checked_add(len)?;
    if end >= buf.len() || buf[end] != 0 {
        return None;
    }
    let value = std::str::from_utf8(&buf[*pos..end]).ok()?.to_owned();
    *pos = end + 1;
    Some(value)
}

fn skip_value(buf: &[u8], pos: &mut usize, sig: &str, little_endian: bool) -> Option<()> {
    match sig {
        "y" => {
            *pos = pos.checked_add(1)?;
        }
        "n" | "q" => {
            align_read(pos, 2);
            *pos = pos.checked_add(2)?;
        }
        "b" | "i" | "u" | "h" => {
            align_read(pos, 4);
            *pos = pos.checked_add(4)?;
        }
        "x" | "t" | "d" => {
            align_read(pos, 8);
            *pos = pos.checked_add(8)?;
        }
        "s" | "o" => {
            let _ = read_string(buf, pos, little_endian)?;
        }
        "g" => {
            let _ = read_signature(buf, pos)?;
        }
        _ => return None,
    }
    Some(())
}

fn parse_header_fields(fields: &[u8], little_endian: bool) -> Option<ParsedHeaders> {
    let mut out = ParsedHeaders::default();
    let mut pos = 0usize;
    while pos < fields.len() {
        align_read(&mut pos, 8);
        if pos >= fields.len() {
            break;
        }
        let code = fields[pos];
        pos += 1;
        let sig = read_signature(fields, &mut pos)?;
        match (code, sig.as_str()) {
            (FIELD_PATH, "o") => out.path = Some(read_string(fields, &mut pos, little_endian)?),
            (FIELD_INTERFACE, "s") => {
                out.interface = Some(read_string(fields, &mut pos, little_endian)?)
            }
            (FIELD_MEMBER, "s") => out.member = Some(read_string(fields, &mut pos, little_endian)?),
            (FIELD_ERROR_NAME, "s") => {
                out.error_name = Some(read_string(fields, &mut pos, little_endian)?)
            }
            (FIELD_REPLY_SERIAL, "u") => {
                align_read(&mut pos, 4);
                out.reply_serial = Some(read_u32_at(fields, pos, little_endian)?);
                pos += 4;
            }
            (FIELD_DESTINATION, "s") => {
                out.destination = Some(read_string(fields, &mut pos, little_endian)?)
            }
            (FIELD_SENDER, "s") => out.sender = Some(read_string(fields, &mut pos, little_endian)?),
            (FIELD_SIGNATURE, "g") => out.signature = Some(read_signature(fields, &mut pos)?),
            _ => skip_value(fields, &mut pos, &sig, little_endian)?,
        }
    }
    Some(out)
}

fn authenticate_external(stream: &mut UnixStream) -> Result<(), String> {
    let uid = unsafe { libc::geteuid() }.to_string();
    let uid_hex = crate::hex_encode(uid.as_bytes());
    stream
        .write_all(b"\0")
        .and_then(|()| stream.write_all(format!("AUTH EXTERNAL {uid_hex}\r\n").as_bytes()))
        .and_then(|()| stream.flush())
        .map_err(|err| format!("D-Bus auth send failed: {err}"))?;
    let reply = read_auth_line(stream)?;
    if !reply.starts_with("OK ") {
        return Err(format!("D-Bus EXTERNAL auth rejected: {}", reply.trim()));
    }
    stream
        .write_all(b"BEGIN\r\n")
        .and_then(|()| stream.flush())
        .map_err(|err| format!("D-Bus BEGIN failed: {err}"))
}

fn read_auth_line(stream: &mut UnixStream) -> Result<String, String> {
    let mut line = Vec::with_capacity(64);
    let mut byte = [0u8; 1];
    loop {
        match stream.read(&mut byte) {
            Ok(0) => return Err("D-Bus server closed connection during auth".to_owned()),
            Ok(_) => {
                line.push(byte[0]);
                if byte[0] == b'\n' {
                    return String::from_utf8(line)
                        .map_err(|_| "D-Bus auth reply was not valid UTF-8".to_owned());
                }
                if line.len() > 4096 {
                    return Err("D-Bus auth reply exceeded maximum length".to_owned());
                }
            }
            Err(err) if err.kind() == io::ErrorKind::Interrupted => continue,
            Err(err) => return Err(format!("D-Bus auth read failed: {err}")),
        }
    }
}

fn percent_decode(input: &str) -> Result<String, String> {
    let bytes = input.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'%' {
            if i + 2 >= bytes.len() {
                return Err(format!("invalid percent-escape in D-Bus address '{input}'"));
            }
            let hi = (bytes[i + 1] as char)
                .to_digit(16)
                .ok_or_else(|| format!("invalid percent-escape in D-Bus address '{input}'"))?;
            let lo = (bytes[i + 2] as char)
                .to_digit(16)
                .ok_or_else(|| format!("invalid percent-escape in D-Bus address '{input}'"))?;
            out.push(((hi << 4) | lo) as u8);
            i += 3;
        } else {
            out.push(bytes[i]);
            i += 1;
        }
    }
    String::from_utf8(out).map_err(|_| format!("D-Bus address path is not UTF-8: '{input}'"))
}

fn connect_session_bus(override_addr: Option<&str>) -> Result<UnixStream, String> {
    let raw = override_addr
        .filter(|value| !value.is_empty())
        .map(str::to_owned)
        .or_else(|| {
            std::env::var("DBUS_SESSION_BUS_ADDRESS")
                .ok()
                .filter(|value| !value.is_empty())
        })
        .or_else(|| {
            std::env::var_os("XDG_RUNTIME_DIR")
                .filter(|value| !value.is_empty())
                .map(|dir| format!("unix:path={}/bus", std::path::PathBuf::from(dir).display()))
        })
        .ok_or_else(|| "DBUS_SESSION_BUS_ADDRESS and XDG_RUNTIME_DIR are unset".to_owned())?;
    let mut last_err = String::new();
    for entry in raw.split(';') {
        let Some(params) = entry.trim().strip_prefix("unix:") else {
            continue;
        };
        for param in params.split(',') {
            if let Some(encoded) = param.strip_prefix("path=") {
                let path = percent_decode(encoded)?;
                match UnixStream::connect(&path) {
                    Ok(stream) => return Ok(stream),
                    Err(err) => last_err = format!("{path}: {err}"),
                }
            } else if let Some(encoded) = param.strip_prefix("abstract=") {
                let name = percent_decode(encoded)?;
                #[cfg(target_os = "linux")]
                {
                    use std::os::linux::net::SocketAddrExt;
                    use std::os::unix::net::SocketAddr;
                    match SocketAddr::from_abstract_name(name.as_bytes())
                        .and_then(|addr| UnixStream::connect_addr(&addr))
                    {
                        Ok(stream) => return Ok(stream),
                        Err(err) => last_err = format!("abstract:{name}: {err}"),
                    }
                }
                #[cfg(not(target_os = "linux"))]
                {
                    last_err = format!("abstract sockets are unsupported: {name}");
                }
            }
        }
    }
    Err(if last_err.is_empty() {
        format!("no supported unix: transport in session bus address '{raw}'")
    } else {
        format!("could not connect to session D-Bus ({last_err})")
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{BufRead, BufReader};
    use std::process::{Child, Command, Stdio};
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::Arc;

    struct PrivateBus {
        child: Child,
        address: String,
    }

    impl PrivateBus {
        fn start() -> Option<Self> {
            let mut child = Command::new("dbus-daemon")
                .args(["--session", "--nofork", "--print-address=1"])
                .stdout(Stdio::piped())
                .stderr(Stdio::null())
                .spawn()
                .ok()?;
            let stdout = child.stdout.take()?;
            let mut line = String::new();
            BufReader::new(stdout).read_line(&mut line).ok()?;
            let address = line.trim().to_owned();
            if address.is_empty() {
                let _ = child.kill();
                let _ = child.wait();
                return None;
            }
            Some(Self { child, address })
        }
    }

    impl Drop for PrivateBus {
        fn drop(&mut self) {
            let _ = self.child.kill();
            let _ = self.child.wait();
        }
    }

    #[test]
    fn percent_decodes_dbus_socket_paths() {
        assert_eq!(
            percent_decode("/tmp/dbus%20socket%2F1").unwrap(),
            "/tmp/dbus socket/1"
        );
        assert!(percent_decode("/tmp/bad%2").is_err());
    }

    #[test]
    fn encodes_and_decodes_sni_properties_map_with_alignment() {
        let cfg = SniItemConfig {
            service_name: "org.kde.StatusNotifierItem-1-test".to_owned(),
            id: "commonui-installer-restart".to_owned(),
            title: "CommonUI Apps".to_owned(),
            icon_theme_path: "/tmp/icons".to_owned(),
            icon_name: "commonui-installer".to_owned(),
            tooltip_title: "CommonUI Apps".to_owned(),
            tooltip_body: "Click to restart Plasma Shell".to_owned(),
        };
        let body = encode_properties_map(&cfg);
        let parsed = decode_properties_dict(&body, true).expect("valid a{sv}");
        assert_eq!(parsed.get("IconName"), Some(&SniValue::Str("commonui-installer".to_owned())));
        assert_eq!(parsed.get("IconThemePath"), Some(&SniValue::Str("/tmp/icons".to_owned())));
        assert_eq!(parsed.get("ItemIsMenu"), Some(&SniValue::Bool(false)));
        assert_eq!(parsed.get("Menu"), Some(&SniValue::Str("/".to_owned())));
        assert_eq!(parsed.get("Status"), Some(&SniValue::Str("Active".to_owned())));
        assert_eq!(
            parsed.get("ToolTip"),
            Some(&SniValue::ToolTip {
                icon: "commonui-installer".to_owned(),
                title: "CommonUI Apps".to_owned(),
                body: "Click to restart Plasma Shell".to_owned(),
            })
        );
    }

    #[test]
    fn sni_server_registers_exposes_properties_and_activates_on_left_click() {
        let Some(bus) = PrivateBus::start() else {
            eprintln!("skipping SNI D-Bus test: dbus-daemon unavailable");
            return;
        };
        let mut watcher = DbusConnection::connect(Some(&bus.address)).expect("watcher connect");
        watcher.hello().expect("watcher hello");
        assert!(matches!(watcher.request_name(WATCHER_DEST), Ok(1 | 4)));

        let activated = Arc::new(AtomicBool::new(false));
        let activated_srv = Arc::clone(&activated);
        let server = SniServer::connect_and_register(
            SniItemConfig {
                service_name: format!("org.kde.StatusNotifierItem-{}-unit", std::process::id()),
                id: "commonui-installer-restart".to_owned(),
                title: "CommonUI Apps".to_owned(),
                icon_theme_path: "/tmp/commonui-icons".to_owned(),
                icon_name: "commonui-installer".to_owned(),
                tooltip_title: "CommonUI Apps".to_owned(),
                tooltip_body: "Restart Plasma Shell".to_owned(),
            },
            Some(&bus.address),
        )
        .expect("start SNI server");
        let handle = std::thread::spawn(move || {
            server.serve(move || {
                activated_srv.store(true, Ordering::SeqCst);
                true
            });
        });

        let reg = loop {
            let msg = watcher
                .next_message()
                .expect("RegisterStatusNotifierItem call");
            if msg.msg_type == MSG_METHOD_CALL {
                break msg;
            }
        };
        assert_eq!(reg.member.as_deref(), Some("RegisterStatusNotifierItem"));
        let service = decode_string(&reg.body, reg.little_endian).expect("service name");
        watcher
            .send_method_return(reg.sender.as_deref(), reg.serial, None, &[])
            .expect("reply RegisterStatusNotifierItem");

        let props_reply = watcher
            .call_method(
                &service,
                SNI_PATH,
                PROPERTIES_IFACE,
                "GetAll",
                Some("s"),
                &encode_string(SNI_IFACE),
            )
            .expect("GetAll");
        let props = decode_properties_dict(&props_reply.body, props_reply.little_endian)
            .expect("decode properties");
        assert_eq!(props.get("ItemIsMenu"), Some(&SniValue::Bool(false)));
        assert_eq!(props.get("Menu"), Some(&SniValue::Str("/".to_owned())));
        assert_eq!(props.get("IconName"), Some(&SniValue::Str("commonui-installer".to_owned())));
        assert_eq!(
            props.get("IconThemePath"),
            Some(&SniValue::Str("/tmp/commonui-icons".to_owned()))
        );

        watcher
            .call_method(
                &service,
                SNI_PATH,
                SNI_IFACE,
                "Activate",
                Some("ii"),
                &encode_i32_pair(0, 0),
            )
            .expect("Activate");
        handle.join().expect("SNI thread exited cleanly");
        assert!(activated.load(Ordering::SeqCst));
    }
}
