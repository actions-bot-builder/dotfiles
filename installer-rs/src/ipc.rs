use crate::config::{CONFIG_DIRECTORY, DEFAULT_REPO, xdg_data_home};
use crate::{FileLock, sha256_hex};
use serde_json::{Value, json};
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::os::unix::fs::PermissionsExt;
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

#[derive(Debug, Clone)]
pub struct IpcEndpoints {
    pub socket_path: PathBuf,
    pub lock_path: PathBuf,
}

impl IpcEndpoints {
    pub fn for_instance(data_home: &Path, repo: &str, isolated: bool) -> Self {
        let uid = unsafe { libc::getuid() };
        let default_home = xdg_data_home().ok();
        let non_default_home = default_home.as_deref() != Some(data_home);
        let identity = if isolated || non_default_home || repo != DEFAULT_REPO {
            let key = format!("{}\0{repo}", crate::canonical_lexical(data_home).display());
            sha256_hex(key.as_bytes())[..12].to_owned()
        } else {
            String::new()
        };
        let runtime_dir = std::env::var_os("XDG_RUNTIME_DIR")
            .filter(|_| identity.is_empty())
            .map(PathBuf::from)
            .unwrap_or_else(|| data_home.join(CONFIG_DIRECTORY));
        let (sock_name, lock_name) = if identity.is_empty() {
            (
                format!("commonui-installer-{uid}.sock"),
                format!("commonui-installer-{uid}.lock"),
            )
        } else {
            (format!("d-{identity}.sock"), format!("d-{identity}.lock"))
        };
        let mut socket_path = runtime_dir.join(&sock_name);
        let mut lock_path = runtime_dir.join(&lock_name);
        // Keep Unix domain socket paths safely below Linux's 108-byte SUN_LEN limit.
        if socket_path.as_os_str().len() >= 100 {
            let short_tag = if identity.is_empty() {
                format!("{uid}")
            } else {
                format!("{uid}-{identity}")
            };
            let fallback_dir = std::env::temp_dir();
            socket_path = fallback_dir.join(format!("cui-{short_tag}.sock"));
            lock_path = fallback_dir.join(format!("cui-{short_tag}.lock"));
        }
        Self { socket_path, lock_path }
    }
}

pub struct SingleInstance {
    listener: Option<UnixListener>,
    lock: Option<FileLock>,
    socket_path: PathBuf,
    pub is_primary: bool,
}

const INSTANCE_LOCK_RETRY_WINDOW: Duration = Duration::from_millis(250);
const INSTANCE_LOCK_RETRY_INTERVAL: Duration = Duration::from_millis(10);

impl SingleInstance {
    pub fn acquire(endpoints: &IpcEndpoints) -> Result<Self, String> {
        // Retry briefly so a transient shared probe from a concurrent CLI call
        // cannot make a starting daemon falsely conclude another daemon is running.
        let deadline = Instant::now() + INSTANCE_LOCK_RETRY_WINDOW;
        let lock = loop {
            if let Some(lock) = FileLock::try_acquire_exclusive(&endpoints.lock_path, "instance lock")? {
                break lock;
            }
            if Instant::now() >= deadline {
                return Ok(Self {
                    listener: None,
                    lock: None,
                    socket_path: endpoints.socket_path.clone(),
                    is_primary: false,
                });
            }
            std::thread::sleep(INSTANCE_LOCK_RETRY_INTERVAL);
        };
        if let Some(parent) = endpoints.socket_path.parent() {
            fs::create_dir_all(parent).map_err(|e| format!("could not create socket dir: {e}"))?;
        }
        if fs::symlink_metadata(&endpoints.socket_path).is_ok() {
            let _ = fs::remove_file(&endpoints.socket_path);
        }
        let listener = UnixListener::bind(&endpoints.socket_path)
            .map_err(|e| format!("could not bind instance socket: {e}"))?;
        let _ = fs::set_permissions(&endpoints.socket_path, fs::Permissions::from_mode(0o600));
        listener
            .set_nonblocking(true)
            .map_err(|e| format!("could not set socket nonblocking: {e}"))?;
        Ok(Self {
            listener: Some(listener),
            lock: Some(lock),
            socket_path: endpoints.socket_path.clone(),
            is_primary: true,
        })
    }

    pub fn poll_request(&self) -> Option<(String, Option<String>, UnixStream)> {
        let listener = self.listener.as_ref()?;
        let (stream, _) = listener.accept().ok()?;
        let _ = stream.set_nonblocking(false);
        let _ = stream.set_read_timeout(Some(Duration::from_millis(500)));
        let _ = stream.set_write_timeout(Some(Duration::from_millis(500)));
        let Ok(cloned) = stream.try_clone() else {
            return None;
        };
        let mut reader = BufReader::new(cloned);
        let mut line = String::new();
        if reader.read_line(&mut line).ok().unwrap_or(0) == 0 {
            return None;
        }
        let doc: Value = serde_json::from_str(line.trim()).unwrap_or(Value::Null);
        let req = doc
            .get("request")
            .or_else(|| doc.get("app_id"))
            .and_then(Value::as_str)?
            .to_owned();
        let arg = doc.get("arg").and_then(Value::as_str).map(str::to_owned);
        Some((req, arg, stream))
    }

    pub fn send_request_endpoints(
        endpoints: &IpcEndpoints,
        request: &str,
        arg: Option<&str>,
    ) -> Option<String> {
        Self::send_request_inner(&endpoints.socket_path, Some(&endpoints.lock_path), request, arg)
    }

    pub fn send_request(socket_path: &Path, request: &str, arg: Option<&str>) -> Option<String> {
        Self::send_request_inner(socket_path, None, request, arg)
    }

    fn send_request_inner(
        socket_path: &Path,
        lock_path: Option<&Path>,
        request: &str,
        arg: Option<&str>,
    ) -> Option<String> {
        let payload = format!(
            "{}\n",
            json!({
                "request": request,
                "app_id": request,
                "arg": arg,
            })
        );
        let deadline = Instant::now() + Duration::from_secs(2);
        while Instant::now() < deadline {
            if let Ok(mut stream) = UnixStream::connect(socket_path) {
                let _ = stream.set_write_timeout(Some(Duration::from_millis(500)));
                let _ = stream.set_read_timeout(Some(Duration::from_secs(15)));
                if stream.write_all(payload.as_bytes()).is_ok() {
                    let _ = stream.flush();
                    let mut reply = String::new();
                    match BufReader::new(stream).read_line(&mut reply) {
                        Ok(n) if n > 0 => return Some(reply.trim().to_owned()),
                        _ => return None,
                    }
                }
            } else if let Some(lock) = lock_path
                && matches!(FileLock::is_locked(lock, "instance probe"), Ok(false))
            {
                // Lock is absent or unheld: no daemon is running or starting up.
                return None;
            }
            std::thread::sleep(Duration::from_millis(50));
        }
        None
    }

    pub fn release(&mut self) {
        if !self.is_primary {
            return;
        }
        self.listener.take();
        let _ = fs::remove_file(&self.socket_path);
        self.lock.take();
        self.is_primary = false;
    }
}

impl Drop for SingleInstance {
    fn drop(&mut self) {
        self.release();
    }
}
