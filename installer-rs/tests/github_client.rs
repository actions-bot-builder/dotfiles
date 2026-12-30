use commonui_installer::github::GitHubClient;
use commonui_installer::sha256_hex;
use std::fs;
use std::io::{Read, Write};
use std::net::TcpListener;
use std::os::unix::fs::PermissionsExt;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

static SEQ: AtomicU64 = AtomicU64::new(0);

struct TempDir(PathBuf);
impl TempDir {
    fn new(name: &str) -> Self {
        let path = std::env::temp_dir().join(format!(
            "commonui-github-test-{name}-{}-{}",
            std::process::id(),
            SEQ.fetch_add(1, Ordering::Relaxed)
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

struct MockResponse {
    status: u16,
    headers: Vec<(String, String)>,
    body: Vec<u8>,
}

fn response(status: u16, headers: &[(&str, &str)], body: &[u8]) -> MockResponse {
    MockResponse {
        status,
        headers: headers
            .iter()
            .map(|(key, value)| ((*key).to_owned(), (*value).to_owned()))
            .collect(),
        body: body.to_vec(),
    }
}

fn spawn_sequence(
    responses: Vec<MockResponse>,
) -> (String, Arc<Mutex<Vec<String>>>, thread::JoinHandle<()>) {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    let requests = Arc::new(Mutex::new(Vec::new()));
    let captured = Arc::clone(&requests);
    let handle = thread::spawn(move || {
        for response in responses {
            let (mut stream, _) = listener.accept().unwrap();
            let mut raw = Vec::new();
            let mut buf = [0u8; 4096];
            loop {
                let n = stream.read(&mut buf).unwrap_or(0);
                if n == 0 {
                    break;
                }
                raw.extend_from_slice(&buf[..n]);
                if raw.windows(4).any(|window| window == b"\r\n\r\n") {
                    break;
                }
            }
            captured
                .lock()
                .unwrap()
                .push(String::from_utf8_lossy(&raw).into_owned());
            let mut head = format!(
                "HTTP/1.1 {} {}\r\nContent-Length: {}\r\nConnection: close\r\n",
                response.status,
                if response.status == 304 { "Not Modified" } else { "OK" },
                response.body.len()
            );
            for (key, value) in response.headers {
                head.push_str(&format!("{key}: {value}\r\n"));
            }
            head.push_str("\r\n");
            let _ = stream.write_all(head.as_bytes());
            let _ = stream.write_all(&response.body);
            let _ = stream.flush();
        }
    });
    (format!("http://{addr}"), requests, handle)
}

#[test]
fn get_json_sends_etag_and_reuses_cached_body_on_not_modified() {
    let temp = TempDir::new("etag");
    let body = br#"{"name":"release"}"#;
    let (base, requests, handle) = spawn_sequence(vec![
        response(
            200,
            &[
                ("ETag", "\"etag-1\""),
                ("Link", "<http://example.invalid/next>; rel=\"next\""),
            ],
            body,
        ),
        response(304, &[("ETag", "\"etag-1\"")], b""),
    ]);
    let client = GitHubClient::new(Duration::from_secs(5), Some(&temp.0), false);
    client.set_token(None);
    let url = format!("{base}/repos/owner/apps/releases?per_page=100");

    let (first_body, first_link) = client.get_json(&url).unwrap();
    assert_eq!(first_body, body);
    assert_eq!(first_link, "<http://example.invalid/next>; rel=\"next\"");

    let (second_body, second_link) = client.get_json(&url).unwrap();
    assert_eq!(second_body, body);
    assert_eq!(second_link, "<http://example.invalid/next>; rel=\"next\"");

    handle.join().unwrap();
    let captured = requests.lock().unwrap();
    assert_eq!(captured.len(), 2);
    let first = captured[0].to_ascii_lowercase();
    let second = captured[1].to_ascii_lowercase();
    assert!(!first.contains("if-none-match:"));
    assert!(!first.contains("authorization:"));
    assert!(second.contains("if-none-match: \"etag-1\""));
}

#[test]
fn get_json_clears_a_401_token_and_retries_without_authorization() {
    let temp = TempDir::new("retry");
    let body = br#"{"name":"retried"}"#;
    let (base, requests, handle) = spawn_sequence(vec![
        response(401, &[], b"unauthorized"),
        response(200, &[("ETag", "\"etag-2\"")], body),
    ]);
    let client = GitHubClient::new(Duration::from_secs(5), Some(&temp.0), false);
    client.set_token(Some("bad_token-123".to_owned()));
    let url = format!("{base}/user");

    let (received, _) = client.get_json(&url).unwrap();
    assert_eq!(received, body);
    assert_eq!(client.current_token(), None);

    handle.join().unwrap();
    let captured = requests.lock().unwrap();
    assert_eq!(captured.len(), 2);
    let first = captured[0].to_ascii_lowercase();
    let second = captured[1].to_ascii_lowercase();
    assert!(first.contains("authorization: bearer bad_token-123"));
    assert!(!second.contains("authorization:"));
}

#[test]
fn download_clears_a_401_token_and_retries_without_authorization() {
    let temp = TempDir::new("download");
    let dest = temp.0.join("dest");
    fs::create_dir_all(&dest).unwrap();
    let payload = b"downloaded installer asset";
    let digest = sha256_hex(payload);
    let (base, requests, handle) = spawn_sequence(vec![
        response(401, &[], b"unauthorized"),
        response(200, &[], payload),
    ]);
    let client = GitHubClient::new(Duration::from_secs(5), Some(&temp.0), false);
    client.set_token(Some("expired_token-9".to_owned()));
    let url = format!("{base}/download/asset");

    let path = client
        .download_verified_to_dir(
            &url,
            &digest,
            &dest,
            "installer-",
            0o600,
            "application/octet-stream",
        )
        .unwrap();
    assert_eq!(fs::read(&path).unwrap(), payload);
    assert_eq!(fs::metadata(&path).unwrap().permissions().mode() & 0o777, 0o600);
    assert_eq!(client.current_token(), None);

    handle.join().unwrap();
    let captured = requests.lock().unwrap();
    assert_eq!(captured.len(), 2);
    let first = captured[0].to_ascii_lowercase();
    let second = captured[1].to_ascii_lowercase();
    assert!(first.contains("authorization: bearer expired_token-9"));
    assert!(!second.contains("authorization:"));
}
