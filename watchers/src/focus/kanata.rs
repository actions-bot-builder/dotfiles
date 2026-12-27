//! Minimal client for Kanata's TCP control port.

use std::io::{self, Write};
use std::net::{Shutdown, TcpStream};
use std::time::Duration;

const TIMEOUT: Duration = Duration::from_millis(250);

/// Switches Kanata to `layer`.
///
/// A fresh short-lived connection is used per change (mirroring the old
/// `/dev/tcp` writer): Kanata applies a command once the sender closes.
pub fn send_layer(addr: &str, layer: &str) -> io::Result<()> {
    let payload = serde_json::json!({ "ChangeLayer": { "new": layer } }).to_string();
    send_raw(addr, &payload)
}

pub fn send_raw(addr: &str, payload: &str) -> io::Result<()> {
    let addr = addr
        .parse()
        .map_err(|err| io::Error::new(io::ErrorKind::InvalidInput, err))?;
    let mut stream = TcpStream::connect_timeout(&addr, TIMEOUT)?;
    stream.set_write_timeout(Some(TIMEOUT))?;
    stream.write_all(payload.as_bytes())?;
    stream.shutdown(Shutdown::Write)?;
    Ok(())
}
