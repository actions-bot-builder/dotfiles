//! End-to-end tests for dynamic userscript release delivery.

use ring::digest::{digest, SHA256};
use serde_json::Value;
use std::collections::{BTreeMap, BTreeSet};
use std::env;
use std::fs::{self, File};
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpListener, TcpStream};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};
use tiny_http::{Server, Response};

static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);

struct TempDir(PathBuf);

impl TempDir {
    fn new(name: &str) -> Self {
        let path = env::temp_dir().join(format!(
            "watchers-{name}-{}-{}",
            std::process::id(),
            NEXT_TEMP.fetch_add(1, Ordering::Relaxed)
        ));
        let _ = fs::remove_dir_all(&path);
        fs::create_dir_all(&path).unwrap();
        Self(path)
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[derive(Clone)]
struct ReleaseSet {
    manifest: Vec<u8>,
    assets: BTreeMap<String, Vec<u8>>,
}

struct ReleaseServer {
    address: SocketAddr,
    set: Arc<Mutex<ReleaseSet>>,
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl ReleaseServer {
    fn start(initial: ReleaseSet) -> Self {
        let server = Server::http("127.0.0.1:0").unwrap();
        let address = server.server_addr().to_ip().unwrap();
        let set = Arc::new(Mutex::new(initial));
        let stop = Arc::new(AtomicBool::new(false));
        let thread_set = Arc::clone(&set);
        let thread_stop = Arc::clone(&stop);
        let thread = thread::spawn(move || {
            while !thread_stop.load(Ordering::SeqCst) {
                let request = match server.recv_timeout(Duration::from_millis(50)) {
                    Ok(Some(request)) => request,
                    Ok(None) => continue,
                    Err(_) => break,
                };
                let path = request.url().split('?').next().unwrap_or("").to_owned();
                let snapshot = thread_set.lock().unwrap().clone();
                if path == "/userscripts-manifest.json" {
                    let _ = request.respond(Response::from_data(snapshot.manifest));
                } else if let Some(name) = path.strip_prefix('/') {
                    if let Some(body) = snapshot.assets.get(name) {
                        let _ = request.respond(Response::from_data(body.clone()));
                    } else {
                        let _ = request.respond(Response::empty(404));
                    }
                } else {
                    let _ = request.respond(Response::empty(404));
                }
            }
        });
        Self {
            address,
            set,
            stop,
            thread: Some(thread),
        }
    }

    fn replace(&self, release: ReleaseSet) {
        *self.set.lock().unwrap() = release;
    }
}

impl Drop for ReleaseServer {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::SeqCst);
        if let Some(thread) = self.thread.take() {
            let _ = thread.join();
        }
    }
}

struct ChildGuard {
    child: Child,
}

impl Drop for ChildGuard {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

fn repo_root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR"))
        .parent()
        .expect("watchers directory is inside the repository")
        .to_path_buf()
}

fn sha256_hex(bytes: &[u8]) -> String {
    digest(&SHA256, bytes)
        .as_ref()
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect()
}

fn write_script(
    project: &Path,
    relative: &str,
    name: &str,
    version: &str,
    marker: &str,
    dependency: Option<&str>,
) {
    let path = project.join(relative);
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent).unwrap();
    }
    let dependency = dependency
        .map(|dependency| format!("// @bundle-dependency {dependency}\n"))
        .unwrap_or_default();
    fs::write(
        path,
        format!(
            "// ==UserScript==\n// @name {name}\n// @version {version}\n{dependency}// ==/UserScript==\nwindow.__watchers_marker = \"{marker}\";\n"
        ),
    )
    .unwrap();
}

fn run_checked(command: &mut Command, label: &str) {
    let output = command
        .output()
        .unwrap_or_else(|error| panic!("could not run {label}: {error}"));
    assert!(
        output.status.success(),
        "{label} failed with {}\nstdout:\n{}\nstderr:\n{}",
        output.status,
        String::from_utf8_lossy(&output.stdout),
        String::from_utf8_lossy(&output.stderr)
    );
}

fn build_release(
    root: &Path,
    project: &Path,
    build_name: &str,
    release_commit: &str,
    expected: &[&str],
) -> ReleaseSet {
    let build_dir = root.join(format!("build-{build_name}"));
    let stage_zip = root.join(format!("stage-{build_name}.zip"));
    let release_dir = root.join(format!("release-{build_name}"));
    fs::create_dir_all(&build_dir).unwrap();
    fs::create_dir_all(&release_dir).unwrap();

    run_checked(
        Command::new("node")
            .arg(project.join("build.mjs"))
            .arg(&build_dir),
        "userscript build",
    );
    let bundler = repo_root().join("watchers/scripts/bundle_userscripts.py");
    run_checked(
        Command::new("python3")
            .arg(&bundler)
            .arg("--source")
            .arg(&build_dir)
            .arg("--output")
            .arg(&stage_zip),
        "userscript archive packaging",
    );
    run_checked(
        Command::new("python3")
            .arg(&bundler)
            .arg("--source")
            .arg(&stage_zip)
            .arg("--output")
            .arg(&release_dir)
            .arg("--extract-archive"),
        "userscript release extraction",
    );
    run_checked(
        Command::new("python3")
            .arg(&bundler)
            .arg("--source")
            .arg(&release_dir)
            .arg("--output")
            .arg(release_dir.join("userscripts.zip"))
            .arg("--manifest-output")
            .arg(release_dir.join("userscripts-manifest.json"))
            .arg("--source-commit")
            .arg(release_commit),
        "userscript release manifest build",
    );

    let manifest = fs::read(release_dir.join("userscripts-manifest.json")).unwrap();
    let parsed: Value = serde_json::from_slice(&manifest).unwrap();
    assert_eq!(parsed["schema_version"], Value::from(1));
    assert_eq!(parsed["source_commit"], Value::from(release_commit));
    let manifest_assets = parsed["assets"].as_object().unwrap();
    let expected_names: BTreeSet<String> = expected.iter().map(|name| (*name).to_owned()).collect();
    let actual_names: BTreeSet<String> = manifest_assets.keys().cloned().collect();
    assert_eq!(actual_names, expected_names);

    let mut inventory: Vec<String> = fs::read_dir(&release_dir)
        .unwrap()
        .map(|entry| entry.unwrap().file_name().into_string().unwrap())
        .collect();
    inventory.sort();
    let mut expected_inventory: Vec<String> = expected_names.iter().cloned().collect();
    expected_inventory.push("userscripts-manifest.json".to_owned());
    expected_inventory.push("userscripts.zip".to_owned());
    expected_inventory.sort();
    assert_eq!(inventory, expected_inventory);

    let mut assets = BTreeMap::new();
    for (name, expected_hash) in manifest_assets {
        let bytes = fs::read(release_dir.join(name)).unwrap();
        assert_eq!(
            sha256_hex(&bytes),
            expected_hash.as_str().expect("asset hash string"),
            "{name}"
        );
        assets.insert(name.clone(), bytes);
    }
    ReleaseSet { manifest, assets }
}

fn allocate_loopback_address() -> SocketAddr {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let address = listener.local_addr().unwrap();
    drop(listener);
    address
}

fn http_get(address: SocketAddr, path: &str) -> std::io::Result<(u16, String)> {
    let mut client = TcpStream::connect_timeout(&address, Duration::from_millis(500))?;
    client.set_read_timeout(Some(Duration::from_secs(2)))?;
    client.set_write_timeout(Some(Duration::from_secs(2)))?;
    write!(
        client,
        "GET {path} HTTP/1.1\r\nHost: {address}\r\nConnection: close\r\n\r\n"
    )?;
    let mut response = String::new();
    client.read_to_string(&mut response)?;
    let status = response
        .lines()
        .next()
        .and_then(|line| line.split_whitespace().nth(1))
        .and_then(|value| value.parse::<u16>().ok())
        .ok_or_else(|| {
            std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                format!("invalid HTTP response: {response:?}"),
            )
        })?;
    let body = response
        .split_once("\r\n\r\n")
        .map(|(_, body)| body.to_owned())
        .unwrap_or_default();
    Ok((status, body))
}

fn wait_for_body(
    address: SocketAddr,
    path: &str,
    expected: &[u8],
    timeout: Duration,
    log_path: &Path,
) -> String {
    let deadline = Instant::now() + timeout;
    let mut last: Option<String>;
    loop {
        last = match http_get(address, path) {
            Ok((200, body)) if body.as_bytes() == expected => return body,
            Ok((status, body)) => Some(format!("status {status}, body {body:?}")),
            Err(error) => Some(error.to_string()),
        };
        if Instant::now() >= deadline {
            panic!(
                "timed out waiting for {path}; last: {}\nwatchers log:\n{}",
                last.as_deref().unwrap_or("no response"),
                fs::read_to_string(log_path).unwrap_or_default()
            );
        }
        thread::sleep(Duration::from_millis(50));
    }
}

#[test]
fn userscripts_release_delivery_serves_dynamic_set_for_same_binary() {
    let tmp = TempDir::new("userscripts-delivery");
    let project = tmp.0.join("userscript-project");
    fs::create_dir_all(&project).unwrap();
    fs::copy(
        repo_root().join("userscripts/build.mjs"),
        project.join("build.mjs"),
    )
    .unwrap();
    fs::create_dir_all(project.join("libs")).unwrap();
    fs::write(
        project.join("libs/helper.js"),
        "window.__helper = \"helper-dependency\";\n",
    )
    .unwrap();
    write_script(
        &project,
        "src/alpha.user.js",
        "Alpha",
        "1.0.0",
        "alpha-v1",
        None,
    );
    write_script(
        &project,
        "src/nested/nested-future.user.js",
        "Nested Future",
        "1.0.0",
        "nested-v1",
        Some("libs/helper.js"),
    );
    let initial = build_release(
        &tmp.0,
        &project,
        "initial",
        &"a".repeat(40),
        &["alpha.user.js", "nested-future.user.js"],
    );
    assert!(
        String::from_utf8_lossy(&initial.assets["nested-future.user.js"])
            .contains("helper-dependency")
    );

    write_script(
        &project,
        "src/alpha.user.js",
        "Alpha",
        "1.1.0",
        "alpha-v2",
        None,
    );
    fs::remove_file(project.join("src/nested/nested-future.user.js")).unwrap();
    write_script(
        &project,
        "src/new-dynamic.user.js",
        "New Dynamic",
        "1.0.0",
        "dynamic-v1",
        None,
    );
    let updated = build_release(
        &tmp.0,
        &project,
        "updated",
        &"b".repeat(40),
        &["alpha.user.js", "new-dynamic.user.js"],
    );

    let release_server = ReleaseServer::start(initial.clone());
    let server_address = allocate_loopback_address();
    let install_dir = tmp.0.join("installed-userscripts");
    fs::create_dir_all(&install_dir).unwrap();
    let fallback = "// ==UserScript==\n// @name Fallback\n// @version 1.0.0\n// ==/UserScript==\nwindow.__fallback = true;\n";
    fs::write(install_dir.join("fallback-local.user.js"), fallback).unwrap();

    let home = tmp.0.join("home");
    let config_home = tmp.0.join("config");
    let cache_home = tmp.0.join("cache");
    let data_home = tmp.0.join("data");
    let state_home = tmp.0.join("state");
    let music_batches = tmp.0.join("music-batches");
    for directory in [
        &home,
        &config_home,
        &cache_home,
        &data_home,
        &state_home,
        &music_batches,
    ] {
        fs::create_dir_all(directory).unwrap();
    }
    let log_path = tmp.0.join("watchers.log");
    let log_file = File::create(&log_path).unwrap();
    let child = Command::new(env!("CARGO_BIN_EXE_watchers"))
        .arg("userscripts")
        .env("HOME", &home)
        .env("XDG_CONFIG_HOME", &config_home)
        .env("XDG_CACHE_HOME", &cache_home)
        .env("XDG_DATA_HOME", &data_home)
        .env("XDG_STATE_HOME", &state_home)
        .env("WATCHERS_MUSIC_BATCH_DIR", &music_batches)
        .env("WATCHERS_USERSCRIPTS_DIR", &install_dir)
        .env(
            "WATCHERS_USERSCRIPTS_RELEASE_URL",
            format!("http://{}", release_server.address),
        )
        .env("WATCHERS_USERSCRIPTS_ADDRESS", server_address.to_string())
        .env("WATCHERS_USERSCRIPTS_UPDATE_INTERVAL_MS", "50")
        .env_remove("DOTFILES_SYNC_REPO")
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::from(log_file))
        .spawn()
        .unwrap();
    let mut child = ChildGuard { child };

    for (name, expected) in &initial.assets {
        wait_for_body(
            server_address,
            &format!("/{name}"),
            expected,
            Duration::from_secs(15),
            &log_path,
        );
    }
    wait_for_body(
        server_address,
        "/fallback-local.user.js",
        fallback.as_bytes(),
        Duration::from_secs(5),
        &log_path,
    );
    let (missing_status, _) = http_get(server_address, "/missing.user.js").unwrap();
    assert_eq!(missing_status, 404);
    let (index_status, index_body) = http_get(server_address, "/").unwrap();
    assert_eq!(index_status, 200, "{index_body}");
    assert!(index_body.contains("userscripts:\n"), "{index_body}");
    for name in initial.assets.keys() {
        assert!(
            index_body.contains(&format!("    path: /{name}\n")),
            "missing {name} in root index:\n{index_body}"
        );
    }
    assert!(
        index_body.contains("    path: /fallback-local.user.js\n"),
        "missing fallback local script in root index:\n{index_body}"
    );
    assert!(!index_body.contains("missing.user.js"), "{index_body}");

    // A corrupt verified snapshot plus a missing current pointer must be
    // quarantined and rebuilt from the release instead of wedging the updater.
    let cache_root = cache_home.join("watchers/userscripts");
    let current = cache_root.join("current");
    let snapshot = cache_root.join(fs::read_link(&current).unwrap());
    fs::write(
        snapshot.join("alpha.user.js"),
        b"corrupt cached snapshot",
    )
    .unwrap();
    fs::remove_file(&current).unwrap();
    wait_for_body(
        server_address,
        "/alpha.user.js",
        &initial.assets["alpha.user.js"],
        Duration::from_secs(15),
        &log_path,
    );
    assert!(fs::symlink_metadata(&current).unwrap().file_type().is_symlink());
    assert!(
        fs::read_dir(cache_root.join("releases"))
            .unwrap()
            .flatten()
            .any(|entry| entry.file_name().to_string_lossy().contains(".damaged-")),
        "corrupt snapshot was not quarantined"
    );
    assert!(
        child.child.try_wait().unwrap().is_none(),
        "watchers exited early:\n{}",
        fs::read_to_string(&log_path).unwrap_or_default()
    );

    release_server.replace(updated.clone());
    wait_for_body(
        server_address,
        "/new-dynamic.user.js",
        &updated.assets["new-dynamic.user.js"],
        Duration::from_secs(15),
        &log_path,
    );
    wait_for_body(
        server_address,
        "/alpha.user.js",
        &updated.assets["alpha.user.js"],
        Duration::from_secs(5),
        &log_path,
    );
    let (removed_status, _) = http_get(server_address, "/nested-future.user.js").unwrap();
    assert_eq!(removed_status, 404);
    let (index_status, index_body) = http_get(server_address, "/").unwrap();
    assert_eq!(index_status, 200, "{index_body}");
    for name in updated.assets.keys() {
        assert!(
            index_body.contains(&format!("    path: /{name}\n")),
            "missing {name} in updated root index:\n{index_body}"
        );
    }
    assert!(
        index_body.contains("    path: /fallback-local.user.js\n"),
        "missing fallback local script in updated root index:\n{index_body}"
    );
    assert!(!index_body.contains("nested-future.user.js"), "{index_body}");
    wait_for_body(
        server_address,
        "/fallback-local.user.js",
        fallback.as_bytes(),
        Duration::from_secs(5),
        &log_path,
    );
    assert!(
        child.child.try_wait().unwrap().is_none(),
        "watchers exited while updating:\n{}",
        fs::read_to_string(&log_path).unwrap_or_default()
    );
}
