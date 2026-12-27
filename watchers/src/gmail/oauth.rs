//! Minimal OAuth2 support for Gmail IMAP XOAUTH2 without app passwords.
//!
//! Uses a Google Auth Platform "Personal mode" Desktop app client: loopback
//! redirect (`http://127.0.0.1:<port>`), PKCE S256, and a refresh token saved
//! by `watchers gmail auth`. No public app verification or custom domain is
//! required for that single-account client.

use super::config::{OAuthClientConfig, PERSONAL_MODE_URL};
use super::imap::tls_transport;
use base64::Engine as _;
use ring::digest::{digest, SHA256};
use ring::rand::{SecureRandom, SystemRandom};
use serde::Deserialize;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::process::Command;
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

pub const AUTH_ENDPOINT: &str = "https://accounts.google.com/o/oauth2/v2/auth";
const TOKEN_HOST: &str = "oauth2.googleapis.com";
const TOKEN_PATH: &str = "/token";
pub const SCOPE: &str = "https://mail.google.com/";
const CALLBACK_TIMEOUT: Duration = Duration::from_secs(600);
const ACCESS_TOKEN_SKEW_SECS: u64 = 60;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct TokenResponse {
    pub access_token: String,
    pub expires_in: u64,
    pub refresh_token: Option<String>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CachedAccessToken {
    access_token: String,
    expires_at: u64,
    identity: String,
}

#[derive(Debug, Deserialize)]
struct RawTokenResponse {
    #[serde(default)]
    access_token: String,
    #[serde(default)]
    expires_in: Option<u64>,
    #[serde(default)]
    refresh_token: Option<String>,
    #[serde(default)]
    error: Option<String>,
    #[serde(default)]
    error_description: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum CallbackResult {
    Code { code: String, state: String },
    Error(String),
    Ignore,
}

/// Run the browser loopback flow and return the refresh token.
pub fn authorize_interactive(client: &OAuthClientConfig) -> Result<String, String> {
    let listener = TcpListener::bind(("127.0.0.1", 0))
        .map_err(|error| format!("could not bind OAuth loopback listener: {error}"))?;
    let port = listener
        .local_addr()
        .map_err(|error| format!("could not read OAuth loopback address: {error}"))?
        .port();
    let redirect_uri = format!("http://127.0.0.1:{port}");
    let verifier = random_token(48)?;
    let challenge = pkce_challenge(&verifier);
    let state = random_token(24)?;
    let url = authorization_url(
        &client.client_id,
        &redirect_uri,
        &state,
        &challenge,
        &client.email,
    );
    eprintln!(
        "watchers gmail: open this URL in a browser and finish Google sign-in for {}:",
        client.email
    );
    eprintln!("{url}");
    if let Err(error) = Command::new("xdg-open").arg(&url).spawn() {
        eprintln!("watchers gmail: could not launch xdg-open ({error}); open the URL above manually");
    }
    let code = wait_for_callback(&listener, &state, CALLBACK_TIMEOUT)?;
    let tokens = exchange_authorization_code(client, &code, &redirect_uri, &verifier)?;
    tokens.refresh_token.ok_or_else(|| {
        "Google did not return a refresh token; revoke the app at https://myaccount.google.com/permissions and run `watchers gmail auth` again".to_string()
    })
}

fn wait_for_callback(
    listener: &TcpListener,
    expected_state: &str,
    timeout: Duration,
) -> Result<String, String> {
    listener
        .set_nonblocking(true)
        .map_err(|error| format!("could not configure OAuth callback listener: {error}"))?;
    let deadline = Instant::now() + timeout;
    loop {
        if Instant::now() > deadline {
            return Err(format!(
                "timed out waiting for Google sign-in callback (setup help: {PERSONAL_MODE_URL})"
            ));
        }
        match listener.accept() {
            Ok((mut stream, _)) => {
                let _ = stream.set_nonblocking(false);
                let _ = stream.set_read_timeout(Some(Duration::from_secs(5)));
                let request = read_http_request_head(&mut stream);
                match parse_callback_request(&request) {
                    CallbackResult::Code { code, state } => {
                        if state != expected_state {
                            let _ = write_http_reply(
                                &mut stream,
                                400,
                                "OAuth state mismatch. Close this tab and run `watchers gmail auth` again.",
                            );
                            return Err("OAuth callback state mismatch".to_string());
                        }
                        let _ = write_http_reply(
                            &mut stream,
                            200,
                            "Gmail authorization complete. You can close this tab and return to the terminal.",
                        );
                        return Ok(code);
                    }
                    CallbackResult::Error(message) => {
                        let _ = write_http_reply(&mut stream, 400, &message);
                        return Err(message);
                    }
                    CallbackResult::Ignore => {
                        let _ = write_http_reply(&mut stream, 404, "Not found");
                    }
                }
            }
            Err(error) if error.kind() == std::io::ErrorKind::WouldBlock => {
                thread::sleep(Duration::from_millis(50));
            }
            Err(error) => return Err(format!("OAuth callback listener failed: {error}")),
        }
    }
}

fn read_http_request_head(stream: &mut TcpStream) -> String {
    let mut data = Vec::new();
    let mut chunk = [0u8; 1024];
    loop {
        match stream.read(&mut chunk) {
            Ok(0) => break,
            Ok(read) => {
                data.extend_from_slice(&chunk[..read]);
                if data.windows(4).any(|window| window == b"\r\n\r\n") || data.len() > 32_768 {
                    break;
                }
            }
            Err(_) => break,
        }
    }
    String::from_utf8_lossy(&data).into_owned()
}

fn write_http_reply(stream: &mut TcpStream, status: u16, message: &str) -> std::io::Result<()> {
    let reason = match status {
        200 => "OK",
        400 => "Bad Request",
        404 => "Not Found",
        _ => "Error",
    };
    let body = format!(
        "<!doctype html><html><head><meta charset=\"utf-8\"><title>Gmail watcher</title></head><body><p>{}</p></body></html>",
        html_escape(message)
    );
    write!(
        stream,
        "HTTP/1.1 {status} {reason}\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
        body.len()
    )?;
    stream.flush()
}

fn html_escape(value: &str) -> String {
    value
        .replace('&', "&amp;")
        .replace('<', "&lt;")
        .replace('>', "&gt;")
}

pub fn pkce_challenge(verifier: &str) -> String {
    let hash = digest(&SHA256, verifier.as_bytes());
    base64::engine::general_purpose::URL_SAFE_NO_PAD.encode(hash.as_ref())
}

fn random_token(bytes: usize) -> Result<String, String> {
    let rng = SystemRandom::new();
    let mut buffer = vec![0u8; bytes];
    rng.fill(&mut buffer)
        .map_err(|_| "could not read OS randomness for OAuth".to_string())?;
    Ok(base64::engine::general_purpose::URL_SAFE_NO_PAD.encode(buffer))
}

fn url_encode(value: &str) -> String {
    let mut encoded = String::with_capacity(value.len());
    for byte in value.bytes() {
        match byte {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'.' | b'_' | b'~' => {
                encoded.push(byte as char);
            }
            other => encoded.push_str(&format!("%{other:02X}")),
        }
    }
    encoded
}

fn url_decode(value: &str) -> Option<String> {
    let bytes = value.as_bytes();
    let mut decoded = Vec::with_capacity(bytes.len());
    let mut index = 0;
    while index < bytes.len() {
        match bytes[index] {
            b'+' => {
                decoded.push(b' ');
                index += 1;
            }
            b'%' => {
                if index + 2 >= bytes.len() {
                    return None;
                }
                let high = hex_value(bytes[index + 1])?;
                let low = hex_value(bytes[index + 2])?;
                decoded.push(high * 16 + low);
                index += 3;
            }
            other => {
                decoded.push(other);
                index += 1;
            }
        }
    }
    String::from_utf8(decoded).ok()
}

fn hex_value(byte: u8) -> Option<u8> {
    match byte {
        b'0'..=b'9' => Some(byte - b'0'),
        b'a'..=b'f' => Some(byte - b'a' + 10),
        b'A'..=b'F' => Some(byte - b'A' + 10),
        _ => None,
    }
}

pub fn authorization_url(
    client_id: &str,
    redirect_uri: &str,
    state: &str,
    challenge: &str,
    login_hint: &str,
) -> String {
    format!(
        "{AUTH_ENDPOINT}?client_id={}&redirect_uri={}&response_type=code&scope={}&access_type=offline&prompt=consent&code_challenge={}&code_challenge_method=S256&state={}&login_hint={}",
        url_encode(client_id),
        url_encode(redirect_uri),
        url_encode(SCOPE),
        url_encode(challenge),
        url_encode(state),
        url_encode(login_hint)
    )
}

fn form_body(params: &[(&str, &str)]) -> String {
    params
        .iter()
        .map(|(key, value)| format!("{}={}", url_encode(key), url_encode(value)))
        .collect::<Vec<_>>()
        .join("&")
}

fn exchange_code_body(
    client: &OAuthClientConfig,
    code: &str,
    redirect_uri: &str,
    code_verifier: &str,
) -> String {
    let mut params = vec![
        ("client_id", client.client_id.as_str()),
        ("code", code),
        ("code_verifier", code_verifier),
        ("grant_type", "authorization_code"),
        ("redirect_uri", redirect_uri),
    ];
    if !client.client_secret.is_empty() {
        params.push(("client_secret", client.client_secret.as_str()));
    }
    form_body(&params)
}

fn refresh_body(client: &OAuthClientConfig, refresh_token: &str) -> String {
    let mut params = vec![
        ("client_id", client.client_id.as_str()),
        ("refresh_token", refresh_token),
        ("grant_type", "refresh_token"),
    ];
    if !client.client_secret.is_empty() {
        params.push(("client_secret", client.client_secret.as_str()));
    }
    form_body(&params)
}

pub fn parse_token_json(body: &str) -> Result<TokenResponse, String> {
    let raw: RawTokenResponse = serde_json::from_str(body)
        .map_err(|error| format!("invalid Google OAuth response: {error}"))?;
    if let Some(error) = raw.error.filter(|value| !value.trim().is_empty()) {
        let description = raw.error_description.unwrap_or_default();
        let description = description.trim();
        return Err(if description.is_empty() {
            format!("Google OAuth error: {error}")
        } else {
            format!("Google OAuth error: {error}: {description}")
        });
    }
    if raw.access_token.trim().is_empty() {
        return Err("Google OAuth response had no access_token".to_string());
    }
    Ok(TokenResponse {
        access_token: raw.access_token,
        expires_in: raw.expires_in.unwrap_or(3600),
        refresh_token: raw
            .refresh_token
            .map(|token| token.trim().to_string())
            .filter(|token| !token.is_empty()),
    })
}

fn parse_http_response(raw: &[u8]) -> Result<(u16, String), String> {
    let split = raw
        .windows(4)
        .position(|window| window == b"\r\n\r\n")
        .ok_or_else(|| "incomplete HTTP response from Google".to_string())?;
    let head = String::from_utf8_lossy(&raw[..split]);
    let body = &raw[split + 4..];
    let status = head
        .lines()
        .next()
        .and_then(|line| line.split_whitespace().nth(1))
        .and_then(|code| code.parse::<u16>().ok())
        .ok_or_else(|| "invalid HTTP status line from Google".to_string())?;
    let mut chunked = false;
    let mut content_length: Option<usize> = None;
    for line in head.lines().skip(1) {
        if let Some((name, value)) = line.split_once(':') {
            match name.trim().to_ascii_lowercase().as_str() {
                "transfer-encoding" if value.to_ascii_lowercase().contains("chunked") => {
                    chunked = true;
                }
                "content-length" => {
                    content_length = value.trim().parse::<usize>().ok();
                }
                _ => {}
            }
        }
    }
    let body_bytes = if chunked {
        decode_chunked(body)?
    } else if let Some(length) = content_length {
        body[..length.min(body.len())].to_vec()
    } else {
        body.to_vec()
    };
    Ok((status, String::from_utf8_lossy(&body_bytes).into_owned()))
}

fn decode_chunked(mut rest: &[u8]) -> Result<Vec<u8>, String> {
    let mut decoded = Vec::new();
    loop {
        let line_end = rest
            .windows(2)
            .position(|window| window == b"\r\n")
            .ok_or_else(|| "incomplete chunked HTTP response".to_string())?;
        let header = String::from_utf8_lossy(&rest[..line_end]);
        let size_text = header.split(';').next().unwrap_or("").trim();
        let size = usize::from_str_radix(size_text, 16)
            .map_err(|_| "invalid chunk size in HTTP response".to_string())?;
        rest = &rest[line_end + 2..];
        if size == 0 {
            break;
        }
        if rest.len() < size + 2 {
            return Err("truncated chunk in HTTP response".to_string());
        }
        decoded.extend_from_slice(&rest[..size]);
        rest = &rest[size + 2..];
    }
    Ok(decoded)
}

fn response_is_complete(raw: &[u8]) -> bool {
    let Some(split) = raw
        .windows(4)
        .position(|window| window == b"\r\n\r\n")
    else {
        return false;
    };
    let head = String::from_utf8_lossy(&raw[..split]);
    let body = &raw[split + 4..];
    let mut chunked = false;
    let mut content_length: Option<usize> = None;
    for line in head.lines().skip(1) {
        if let Some((name, value)) = line.split_once(':') {
            match name.trim().to_ascii_lowercase().as_str() {
                "transfer-encoding" if value.to_ascii_lowercase().contains("chunked") => {
                    chunked = true;
                }
                "content-length" => content_length = value.trim().parse::<usize>().ok(),
                _ => {}
            }
        }
    }
    if chunked {
        decode_chunked(body).is_ok()
    } else if let Some(length) = content_length {
        body.len() >= length
    } else {
        false
    }
}

fn https_post(host: &str, path: &str, body: &str) -> Result<(u16, String), String> {
    let mut transport = tls_transport(host, 443, Duration::from_secs(30))?;
    let request = format!(
        "POST {path} HTTP/1.1\r\nHost: {host}\r\nContent-Type: application/x-www-form-urlencoded\r\nAccept: application/json\r\nContent-Length: {}\r\nConnection: close\r\nUser-Agent: watchers-gmail\r\n\r\n",
        body.len()
    );
    transport
        .write_all(request.as_bytes())
        .and_then(|_| transport.write_all(body.as_bytes()))
        .and_then(|_| transport.flush())
        .map_err(|error| format!("Google OAuth request failed: {error}"))?;
    let mut raw = Vec::new();
    let mut chunk = [0u8; 4096];
    loop {
        match transport.read(&mut chunk) {
            Ok(0) => break,
            Ok(read) => {
                raw.extend_from_slice(&chunk[..read]);
                if response_is_complete(&raw) {
                    break;
                }
            }
            Err(error)
                if error.kind() == std::io::ErrorKind::UnexpectedEof && !raw.is_empty() =>
            {
                break;
            }
            Err(error) => {
                return Err(format!("Google OAuth response read failed: {error}"));
            }
        }
    }
    parse_http_response(&raw)
}

fn token_http_error(status: u16, text: &str, retry_hint: &str) -> String {
    let detail = parse_token_json(text).err().unwrap_or_else(|| {
        let trimmed = text.trim();
        if trimmed.is_empty() {
            format!("HTTP {status}")
        } else {
            format!("HTTP {status}: {trimmed}")
        }
    });
    if text.contains("\"invalid_grant\"") {
        format!("Google OAuth rejected the grant: {detail}; {retry_hint}")
    } else {
        format!("Google OAuth token request failed: {detail}")
    }
}

fn post_token(body: &str, retry_hint: &str) -> Result<TokenResponse, String> {
    let (status, text) = https_post(TOKEN_HOST, TOKEN_PATH, body)?;
    if status == 200 {
        parse_token_json(&text)
    } else {
        Err(token_http_error(status, &text, retry_hint))
    }
}

pub fn exchange_authorization_code(
    client: &OAuthClientConfig,
    code: &str,
    redirect_uri: &str,
    code_verifier: &str,
) -> Result<TokenResponse, String> {
    let body = exchange_code_body(client, code, redirect_uri, code_verifier);
    post_token(&body, "run `watchers gmail auth` again")
}

pub fn refresh_access_token(
    client: &OAuthClientConfig,
    refresh_token: &str,
) -> Result<TokenResponse, String> {
    if refresh_token.trim().is_empty() {
        return Err("Gmail OAuth refresh token is empty; run `watchers gmail auth`".to_string());
    }
    let body = refresh_body(client, refresh_token);
    post_token(&body, "run `watchers gmail auth` again")
}

fn unix_now() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_secs())
        .unwrap_or(0)
}

/// Return a cached access token when it is still valid, otherwise refresh it.
pub fn ensure_access_token(
    client: &OAuthClientConfig,
    refresh_token: &str,
    cached: &mut Option<CachedAccessToken>,
) -> Result<String, String> {
    let now = unix_now();
    ensure_access_token_with(client, refresh_token, cached, now, refresh_access_token)
}

fn ensure_access_token_with<F>(
    client: &OAuthClientConfig,
    refresh_token: &str,
    cached: &mut Option<CachedAccessToken>,
    now: u64,
    refresh: F,
) -> Result<String, String>
where
    F: FnOnce(&OAuthClientConfig, &str) -> Result<TokenResponse, String>,
{
    let identity = format!("{}\n{}", client.email, client.client_id);
    if let Some(entry) = cached.as_ref() {
        if entry.identity == identity && entry.expires_at > now.saturating_add(ACCESS_TOKEN_SKEW_SECS)
        {
            return Ok(entry.access_token.clone());
        }
    }
    let response = refresh(client, refresh_token)?;
    if response.access_token.trim().is_empty() {
        return Err("Google OAuth refresh response had no access_token".to_string());
    }
    let expires_at = now.saturating_add(response.expires_in.max(ACCESS_TOKEN_SKEW_SECS + 1));
    let access_token = response.access_token;
    *cached = Some(CachedAccessToken {
        access_token: access_token.clone(),
        expires_at,
        identity,
    });
    Ok(access_token)
}

#[cfg(test)]
pub(crate) fn cached_for_tests(
    client: &OAuthClientConfig,
    access_token: &str,
    expires_at: u64,
) -> CachedAccessToken {
    CachedAccessToken {
        access_token: access_token.to_string(),
        expires_at,
        identity: format!("{}\n{}", client.email, client.client_id),
    }
}

pub fn parse_callback_request(request: &str) -> CallbackResult {
    let first_line = request.lines().next().unwrap_or("");
    let target = first_line.split_whitespace().nth(1).unwrap_or("");
    let query = match target.split_once('?') {
        Some((_, query)) => query,
        None => return CallbackResult::Ignore,
    };
    let mut params: Vec<(String, String)> = Vec::new();
    for pair in query.split('&').filter(|pair| !pair.is_empty()) {
        let (key, value) = pair.split_once('=').unwrap_or((pair, ""));
        let key = url_decode(key).unwrap_or_else(|| key.to_string());
        let value = url_decode(value).unwrap_or_else(|| value.to_string());
        params.push((key, value));
    }
    let param = |name: &str| {
        params
            .iter()
            .find(|(key, _)| key == name)
            .map(|(_, value)| value.as_str())
    };
    if let Some(error) = param("error") {
        let message = match param("error_description").filter(|value| !value.is_empty()) {
            Some(description) => format!("Google authorization failed: {error}: {description}"),
            None => format!("Google authorization failed: {error}"),
        };
        return CallbackResult::Error(message);
    }
    match (param("code"), param("state")) {
        (Some(code), Some(state)) if !code.is_empty() && !state.is_empty() => {
            CallbackResult::Code {
                code: code.to_string(),
                state: state.to_string(),
            }
        }
        (Some(_), _) => CallbackResult::Error("Google OAuth callback did not include state".into()),
        _ => CallbackResult::Ignore,
    }
}

#[cfg(test)]
mod tests {
    use super::{
        authorization_url, ensure_access_token_with, exchange_code_body, parse_callback_request,
        parse_http_response, parse_token_json, pkce_challenge, refresh_body, response_is_complete,
        CallbackResult, CachedAccessToken, OAuthClientConfig, TokenResponse,
    };
    use std::cell::Cell;

    fn client() -> OAuthClientConfig {
        OAuthClientConfig {
            email: "user@gmail.com".to_string(),
            client_id: "cid.apps.googleusercontent.com".to_string(),
            client_secret: "GOCSPX-secret".to_string(),
        }
    }

    #[test]
    fn pkce_challenge_matches_rfc7636_vector() {
        assert_eq!(pkce_challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"), "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
    }

    #[test]
    fn authorization_url_encodes_params_and_asks_for_offline_consent() {
        let url = authorization_url(
            "cid.apps.googleusercontent.com",
            "http://127.0.0.1:43210",
            "state-123",
            "challenge-456",
            "user@gmail.com",
        );
        assert!(url.starts_with("https://accounts.google.com/o/oauth2/v2/auth?"));
        assert!(url.contains("client_id=cid.apps.googleusercontent.com"));
        assert!(url.contains("redirect_uri=http%3A%2F%2F127.0.0.1%3A43210"));
        assert!(url.contains("response_type=code"));
        assert!(url.contains("scope=https%3A%2F%2Fmail.google.com%2F"));
        assert!(url.contains("access_type=offline"));
        assert!(url.contains("prompt=consent"));
        assert!(url.contains("code_challenge=challenge-456"));
        assert!(url.contains("code_challenge_method=S256"));
        assert!(url.contains("state=state-123"));
        assert!(url.contains("login_hint=user%40gmail.com"));
    }

    #[test]
    fn token_request_bodies_encode_credentials_and_optional_secret() {
        let body = exchange_code_body(&client(), "code/with+chars", "http://127.0.0.1:9", "verifier");
        assert!(body.contains("client_id=cid.apps.googleusercontent.com"));
        assert!(body.contains("client_secret=GOCSPX-secret"));
        assert!(body.contains("code=code%2Fwith%2Bchars"));
        assert!(body.contains("code_verifier=verifier"));
        assert!(body.contains("grant_type=authorization_code"));
        assert!(body.contains("redirect_uri=http%3A%2F%2F127.0.0.1%3A9"));

        let body = refresh_body(&client(), "refresh+token");
        assert!(body.contains("grant_type=refresh_token"));
        assert!(body.contains("refresh_token=refresh%2Btoken"));
        assert!(body.contains("client_secret=GOCSPX-secret"));

        let mut public = client();
        public.client_secret.clear();
        assert!(!refresh_body(&public, "r").contains("client_secret="));
    }

    #[test]
    fn token_json_success_and_errors_are_parsed() {
        let tokens = parse_token_json(
            r#"{"access_token":"ya29.token","expires_in":3599,"refresh_token":"1//refresh","scope":"https://mail.google.com/"}"#,
        )
        .unwrap();
        assert_eq!(
            tokens,
            TokenResponse {
                access_token: "ya29.token".to_string(),
                expires_in: 3599,
                refresh_token: Some("1//refresh".to_string()),
            }
        );
        let error = parse_token_json(
            r#"{"error":"invalid_grant","error_description":"Token has been expired or revoked."}"#,
        )
        .unwrap_err();
        assert!(error.contains("invalid_grant"));
        assert!(error.contains("expired or revoked"));
        assert!(parse_token_json(r#"{"access_token":""}"#).is_err());
        assert!(parse_token_json("not json").is_err());
    }

    #[test]
    fn http_response_parser_handles_content_length_and_chunking() {
        let content = b"HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\n{\"ok\":true}x";
        assert_eq!(
            parse_http_response(content).unwrap(),
            (200, "{\"ok\":true}".to_string())
        );
        let chunked = b"HTTP/1.1 400 Bad Request\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
        assert_eq!(
            parse_http_response(chunked).unwrap(),
            (400, "hello world".to_string())
        );
        assert!(parse_http_response(b"incomplete").is_err());
        assert!(!response_is_complete(b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n123"));
        assert!(response_is_complete(b"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\n123extra"));
        assert!(!response_is_complete(
            b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nab"
        ));
        assert!(response_is_complete(
            b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nok\r\n0\r\n\r\n"
        ));
    }

    #[test]
    fn callback_parser_extracts_code_and_decodes_errors() {
        let code = parse_callback_request(
            "GET /?code=abc%2Fdef&state=state-123 HTTP/1.1\r\nHost: 127.0.0.1:9\r\n\r\n",
        );
        assert_eq!(
            code,
            CallbackResult::Code {
                code: "abc/def".to_string(),
                state: "state-123".to_string(),
            }
        );
        let error = parse_callback_request(
            "GET /?error=access_denied&error_description=User+denied HTTP/1.1\r\n\r\n",
        );
        assert_eq!(
            error,
            CallbackResult::Error(
                "Google authorization failed: access_denied: User denied".to_string()
            )
        );
        assert_eq!(
            parse_callback_request("GET /favicon.ico HTTP/1.1\r\n\r\n"),
            CallbackResult::Ignore
        );
    }

    #[test]
    fn access_token_cache_refreshes_only_when_missing_or_expiring() {
        let config = client();
        let mut cached: Option<CachedAccessToken> = None;
        let calls = Cell::new(0);
        let refresh = |_: &OAuthClientConfig, _: &str| {
            calls.set(calls.get() + 1);
            Ok(TokenResponse {
                access_token: format!("token-{}", calls.get()),
                expires_in: 3600,
                refresh_token: None,
            })
        };
        let first = ensure_access_token_with(&config, "refresh", &mut cached, 1000, |c, r| {
            refresh(c, r)
        })
        .unwrap();
        assert_eq!(first, "token-1");
        let second = ensure_access_token_with(&config, "refresh", &mut cached, 2000, |c, r| {
            refresh(c, r)
        })
        .unwrap();
        assert_eq!(second, "token-1");
        assert_eq!(calls.get(), 1);
        let third = ensure_access_token_with(&config, "refresh", &mut cached, 4601, |c, r| {
            refresh(c, r)
        })
        .unwrap();
        assert_eq!(third, "token-2");
        assert_eq!(calls.get(), 2);

        let mut other = client();
        other.email = "other@gmail.com".to_string();
        let fourth = ensure_access_token_with(&other, "refresh", &mut cached, 4602, |c, r| {
            refresh(c, r)
        })
        .unwrap();
        assert_eq!(fourth, "token-3");
    }
}
