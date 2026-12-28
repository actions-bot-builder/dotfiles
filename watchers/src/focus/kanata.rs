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

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Read;
    use std::net::TcpListener;
    use std::thread;

    #[test]
    fn send_layer_sends_change_layer_json_and_closes_write_half() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap().to_string();
        let receiver = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let mut payload = String::new();
            stream.read_to_string(&mut payload).unwrap();
            payload
        });

        send_layer(&addr, "gaming_calltoarms").unwrap();
        let payload = receiver.join().unwrap();
        let parsed: serde_json::Value = serde_json::from_str(&payload).unwrap();
        assert_eq!(
            parsed,
            serde_json::json!({"ChangeLayer": {"new": "gaming_calltoarms"}})
        );
    }

    #[test]
    fn send_raw_rejects_invalid_address() {
        let err = send_raw("not a socket address", "{}").unwrap_err();
        assert_eq!(err.kind(), io::ErrorKind::InvalidInput);
    }
}
