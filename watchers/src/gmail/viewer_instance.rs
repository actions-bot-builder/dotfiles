//! Per-user activation handoff for the single Gmail viewer window.

use rust_common::fs_util::FileLock;
use serde::{Deserialize, Serialize};
use std::fs;
use std::io::{self, BufRead, Read, Write};
use std::os::unix::fs::{DirBuilderExt, FileTypeExt, MetadataExt, PermissionsExt};
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::{Path, PathBuf};
use std::sync::mpsc::Sender;
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

const LOCK_NAME: &str = "watchers-gmail-viewer.lock";
const SOCKET_NAME: &str = "watchers-gmail-viewer.sock";
const MAX_REQUEST_BYTES: u64 = 4096;
const CONNECT_TIMEOUT: Duration = Duration::from_secs(2);

#[derive(Clone, Debug, Deserialize, PartialEq, Eq, Serialize)]
pub(super) struct Activation {
    pub account: String,
    pub mail_id: Option<String>,
}

#[derive(Deserialize, Serialize)]
#[serde(tag = "type", rename_all = "snake_case")]
enum Request {
    Activate(Activation),
    Shutdown,
}

pub(super) struct ViewerInstanceGuard {
    _lock: FileLock,
    socket_path: PathBuf,
    listener_thread: Option<JoinHandle<()>>,
}

impl ViewerInstanceGuard {
    pub fn start_or_activate(
        cache_root: &Path,
        activation: Activation,
        activations: Sender<Activation>,
    ) -> Result<Option<Self>, String> {
        let runtime_dir = runtime_dir(cache_root)?;
        Self::start_or_activate_at(&runtime_dir, activation, activations)
    }

    fn start_or_activate_at(
        runtime_dir: &Path,
        activation: Activation,
        activations: Sender<Activation>,
    ) -> Result<Option<Self>, String> {
        ensure_private_directory(runtime_dir)?;
        let lock_path = runtime_dir.join(LOCK_NAME);
        let socket_path = runtime_dir.join(SOCKET_NAME);
        let Some(lock) = FileLock::try_acquire_exclusive(&lock_path, "Gmail viewer lock")? else {
            send_request(&socket_path, Request::Activate(activation), true)?;
            return Ok(None);
        };

        remove_stale_socket(&socket_path)?;
        let listener = UnixListener::bind(&socket_path)
            .map_err(|error| format!("could not listen on {}: {error}", socket_path.display()))?;
        if let Err(error) = fs::set_permissions(&socket_path, fs::Permissions::from_mode(0o600)) {
            let _ = fs::remove_file(&socket_path);
            return Err(format!(
                "could not secure Gmail viewer socket {}: {error}",
                socket_path.display()
            ));
        }
        let listener_thread = match thread::Builder::new()
            .name("gmail-viewer-ipc".to_string())
            .spawn(move || serve(listener, activations))
        {
            Ok(thread) => thread,
            Err(error) => {
                let _ = fs::remove_file(&socket_path);
                return Err(format!(
                    "could not start Gmail viewer IPC listener: {error}"
                ));
            }
        };
        Ok(Some(Self {
            _lock: lock,
            socket_path,
            listener_thread: Some(listener_thread),
        }))
    }
}

impl Drop for ViewerInstanceGuard {
    fn drop(&mut self) {
        if let Err(error) = send_request(&self.socket_path, Request::Shutdown, false) {
            eprintln!("watchers mail: could not stop viewer IPC listener: {error}");
        }
        if self
            .listener_thread
            .take()
            .is_some_and(|thread| thread.join().is_err())
        {
            eprintln!("watchers mail: Gmail viewer IPC listener panicked");
        }
        if let Err(error) = fs::remove_file(&self.socket_path) {
            if error.kind() != io::ErrorKind::NotFound {
                eprintln!(
                    "watchers mail: could not remove viewer socket {}: {error}",
                    self.socket_path.display()
                );
            }
        }
    }
}

fn runtime_dir(cache_root: &Path) -> Result<PathBuf, String> {
    if let Some(path) = std::env::var_os("XDG_RUNTIME_DIR").filter(|value| !value.is_empty()) {
        return Ok(PathBuf::from(path));
    }
    let path = cache_root.join("viewer-runtime");
    fs::create_dir_all(cache_root)
        .map_err(|error| format!("could not create {}: {error}", cache_root.display()))?;
    match fs::symlink_metadata(&path) {
        Ok(_) => {}
        Err(error) if error.kind() == io::ErrorKind::NotFound => {
            match fs::DirBuilder::new().mode(0o700).create(&path) {
                Ok(()) => {}
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists => {}
                Err(error) => {
                    return Err(format!("could not create {}: {error}", path.display()));
                }
            }
        }
        Err(error) => {
            return Err(format!("could not inspect {}: {error}", path.display()));
        }
    }
    ensure_private_directory(&path)?;
    Ok(path)
}

fn ensure_private_directory(path: &Path) -> Result<(), String> {
    let metadata = fs::symlink_metadata(path).map_err(|error| {
        format!(
            "could not inspect runtime directory {}: {error}",
            path.display()
        )
    })?;
    if !metadata.file_type().is_dir()
        || metadata.uid() != unsafe { libc::geteuid() }
        || metadata.mode() & 0o077 != 0
    {
        return Err(format!(
            "Gmail viewer runtime directory {} must be a private directory owned by this user",
            path.display()
        ));
    }
    let socket_path_len = path.join(SOCKET_NAME).as_os_str().as_encoded_bytes().len();
    if socket_path_len >= 108 {
        return Err(format!(
            "Gmail viewer socket path is too long: {}",
            path.display()
        ));
    }
    Ok(())
}

fn remove_stale_socket(path: &Path) -> Result<(), String> {
    match fs::symlink_metadata(path) {
        Ok(metadata) if metadata.file_type().is_socket() => fs::remove_file(path)
            .map_err(|error| format!("could not remove stale socket {}: {error}", path.display())),
        Ok(_) => Err(format!(
            "refusing to replace non-socket Gmail viewer path {}",
            path.display()
        )),
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(()),
        Err(error) => Err(format!(
            "could not inspect Gmail viewer socket {}: {error}",
            path.display()
        )),
    }
}

fn send_request(path: &Path, request: Request, retry: bool) -> Result<(), String> {
    let deadline = Instant::now()
        + if retry {
            CONNECT_TIMEOUT
        } else {
            Duration::from_millis(250)
        };
    let mut stream = loop {
        match UnixStream::connect(path) {
            Ok(stream) => break stream,
            Err(error)
                if retry
                    && Instant::now() < deadline
                    && matches!(
                        error.kind(),
                        io::ErrorKind::NotFound | io::ErrorKind::ConnectionRefused
                    ) =>
            {
                thread::sleep(Duration::from_millis(10));
            }
            Err(error) => {
                return Err(format!(
                    "could not connect to Gmail viewer socket {}: {error}",
                    path.display()
                ));
            }
        }
    };
    stream
        .set_read_timeout(Some(Duration::from_secs(2)))
        .map_err(|error| format!("could not set Gmail viewer IPC timeout: {error}"))?;
    serde_json::to_writer(&mut stream, &request)
        .map_err(|error| format!("could not encode Gmail viewer activation: {error}"))?;
    stream
        .write_all(b"\n")
        .map_err(|error| format!("could not send Gmail viewer activation: {error}"))?;
    let mut response = String::new();
    io::BufReader::new(stream)
        .take(64)
        .read_line(&mut response)
        .map_err(|error| format!("could not read Gmail viewer activation response: {error}"))?;
    if response.trim() != "OK" {
        return Err(format!(
            "Gmail viewer rejected activation request: {}",
            response.trim()
        ));
    }
    Ok(())
}

fn serve(listener: UnixListener, activations: Sender<Activation>) {
    loop {
        let (mut stream, _) = match listener.accept() {
            Ok(connection) => connection,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => {
                eprintln!("watchers mail: Gmail viewer IPC accept failed: {error}");
                return;
            }
        };
        if let Err(error) = stream.set_read_timeout(Some(Duration::from_secs(2))) {
            eprintln!("watchers mail: could not set viewer IPC timeout: {error}");
            continue;
        }
        let reader = match stream.try_clone() {
            Ok(reader) => reader,
            Err(error) => {
                eprintln!("watchers mail: could not read viewer IPC request: {error}");
                respond(&mut stream, b"ERR\n");
                continue;
            }
        };
        let mut line = String::new();
        let read_result = io::BufReader::new(reader)
            .take(MAX_REQUEST_BYTES)
            .read_line(&mut line);
        if let Err(error) = read_result {
            eprintln!("watchers mail: could not read viewer IPC request: {error}");
            respond(&mut stream, b"ERR\n");
            continue;
        }
        let request: Request = match serde_json::from_str(line.trim()) {
            Ok(request) => request,
            Err(error) => {
                eprintln!("watchers mail: invalid viewer IPC request: {error}");
                respond(&mut stream, b"ERR\n");
                continue;
            }
        };
        match request {
            Request::Activate(activation) if valid_activation(&activation) => {
                if activations.send(activation).is_err() {
                    respond(&mut stream, b"ERR\n");
                    return;
                }
                respond(&mut stream, b"OK\n");
            }
            Request::Activate(_) => {
                respond(&mut stream, b"ERR\n");
            }
            Request::Shutdown => {
                respond(&mut stream, b"OK\n");
                return;
            }
        }
    }
}

fn respond(stream: &mut UnixStream, response: &[u8]) {
    if let Err(error) = stream.write_all(response) {
        eprintln!("watchers mail: could not acknowledge viewer IPC request: {error}");
    }
}

fn valid_activation(activation: &Activation) -> bool {
    !activation.account.is_empty()
        && activation.account.len() <= 64
        && activation
            .mail_id
            .as_ref()
            .map_or(true, |mail_id| !mail_id.is_empty() && mail_id.len() <= 128)
}

#[cfg(test)]
mod tests {
    use super::{Activation, ViewerInstanceGuard};
    use std::fs;
    use std::os::unix::fs::PermissionsExt;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::sync::mpsc;
    use std::time::Duration;

    static NEXT_DIR: AtomicU64 = AtomicU64::new(1);

    struct TempDir(PathBuf);

    impl TempDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-gmail-viewer-instance-{}-{}",
                std::process::id(),
                NEXT_DIR.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir(&path).expect("create test directory");
            fs::set_permissions(&path, fs::Permissions::from_mode(0o700))
                .expect("secure test directory");
            Self(path)
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn later_launches_activate_the_primary_and_lock_releases_on_drop() {
        let dir = TempDir::new();
        let (sender, receiver) = mpsc::channel();
        let activation = Activation {
            account: "user".to_string(),
            mail_id: Some("42-8".to_string()),
        };
        let primary =
            ViewerInstanceGuard::start_or_activate_at(&dir.0, activation.clone(), sender.clone())
                .expect("start primary")
                .expect("primary instance");

        assert!(ViewerInstanceGuard::start_or_activate_at(
            &dir.0,
            activation.clone(),
            sender.clone()
        )
        .expect("forward to primary")
        .is_none());
        assert_eq!(
            receiver.recv_timeout(Duration::from_secs(1)).unwrap(),
            activation
        );

        drop(primary);
        assert!(
            ViewerInstanceGuard::start_or_activate_at(&dir.0, activation, sender)
                .expect("start after shutdown")
                .is_some()
        );
    }
}
