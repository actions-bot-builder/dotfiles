//! Shared blocking D-Bus connections for RPC callers.
//!
//! Sharing one session connection and one system connection across short RPC
//! callers avoids spawning dozens of extra `zbus`/`async-io` internal threads
//! and keeping duplicate socket buffers resident.

use std::sync::{Mutex, OnceLock};
use std::time::Duration;
use zbus::blocking::connection::Builder;
use zbus::blocking::Connection;

const METHOD_TIMEOUT: Duration = Duration::from_secs(8);

static SESSION: OnceLock<Mutex<Option<Connection>>> = OnceLock::new();
static SYSTEM: OnceLock<Mutex<Option<Connection>>> = OnceLock::new();

pub(crate) fn session() -> Option<Connection> {
    let cell = SESSION.get_or_init(|| Mutex::new(None));
    let mut guard = cell.lock().unwrap_or_else(|p| p.into_inner());
    if guard.is_none() {
        *guard = Builder::session()
            .ok()?
            .method_timeout(METHOD_TIMEOUT)
            .build()
            .ok();
    }
    guard.clone()
}

pub(crate) fn clear_session() {
    if let Some(cell) = SESSION.get() {
        *cell.lock().unwrap_or_else(|p| p.into_inner()) = None;
    }
}

pub(crate) fn system() -> Option<Connection> {
    let cell = SYSTEM.get_or_init(|| Mutex::new(None));
    let mut guard = cell.lock().unwrap_or_else(|p| p.into_inner());
    if guard.is_none() {
        *guard = Builder::system()
            .ok()?
            .method_timeout(METHOD_TIMEOUT)
            .build()
            .ok();
    }
    guard.clone()
}

pub(crate) fn clear_system() {
    if let Some(cell) = SYSTEM.get() {
        *cell.lock().unwrap_or_else(|p| p.into_inner()) = None;
    }
}
