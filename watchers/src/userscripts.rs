//! Loopback delivery for userscript bundles and the Spotify music API.

use crate::music::Store;
use std::collections::BTreeSet;
use std::env;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read};
use std::os::unix::fs::OpenOptionsExt;
use std::path::{Path, PathBuf};
use std::sync::Arc;

use tiny_http::{Header, Method, Request, Response, Server};

const ADDRESS: &str = "127.0.0.1:8788";
const ADDRESS_ENV: &str = "WATCHERS_USERSCRIPTS_ADDRESS";
const MUSIC_API_PATH: &str = "/api/music";
// The Spotify desktop client renders the extension under xpui.app.spotify.com;
// the open.spotify.com web player uses the same Spicetify sources.
const MUSIC_API_ORIGINS: [&str; 2] = ["https://xpui.app.spotify.com", "https://open.spotify.com"];
const MAX_MUSIC_REQUEST_BYTES: u64 = 1_048_576;

pub fn run() -> i32 {
    let Some(home) = env::var_os("HOME") else {
        eprintln!("watchers userscripts: HOME is missing");
        return 1;
    };
    let home = PathBuf::from(home);
    let cache_dir = crate::userscripts_update::cache_dir(&home);
    if let Err(err) = crate::userscripts_update::start(cache_dir) {
        eprintln!("watchers userscripts: could not start latest bundle sync: {err}");
    }
    let bundles = bundle_dirs(&home);
    // One writer: the API server and the MPRIS recorder share this store.
    let music_store = Arc::new(loop {
        match Store::open(
            crate::music::state_dir_for_home(&home),
            crate::music::batches_dir(&home),
        ) {
            Ok(store) => break store,
            Err(err) => {
                eprintln!(
                    "watchers userscripts: could not open music history: {err}; retrying in 5s"
                );
                std::thread::sleep(std::time::Duration::from_secs(5));
            }
        }
    });
    crate::music::spawn_recorder(Arc::clone(&music_store));
    let listen_address = env::var(ADDRESS_ENV)
        .ok()
        .map(|value| value.trim().to_owned())
        .filter(|value| !value.is_empty())
        .unwrap_or_else(|| ADDRESS.to_owned());
    let server = match Server::http(&listen_address) {
        Ok(server) => server,
        Err(err) => {
            eprintln!("watchers userscripts: could not bind {listen_address}: {err}");
            return 1;
        }
    };
    let host = server
        .server_addr()
        .to_ip()
        .map(|address| address.to_string())
        .unwrap_or(listen_address);
    eprintln!(
        "watchers userscripts: serving {:?} and Spotify music API at http://{host}/",
        bundles
    );
    loop {
        match server.recv() {
            Ok(request) => {
                // Browsers may close their connection before reading the response.
                let _ = respond_with_music(request, &bundles, &host, music_store.as_ref());
            }
            Err(err) => {
                eprintln!("watchers userscripts: could not receive request: {err}");
                return 1;
            }
        }
    }
}

fn bundle_dirs(home: &Path) -> Vec<PathBuf> {
    let cache_dir = crate::userscripts_update::cache_dir(home);
    let installed = env::var_os("WATCHERS_USERSCRIPTS_DIR")
        .filter(|path| !path.is_empty())
        .map(PathBuf::from);
    let data_home = env::var_os("XDG_DATA_HOME")
        .filter(|path| !path.is_empty())
        .map(PathBuf::from);
    bundle_dirs_from(home, &cache_dir, installed, data_home)
}

fn bundle_dirs_from(
    home: &Path,
    cache_dir: &Path,
    installed: Option<PathBuf>,
    data_home: Option<PathBuf>,
) -> Vec<PathBuf> {
    let mut paths = vec![cache_dir.join("current")];
    if let Some(path) = installed {
        paths.push(path);
    }
    paths.push(
        data_home
            .unwrap_or_else(|| home.join(".local/share"))
            .join("watchers/userscripts"),
    );
    let mut unique = Vec::with_capacity(paths.len());
    for path in paths {
        if !unique.contains(&path) {
            unique.push(path);
        }
    }
    unique
}

#[cfg(test)]
fn respond(request: Request, bundles: &Path, host: &str) -> io::Result<()> {
    respond_with_music(request, &[bundles.to_path_buf()], host, &StoreUnavailable)
}

#[cfg(test)]
struct StoreUnavailable;

trait MusicRequestHandler {
    fn handle(&self, action: &str, payload: serde_json::Value)
        -> Result<serde_json::Value, String>;
}

#[cfg(test)]
impl MusicRequestHandler for StoreUnavailable {
    fn handle(
        &self,
        _action: &str,
        _payload: serde_json::Value,
    ) -> Result<serde_json::Value, String> {
        Err("Watchers music history is unavailable".to_string())
    }
}

impl MusicRequestHandler for Store {
    fn handle(
        &self,
        action: &str,
        payload: serde_json::Value,
    ) -> Result<serde_json::Value, String> {
        self.handle_request(action, payload)
            .map_err(|err| err.to_string())
    }
}

fn respond_with_music(
    request: Request,
    bundles: &[PathBuf],
    host: &str,
    music: &impl MusicRequestHandler,
) -> io::Result<()> {
    // Only accept the loopback host to keep the endpoint out of external DNS origins.
    let mut hosts = request.headers().iter().filter(|h| h.field.equiv("Host"));
    if !hosts.next().is_some_and(|h| h.value.as_str() == host) || hosts.next().is_some() {
        return request.respond(Response::empty(400));
    }

    if request.url().split('?').next() == Some(MUSIC_API_PATH) {
        return respond_music_request(request, music);
    }

    if !matches!(request.method(), Method::Get | Method::Head) {
        return request.respond(Response::empty(405).with_header(header("Allow", "GET, HEAD")));
    }
    if request.url().split('?').next() == Some("/") {
        return request.respond(
            Response::from_string(render_index_yaml(host, bundles))
                .with_header(header("Content-Type", "application/yaml; charset=utf-8"))
                .with_header(header("Cache-Control", "no-store"))
                .with_header(header("Cross-Origin-Resource-Policy", "same-origin")),
        );
    }
    let Some(name) = bundle_name(request.url()) else {
        return request.respond(Response::empty(404));
    };
    match open_bundle_from_dirs(name, bundles) {
        Ok(file) => request.respond(
            Response::from_file(file)
                .with_header(header("Content-Type", "text/javascript; charset=utf-8"))
                .with_header(header("Cache-Control", "no-store"))
                .with_header(header("Cross-Origin-Resource-Policy", "same-origin")),
        ),
        Err(err) if err.kind() == io::ErrorKind::NotFound => request.respond(Response::empty(404)),
        Err(err) => {
            eprintln!("watchers userscripts: could not open {name}: {err}");
            request.respond(Response::empty(500))
        }
    }
}

fn respond_music_request(mut request: Request, music: &impl MusicRequestHandler) -> io::Result<()> {
    let origins = request
        .headers()
        .iter()
        .filter(|header| header.field.equiv("Origin"))
        .collect::<Vec<_>>();
    let origin = match origins.as_slice() {
        [header] if MUSIC_API_ORIGINS.contains(&header.value.as_str()) => {
            header.value.as_str().to_string()
        }
        _ => return request.respond(Response::empty(403)),
    };

    if request.method() == &Method::Options {
        let requested_method = request
            .headers()
            .iter()
            .find(|header| header.field.equiv("Access-Control-Request-Method"))
            .map(|header| header.value.as_str());
        let requested_headers = request
            .headers()
            .iter()
            .find(|header| header.field.equiv("Access-Control-Request-Headers"))
            .map(|header| header.value.as_str().to_ascii_lowercase());
        if requested_method != Some("POST")
            || requested_headers
                .as_deref()
                .is_some_and(|headers| headers != "content-type")
        {
            return request.respond(cors_response(Response::empty(403), &origin));
        }
        return request.respond(
            cors_response(Response::empty(204), &origin)
                .with_header(header("Access-Control-Allow-Methods", "POST, OPTIONS"))
                .with_header(header("Access-Control-Allow-Headers", "Content-Type"))
                .with_header(header("Access-Control-Max-Age", "600"))
                .with_header(header("Access-Control-Allow-Private-Network", "true")),
        );
    }

    if request.method() != &Method::Post {
        return request.respond(
            cors_response(Response::empty(405), &origin)
                .with_header(header("Allow", "POST, OPTIONS")),
        );
    }

    let content_types = request
        .headers()
        .iter()
        .filter(|header| header.field.equiv("Content-Type"))
        .collect::<Vec<_>>();
    if content_types.len() != 1
        || content_types[0]
            .value
            .as_str()
            .split(';')
            .next()
            .is_none_or(|value| !value.trim().eq_ignore_ascii_case("application/json"))
    {
        return respond_music_error(
            request,
            &origin,
            415,
            "Content-Type must be application/json",
        );
    }

    let mut body = Vec::new();
    if let Err(err) = request
        .as_reader()
        .take(MAX_MUSIC_REQUEST_BYTES + 1)
        .read_to_end(&mut body)
    {
        eprintln!("watchers userscripts: could not read music request: {err}");
        return respond_music_error(request, &origin, 400, "Could not read request body");
    }
    if body.len() as u64 > MAX_MUSIC_REQUEST_BYTES {
        return respond_music_error(request, &origin, 413, "Music request body is too large");
    }

    let value: serde_json::Value = match serde_json::from_slice(&body) {
        Ok(value) => value,
        Err(_) => {
            return respond_music_error(request, &origin, 400, "Request body must be valid JSON")
        }
    };
    let Some(action) = value.get("action").and_then(serde_json::Value::as_str) else {
        return respond_music_error(request, &origin, 400, "Music request is missing its action");
    };
    if !matches!(
        action,
        "status" | "tags" | "records" | "tags_set" | "match" | "flush_soon" | "sync_now"
    ) {
        return respond_music_error(request, &origin, 400, "Unsupported music action");
    }
    let Some(payload) = value
        .get("payload")
        .filter(|payload| payload.is_object())
        .cloned()
    else {
        return respond_music_error(
            request,
            &origin,
            400,
            "Music request payload must be an object",
        );
    };

    let response = match music.handle(action, payload) {
        Ok(response) => response,
        Err(err) => serde_json::json!({"success": false, "version": 1, "error": err}),
    };
    let status = if response.get("success").and_then(serde_json::Value::as_bool) == Some(false) {
        400
    } else {
        200
    };
    let json = serde_json::to_string(&response).unwrap_or_else(|_| {
        "{\"success\":false,\"version\":1,\"error\":\"Could not encode response\"}".to_string()
    });
    request.respond(
        cors_response(
            Response::from_string(json).with_status_code(status),
            &origin,
        )
        .with_header(header("Content-Type", "application/json; charset=utf-8"))
        .with_header(header("Cache-Control", "no-store")),
    )
}

fn respond_music_error(
    request: Request,
    origin: &str,
    status: u16,
    message: &str,
) -> io::Result<()> {
    let body = serde_json::json!({"success": false, "version": 1, "error": message});
    let body = serde_json::to_string(&body).unwrap_or_else(|_| "{}".to_string());
    request.respond(
        cors_response(Response::from_string(body).with_status_code(status), origin)
            .with_header(header("Content-Type", "application/json; charset=utf-8"))
            .with_header(header("Cache-Control", "no-store")),
    )
}

fn cors_response<R: Read>(response: Response<R>, origin: &str) -> Response<R> {
    response
        .with_header(header("Access-Control-Allow-Origin", origin))
        .with_header(header("Vary", "Origin"))
}

fn bundle_name(url: &str) -> Option<&str> {
    let path = url.split('?').next()?.strip_prefix('/')?;
    let stem = path
        .strip_suffix(".user.js")
        .or_else(|| path.strip_suffix(".userscript.js"))?;
    if !stem
        .as_bytes()
        .first()
        .is_some_and(u8::is_ascii_alphanumeric)
        || !stem
            .bytes()
            .all(|ch| ch.is_ascii_alphanumeric() || matches!(ch, b'-' | b'_' | b'.'))
    {
        return None;
    }
    Some(path)
}

fn available_bundle_names(directories: &[PathBuf]) -> Vec<String> {
    let mut names = BTreeSet::new();
    for directory in directories {
        let Ok(entries) = fs::read_dir(directory) else {
            continue;
        };
        for entry in entries.flatten() {
            let Ok(name) = entry.file_name().into_string() else {
                continue;
            };
            if names.contains(&name) || bundle_name(&format!("/{name}")).is_none() {
                continue;
            }
            if open_bundle(&directory.join(&name)).is_ok() {
                names.insert(name);
            }
        }
    }
    names.into_iter().collect()
}

fn render_index_yaml(host: &str, directories: &[PathBuf]) -> String {
    let mut out = String::from(
        "# Generated index of the userscripts currently served by Watchers.\n",
    );
    out.push_str("service: watchers-userscripts\n");
    out.push_str(&format!("base_url: http://{host}\n"));
    let names = available_bundle_names(directories);
    if names.is_empty() {
        out.push_str("userscripts: []\n");
    } else {
        out.push_str("userscripts:\n");
        for name in names {
            out.push_str(&format!(
                "  - name: {name}\n    path: /{name}\n    url: http://{host}/{name}\n"
            ));
        }
    }
    out.push_str(&format!(
        "music_api:\n  path: {MUSIC_API_PATH}\n  url: http://{host}{MUSIC_API_PATH}\n"
    ));
    out
}

fn open_bundle(path: &Path) -> io::Result<File> {
    // The repository itself may be symlinked. Its served entries must be regular files.
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)
    {
        Err(err) if err.raw_os_error() == Some(libc::ELOOP) => {
            return Err(io::ErrorKind::NotFound.into());
        }
        result => result?,
    };
    if !file.metadata()?.is_file() {
        return Err(io::ErrorKind::NotFound.into());
    }
    Ok(file)
}

fn open_bundle_from_dirs(name: &str, directories: &[PathBuf]) -> io::Result<File> {
    for directory in directories {
        match open_bundle(&directory.join(name)) {
            Ok(file) => return Ok(file),
            Err(error) if error.kind() == io::ErrorKind::NotFound => {}
            Err(error) => return Err(error),
        }
    }
    Err(io::ErrorKind::NotFound.into())
}

fn header(name: &str, value: &str) -> Header {
    Header::from_bytes(name, value).expect("static ASCII response header")
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::RefCell;
    use std::fs;
    use std::io::{Read, Write};
    use std::net::TcpStream;
    use std::os::unix::fs::symlink;
    use std::sync::atomic::{AtomicUsize, Ordering};
    use std::time::Duration;

    const ORIGIN: &str = "https://xpui.app.spotify.com";

    struct TestDir(PathBuf);

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn test_dir(prefix: &str) -> TestDir {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        let dir = env::temp_dir().join(format!(
            "{prefix}-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&dir).unwrap();
        TestDir(dir)
    }

    #[test]
    fn serves_changed_bundles_over_loopback_and_restricts_file_access() {
        let dir = test_dir("watchers-userscripts");
        let path = dir.0.join("title.user.js");
        fs::write(&path, "// @version 1.0.0\n").unwrap();
        fs::write(dir.0.join("secret.txt"), "local data").unwrap();
        symlink("secret.txt", dir.0.join("linked.user.js")).unwrap();

        let server = Server::http("127.0.0.1:0").unwrap();
        let addr = server.server_addr().to_ip().unwrap();
        let host = addr.to_string();
        let exchange = |method: &str, url: &str, host_header: &str| {
            let mut client = TcpStream::connect(addr).unwrap();
            client
                .set_read_timeout(Some(Duration::from_secs(3)))
                .unwrap();
            write!(
                client,
                "{method} {url} HTTP/1.1\r\nHost: {host_header}\r\nConnection: close\r\n\r\n"
            )
            .unwrap();
            let request = server
                .recv_timeout(Duration::from_secs(3))
                .unwrap()
                .unwrap();
            respond(request, &dir.0, &host).unwrap();
            let mut response = String::new();
            client.read_to_string(&mut response).unwrap();
            response
        };

        let original = exchange("GET", "/title.user.js?v=1", &host);
        assert!(original.starts_with("HTTP/1.1 200"));
        assert!(original.contains("Cache-Control: no-store"));
        assert_eq!(
            original.split_once("\r\n\r\n").unwrap().1,
            "// @version 1.0.0\n"
        );

        let temporary = dir.0.join("rebuilt.tmp");
        fs::write(&temporary, "// @version 1.0.0.2\n").unwrap();
        fs::rename(temporary, path).unwrap();
        assert!(exchange("GET", "/title.user.js", &host).ends_with("// @version 1.0.0.2\n"));
        let head = exchange("HEAD", "/title.user.js", &host);
        assert!(head.starts_with("HTTP/1.1 200"));
        assert_eq!(head.split_once("\r\n\r\n").unwrap().1, "");

        for url in [
            "/secret.txt",
            "/linked.user.js",
            "/../title.user.js",
            "/%2e%2e/title.user.js",
        ] {
            assert!(
                exchange("GET", url, &host).starts_with("HTTP/1.1 404"),
                "{url}"
            );
        }
        assert!(exchange("POST", "/title.user.js", &host).starts_with("HTTP/1.1 405"));
        assert!(exchange("GET", "/title.user.js", "external.test:8788").starts_with("HTTP/1.1 400"));
    }

    #[test]
    fn root_index_lists_currently_served_userscripts_as_yaml() {
        let dir = test_dir("watchers-userscripts-index");
        fs::write(dir.0.join("alpha.user.js"), "// @version 1.0.0\n").unwrap();
        fs::write(dir.0.join("beta.user.js"), "// @version 1.0.0\n").unwrap();
        fs::write(dir.0.join("secret.txt"), "local data").unwrap();
        symlink("secret.txt", dir.0.join("linked.user.js")).unwrap();

        let server = Server::http("127.0.0.1:0").unwrap();
        let addr = server.server_addr().to_ip().unwrap();
        let host = addr.to_string();
        let exchange = |method: &str, url: &str| {
            let mut client = TcpStream::connect(addr).unwrap();
            client
                .set_read_timeout(Some(Duration::from_secs(3)))
                .unwrap();
            write!(
                client,
                "{method} {url} HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n"
            )
            .unwrap();
            let request = server
                .recv_timeout(Duration::from_secs(3))
                .unwrap()
                .unwrap();
            respond(request, &dir.0, &host).unwrap();
            let mut response = String::new();
            client.read_to_string(&mut response).unwrap();
            response
        };

        let index = exchange("GET", "/");
        assert!(index.starts_with("HTTP/1.1 200"), "{index}");
        assert!(index.contains("Content-Type: application/yaml; charset=utf-8"));
        assert!(index.contains("Cache-Control: no-store"));
        let body = index.split_once("\r\n\r\n").unwrap().1;
        assert!(body.contains("userscripts:\n"), "{body}");
        assert!(body.contains("  - name: alpha.user.js\n"), "{body}");
        assert!(body.contains("    path: /alpha.user.js\n"), "{body}");
        assert!(
            body.contains(&format!("    url: http://{host}/alpha.user.js\n")),
            "{body}"
        );
        assert!(body.contains("  - name: beta.user.js\n"), "{body}");
        assert!(!body.contains("secret.txt"), "{body}");
        assert!(!body.contains("linked.user.js"), "{body}");

        let head = exchange("HEAD", "/");
        assert!(head.starts_with("HTTP/1.1 200"), "{head}");
        assert_eq!(head.split_once("\r\n\r\n").unwrap().1, "");

        fs::write(dir.0.join("gamma.user.js"), "// @version 1.0.0\n").unwrap();
        fs::remove_file(dir.0.join("beta.user.js")).unwrap();
        let refreshed = exchange("GET", "/");
        let body = refreshed.split_once("\r\n\r\n").unwrap().1;
        assert!(body.contains("  - name: alpha.user.js\n"), "{body}");
        assert!(body.contains("  - name: gamma.user.js\n"), "{body}");
        assert!(!body.contains("beta.user.js"), "{body}");
        assert!(exchange("POST", "/").starts_with("HTTP/1.1 405"));
    }

    #[test]
    fn missing_bundle_falls_back_to_the_installed_release_bundle() {
        let dir = test_dir("watchers-userscripts-fallback");
        let first = dir.0.join("first/userscripts");
        let installed = dir.0.join("installed/userscripts");
        fs::create_dir_all(&first).unwrap();
        fs::create_dir_all(&installed).unwrap();
        fs::write(first.join("music-stream-saver.user.js"), "local override").unwrap();
        fs::write(installed.join("watchers-status.user.js"), "bundled release").unwrap();

        let directories = [first.clone(), installed.clone()];
        let mut file = open_bundle_from_dirs("watchers-status.user.js", &directories).unwrap();
        let mut contents = String::new();
        file.read_to_string(&mut contents).unwrap();
        assert_eq!(contents, "bundled release");

        let mut file = open_bundle_from_dirs("music-stream-saver.user.js", &directories).unwrap();
        contents.clear();
        file.read_to_string(&mut contents).unwrap();
        assert_eq!(contents, "local override");
    }

    #[test]
    fn verified_remote_cache_precedes_installed_and_data_bundles() {
        let home = Path::new("/home/test-user");
        let cache = Path::new("/cache/watchers/userscripts");
        let installed = PathBuf::from("/installed/userscripts");
        let data_home = PathBuf::from("/data");

        let directories = bundle_dirs_from(
            home,
            cache,
            Some(installed.clone()),
            Some(data_home.clone()),
        );

        assert_eq!(
            directories,
            vec![
                cache.join("current"),
                installed,
                data_home.join("watchers/userscripts"),
            ]
        );
    }

    #[test]
    fn serves_latest_verified_release_bundle_over_loopback() {
        let dir = test_dir("watchers-userscripts-latest");
        let (release_url, release_server) = start_release_fixture(&"a".repeat(40), "latest", false);
        let cache_dir = dir.0.join("cache/watchers/userscripts");
        crate::userscripts_update::sync_latest_from(&cache_dir, &release_url).unwrap();
        release_server.join().unwrap();

        let current = cache_dir.join("current");
        let server = Server::http("127.0.0.1:0").unwrap();
        let addr = server.server_addr().to_ip().unwrap();
        let host = addr.to_string();
        let mut client = TcpStream::connect(addr).unwrap();
        client
            .set_read_timeout(Some(Duration::from_secs(3)))
            .unwrap();
        write!(
            client,
            "GET /future-tool.user.js HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n"
        )
        .unwrap();
        let request = server
            .recv_timeout(Duration::from_secs(3))
            .unwrap()
            .unwrap();
        respond(request, &current, &host).unwrap();
        let mut response = String::new();
        client.read_to_string(&mut response).unwrap();

        assert!(response.starts_with("HTTP/1.1 200"));
        assert!(response.contains("Cache-Control: no-store"));
        assert!(response.contains("// @version latest\n"));
    }

    #[test]
    fn failed_refresh_keeps_serving_the_last_verified_release() {
        let dir = test_dir("watchers-userscripts-stale-safe");
        let cache_dir = dir.0.join("cache/watchers/userscripts");
        let (release_url, release_server) =
            start_release_fixture(&"a".repeat(40), "verified", false);
        crate::userscripts_update::sync_latest_from(&cache_dir, &release_url).unwrap();
        release_server.join().unwrap();
        let previous = fs::read_link(cache_dir.join("current")).unwrap();

        let (release_url, release_server) =
            start_release_fixture(&"b".repeat(40), "unverified", true);
        assert!(crate::userscripts_update::sync_latest_from(&cache_dir, &release_url).is_err());
        release_server.join().unwrap();
        assert_eq!(fs::read_link(cache_dir.join("current")).unwrap(), previous);

        let mut file =
            open_bundle_from_dirs("future-tool.user.js", &[cache_dir.join("current")]).unwrap();
        let mut body = String::new();
        file.read_to_string(&mut body).unwrap();
        assert!(body.contains("// @version verified\n"));
    }

    fn start_release_fixture(
        source_commit: &str,
        version: &str,
        corrupt_first_asset: bool,
    ) -> (String, std::thread::JoinHandle<()>) {
        let assets = ["sample.user.js", "future-tool.user.js"]
            .into_iter()
            .map(|name| {
                (
                    name.to_owned(),
                    format!("// ==UserScript==\n// @version {version}\n// ==/UserScript==\n")
                        .into_bytes(),
                )
            })
            .collect::<Vec<_>>();
        let manifest_assets = assets.clone();
        let manifest = crate::userscripts_update::test_manifest(source_commit, &manifest_assets);
        let mut asset_paths = assets
            .iter()
            .map(|(name, _)| format!("/{name}"))
            .collect::<Vec<_>>();
        asset_paths.sort();
        let mut files = assets
            .into_iter()
            .map(|(name, contents)| (format!("/{name}"), contents))
            .chain(std::iter::once((
                "/userscripts-manifest.json".to_owned(),
                manifest,
            )))
            .collect::<std::collections::HashMap<_, _>>();
        if corrupt_first_asset {
            files.insert(
                "/future-tool.user.js".to_owned(),
                b"// ==UserScript==\n// @version wrong\n// ==/UserScript==\n".to_vec(),
            );
        }
        let server = Server::http("127.0.0.1:0").unwrap();
        let address = server.server_addr().to_ip().unwrap();
        let url = format!("http://{address}");
        let thread = std::thread::spawn(move || {
            for path in std::iter::once("/userscripts-manifest.json".to_owned()).chain(asset_paths)
            {
                let request = server
                    .recv_timeout(Duration::from_secs(3))
                    .unwrap()
                    .unwrap();
                assert_eq!(request.url(), path.as_str());
                request
                    .respond(
                        Response::from_data(files.get(&path).unwrap().clone())
                            .with_header(header("Cache-Control", "no-store")),
                    )
                    .unwrap();
                if corrupt_first_asset && path == "/future-tool.user.js" {
                    return;
                }
            }
        });
        (url, thread)
    }

    #[derive(Default)]
    struct FakeMusic {
        calls: RefCell<Vec<(String, serde_json::Value)>>,
        fail: bool,
    }

    impl FakeMusic {
        fn new() -> Self {
            Self::default()
        }

        fn failing() -> Self {
            Self {
                fail: true,
                ..Self::default()
            }
        }

        fn recorded_calls(&self) -> Vec<(String, serde_json::Value)> {
            self.calls.borrow().clone()
        }
    }

    impl MusicRequestHandler for FakeMusic {
        fn handle(
            &self,
            action: &str,
            payload: serde_json::Value,
        ) -> Result<serde_json::Value, String> {
            self.calls.borrow_mut().push((action.to_string(), payload));
            if self.fail {
                return Err("music store exploded".to_string());
            }
            Ok(serde_json::json!({"success": true, "version": 1, "action": action}))
        }
    }

    fn music_exchange(
        server: &Server,
        addr: std::net::SocketAddr,
        bundles: &Path,
        music: &impl MusicRequestHandler,
        method: &str,
        headers: &[(&str, &str)],
        body: &str,
    ) -> String {
        let mut raw = format!(
            "{method} /api/music HTTP/1.1\r\nHost: {addr}\r\nConnection: close\r\nContent-Length: {}\r\n",
            body.len()
        );
        for (name, value) in headers {
            raw.push_str(&format!("{name}: {value}\r\n"));
        }
        raw.push_str("\r\n");
        raw.push_str(body);

        let mut client = TcpStream::connect(addr).unwrap();
        client
            .set_read_timeout(Some(Duration::from_secs(3)))
            .unwrap();
        // Large bodies must be written while the handler reads them, or the
        // client and server deadlock on their socket buffers.
        let mut writer = client.try_clone().unwrap();
        let write = std::thread::spawn(move || {
            let _ = writer.write_all(raw.as_bytes());
        });
        let request = server
            .recv_timeout(Duration::from_secs(3))
            .unwrap()
            .unwrap();
        let host = addr.to_string();
        respond_with_music(request, &[bundles.to_path_buf()], &host, music).unwrap();
        let mut response = String::new();
        client.read_to_string(&mut response).unwrap();
        write.join().unwrap();
        response
    }

    fn response_json(response: &str) -> serde_json::Value {
        let (_, body) = response.split_once("\r\n\r\n").expect("response headers");
        serde_json::from_str(body).expect("JSON response body")
    }

    #[test]
    fn music_api_requires_the_spotify_origin_and_valid_json_requests() {
        let dir = test_dir("watchers-music-api-guards");
        let bundles = dir.0.join("bundles");
        let server = Server::http("127.0.0.1:0").unwrap();
        let addr = server.server_addr().to_ip().unwrap();
        let music = FakeMusic::new();
        let exchange = |method: &str, headers: &[(&str, &str)], body: &str| {
            music_exchange(&server, addr, &bundles, &music, method, headers, body)
        };

        let preflight = exchange(
            "OPTIONS",
            &[
                ("Origin", ORIGIN),
                ("Access-Control-Request-Method", "POST"),
                ("Access-Control-Request-Headers", "Content-Type"),
            ],
            "",
        );
        assert!(preflight.starts_with("HTTP/1.1 204"), "{preflight}");
        let preflight = preflight.to_ascii_lowercase();
        assert!(preflight.contains("access-control-allow-origin: https://xpui.app.spotify.com"));
        assert!(preflight.contains("access-control-allow-methods: post, options"));
        assert!(preflight.contains("access-control-allow-headers: content-type"));
        assert!(preflight.contains("access-control-allow-private-network: true"));
        assert!(preflight.contains("vary: origin"));

        let foreign_method = exchange(
            "OPTIONS",
            &[("Origin", ORIGIN), ("Access-Control-Request-Method", "GET")],
            "",
        );
        assert!(
            foreign_method.starts_with("HTTP/1.1 403"),
            "{foreign_method}"
        );

        let foreign_header = exchange(
            "OPTIONS",
            &[
                ("Origin", ORIGIN),
                ("Access-Control-Request-Method", "POST"),
                ("Access-Control-Request-Headers", "authorization"),
            ],
            "",
        );
        assert!(
            foreign_header.starts_with("HTTP/1.1 403"),
            "{foreign_header}"
        );

        let anonymous = exchange(
            "POST",
            &[("Content-Type", "application/json")],
            r#"{"action":"status","payload":{}}"#,
        );
        assert!(anonymous.starts_with("HTTP/1.1 403"), "{anonymous}");

        let foreign = exchange(
            "POST",
            &[
                ("Origin", "https://evil.example"),
                ("Content-Type", "application/json"),
            ],
            r#"{"action":"status","payload":{}}"#,
        );
        assert!(foreign.starts_with("HTTP/1.1 403"), "{foreign}");
        assert!(!foreign
            .to_ascii_lowercase()
            .contains("access-control-allow-origin"));

        let wrong_method = exchange("GET", &[("Origin", ORIGIN)], "");
        assert!(wrong_method.starts_with("HTTP/1.1 405"), "{wrong_method}");
        assert!(wrong_method
            .to_ascii_lowercase()
            .contains("allow: post, options"));

        let wrong_type = exchange(
            "POST",
            &[("Origin", ORIGIN), ("Content-Type", "text/plain")],
            "{}",
        );
        assert!(wrong_type.starts_with("HTTP/1.1 415"), "{wrong_type}");

        let no_type = exchange(
            "POST",
            &[("Origin", ORIGIN)],
            r#"{"action":"status","payload":{}}"#,
        );
        assert!(no_type.starts_with("HTTP/1.1 415"), "{no_type}");

        let invalid_json = exchange(
            "POST",
            &[("Origin", ORIGIN), ("Content-Type", "application/json")],
            "{",
        );
        assert!(invalid_json.starts_with("HTTP/1.1 400"), "{invalid_json}");
        assert_eq!(
            response_json(&invalid_json)["error"],
            serde_json::json!("Request body must be valid JSON")
        );

        let missing_action = exchange(
            "POST",
            &[("Origin", ORIGIN), ("Content-Type", "application/json")],
            r#"{"payload":{}}"#,
        );
        assert!(
            missing_action.starts_with("HTTP/1.1 400"),
            "{missing_action}"
        );

        let unsupported = exchange(
            "POST",
            &[("Origin", ORIGIN), ("Content-Type", "application/json")],
            r#"{"action":"delete","payload":{}}"#,
        );
        assert!(unsupported.starts_with("HTTP/1.1 400"), "{unsupported}");
        assert_eq!(
            response_json(&unsupported)["error"],
            serde_json::json!("Unsupported music action")
        );

        let missing_payload = exchange(
            "POST",
            &[("Origin", ORIGIN), ("Content-Type", "application/json")],
            r#"{"action":"status"}"#,
        );
        assert!(
            missing_payload.starts_with("HTTP/1.1 400"),
            "{missing_payload}"
        );

        let array_payload = exchange(
            "POST",
            &[("Origin", ORIGIN), ("Content-Type", "application/json")],
            r#"{"action":"status","payload":[]}"#,
        );
        assert!(array_payload.starts_with("HTTP/1.1 400"), "{array_payload}");

        let oversized = format!(
            r#"{{"action":"status","payload":{{}},"pad":"{}"}}"#,
            "a".repeat(MAX_MUSIC_REQUEST_BYTES as usize)
        );
        let too_large = exchange(
            "POST",
            &[("Origin", ORIGIN), ("Content-Type", "application/json")],
            &oversized,
        );
        assert!(too_large.starts_with("HTTP/1.1 413"), "{too_large}");

        let failing = FakeMusic::failing();
        let failed = music_exchange(
            &server,
            addr,
            &bundles,
            &failing,
            "POST",
            &[("Origin", ORIGIN), ("Content-Type", "application/json")],
            r#"{"action":"status","payload":{}}"#,
        );
        assert!(failed.starts_with("HTTP/1.1 400"), "{failed}");
        assert_eq!(
            response_json(&failed)["error"],
            serde_json::json!("music store exploded")
        );

        let accepted = exchange(
            "POST",
            &[
                ("Origin", ORIGIN),
                ("Content-Type", "application/json; charset=utf-8"),
            ],
            r#"{"action":"status","payload":{"scope":"all"}}"#,
        );
        assert!(accepted.starts_with("HTTP/1.1 200"), "{accepted}");
        assert_eq!(response_json(&accepted)["success"], serde_json::json!(true));
        let accepted_headers = accepted.to_ascii_lowercase();
        assert!(
            accepted_headers.contains("access-control-allow-origin: https://xpui.app.spotify.com")
        );
        assert!(accepted_headers.contains("cache-control: no-store"));

        let web_player = exchange(
            "POST",
            &[
                ("Origin", "https://open.spotify.com"),
                ("Content-Type", "application/json"),
            ],
            r#"{"action":"status","payload":{}}"#,
        );
        assert!(web_player.starts_with("HTTP/1.1 200"), "{web_player}");
        assert!(web_player
            .to_ascii_lowercase()
            .contains("access-control-allow-origin: https://open.spotify.com"));

        let calls = music.recorded_calls();
        assert_eq!(calls.len(), 2);
        assert_eq!(calls[0].0, "status");
        assert_eq!(calls[0].1, serde_json::json!({"scope": "all"}));
    }

    #[test]
    fn music_api_records_plays_matches_history_and_publishes_a_batch() {
        let dir = test_dir("watchers-music-api-store");
        let bundles = dir.0.join("bundles");
        let batches = dir.0.join("batches");
        let store = Store::open(dir.0.join("state"), batches.clone()).unwrap();
        let server = Server::http("127.0.0.1:0").unwrap();
        let addr = server.server_addr().to_ip().unwrap();
        let send = |body: &str| {
            music_exchange(
                &server,
                addr,
                &bundles,
                &store,
                "POST",
                &[("Origin", ORIGIN), ("Content-Type", "application/json")],
                body,
            )
        };
        let match_body = r#"{"action":"match","payload":{"version":1,"records":[{"request_id":"row-1","kind":"spotify","title":"Blue Monday","artist":"New Order"}]}}"#;

        let recorded = send(
            r#"{"action":"records","payload":{"version":1,"records":[{"request_id":"ext-1","track_id":"spotify:blue monday::new order","day":20000}]}}"#,
        );
        assert!(recorded.starts_with("HTTP/1.1 200"), "{recorded}");
        assert_eq!(
            response_json(&recorded)["acks"],
            serde_json::json!(["ext-1"])
        );

        let status = response_json(&send(r#"{"action":"status","payload":{}}"#));
        assert_eq!(status["status"]["played_count"], serde_json::json!(1));
        assert_eq!(status["status"]["pending_count"], serde_json::json!(1));

        let matched = response_json(&send(match_body));
        assert_eq!(
            matched["results"][0]["request_id"],
            serde_json::json!("row-1")
        );
        assert_eq!(matched["results"][0]["played"], serde_json::json!(true));

        let synced = response_json(&send(r#"{"action":"sync_now","payload":{}}"#));
        assert_eq!(synced["published_records"], serde_json::json!(1));
        assert_eq!(synced["status"]["pending_count"], serde_json::json!(0));
        assert_eq!(synced["status"]["played_count"], serde_json::json!(1));

        let mut written = Vec::new();
        for entry in fs::read_dir(&batches).unwrap() {
            let path = entry.unwrap().path();
            if path.extension().is_some_and(|ext| ext == "jsonl") {
                written.push(path);
            }
        }
        assert_eq!(written.len(), 1);
        let batch = fs::read_to_string(&written[0]).unwrap();
        assert!(batch.contains(r#""type":"played""#), "{batch}");
        assert!(batch.contains("spotify:blue monday::new order"), "{batch}");

        let matched_again = response_json(&send(match_body));
        assert_eq!(
            matched_again["results"][0]["played"],
            serde_json::json!(true)
        );
    }
}
