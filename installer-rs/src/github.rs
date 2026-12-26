use crate::config::CONFIG_DIRECTORY;
use crate::{
    atomic_write, base64_decode, base64_encode, create_temp_file_in, hex_encode, is_sha256_hex,
    sha256_hex, which,
};
use serde_json::json;
use sha2::{Digest, Sha256};
use std::fs;
use std::io::{Read, Write};
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::time::Duration;

pub const USER_AGENT: &str = "commonui-installer";
pub const MAX_API_BYTES: u64 = 16 * 1024 * 1024;
pub const MAX_DOWNLOAD_BYTES: u64 = 128 * 1024 * 1024;
pub const DOWNLOAD_TIMEOUT_SECS: u64 = 300;

#[derive(Debug, Clone)]
pub struct HttpResponse {
    pub status: u16,
    pub body: Vec<u8>,
    pub etag: Option<String>,
    pub link: Option<String>,
}

pub struct GitHubClient {
    agent: ureq::Agent,
    cache_dir: Option<PathBuf>,
    token: Mutex<Option<String>>,
    auth_checked: Mutex<bool>,
}

impl GitHubClient {
    pub fn new(timeout: Duration, cache_home_data_dir: Option<&Path>, https_only: bool) -> Self {
        let agent: ureq::Agent = ureq::Agent::config_builder()
            .https_only(https_only)
            .http_status_as_error(false)
            .timeout_global(Some(timeout))
            .build()
            .into();
        let cache_dir =
            cache_home_data_dir.map(|d| d.join(CONFIG_DIRECTORY).join("github-http-cache"));
        Self {
            agent,
            cache_dir,
            token: Mutex::new(None),
            auth_checked: Mutex::new(false),
        }
    }

    pub fn set_token(&self, token: Option<String>) {
        let mut guard = self.token.lock().unwrap_or_else(|e| e.into_inner());
        *guard = token.filter(|t| is_valid_token(t));
        *self.auth_checked.lock().unwrap_or_else(|e| e.into_inner()) = true;
    }

    pub fn current_token(&self) -> Option<String> {
        let mut checked = self.auth_checked.lock().unwrap_or_else(|e| e.into_inner());
        if !*checked {
            *checked = true;
            drop(checked);
            let discovered = resolve_github_token();
            let mut guard = self.token.lock().unwrap_or_else(|e| e.into_inner());
            *guard = discovered;
            return guard.clone();
        }
        self.token.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }

    fn clear_token(&self) {
        let mut guard = self.token.lock().unwrap_or_else(|e| e.into_inner());
        *guard = None;
    }

    fn cache_path(&self, url: &str) -> Option<PathBuf> {
        let dir = self.cache_dir.as_ref()?;
        Some(dir.join(format!("{}.json", sha256_hex(url.as_bytes()))))
    }

    fn read_cache(&self, url: &str) -> Option<(String, Vec<u8>, String)> {
        let path = self.cache_path(url)?;
        let meta = fs::symlink_metadata(&path).ok()?;
        if meta.file_type().is_symlink() || !meta.is_file() {
            return None;
        }
        let text = fs::read_to_string(&path).ok()?;
        let val: serde_json::Value = serde_json::from_str(&text).ok()?;
        let etag = val.get("etag")?.as_str()?;
        let body_b64 = val.get("body")?.as_str()?;
        let link = val.get("link").and_then(serde_json::Value::as_str).unwrap_or("");
        if etag.is_empty()
            || etag.chars().any(|c| matches!(c, '\r' | '\n' | '\0'))
            || link.chars().any(|c| matches!(c, '\r' | '\0'))
        {
            return None;
        }
        let body = base64_decode(body_b64).ok()?;
        Some((etag.to_owned(), body, link.to_owned()))
    }

    fn write_cache(&self, url: &str, etag: &str, body: &[u8], link: &str) {
        let Some(path) = self.cache_path(url) else {
            return;
        };
        if let Some(parent) = path.parent() {
            let _ = fs::create_dir_all(parent);
            let _ = fs::set_permissions(parent, fs::Permissions::from_mode(0o700));
        }
        let payload = json!({
            "etag": etag,
            "body": base64_encode(body),
            "link": link,
        });
        if let Ok(bytes) = serde_json::to_vec(&payload) {
            let _ = atomic_write(&path, &bytes, 0o600);
        }
    }

    fn remove_cache(&self, url: &str) {
        if let Some(path) = self.cache_path(url)
            && fs::symlink_metadata(&path).is_ok()
        {
            let _ = fs::remove_file(path);
        }
    }

    fn do_get(&self, url: &str, accept: &str, etag: Option<&str>, token: Option<&str>) -> Result<HttpResponse, String> {
        let mut req = self
            .agent
            .get(url)
            .header("Accept", accept)
            .header("User-Agent", USER_AGENT);
        if let Some(tok) = token {
            req = req.header("Authorization", &format!("Bearer {tok}"));
        }
        if let Some(tag) = etag {
            req = req.header("If-None-Match", tag);
        }
        let mut resp = req.call().map_err(|e| format!("GitHub request failed: {e}"))?;
        let status = resp.status().as_u16();
        let resp_etag = resp
            .headers()
            .get("etag")
            .and_then(|v| v.to_str().ok())
            .map(|s| s.trim().to_owned());
        let resp_link = resp
            .headers()
            .get("link")
            .and_then(|v| v.to_str().ok())
            .map(str::to_owned);
        let body = if status == 304 {
            Vec::new()
        } else {
            resp.body_mut()
                .with_config()
                .limit(MAX_API_BYTES)
                .read_to_vec()
                .map_err(|e| format!("GitHub response read failed: {e}"))?
        };
        Ok(HttpResponse {
            status,
            body,
            etag: resp_etag,
            link: resp_link,
        })
    }

    pub fn get_json(&self, url: &str) -> Result<(Vec<u8>, String), String> {
        let cached = self.read_cache(url);
        let token = self.current_token();
        let resp = self.do_get(
            url,
            "application/vnd.github+json",
            cached.as_ref().map(|c| c.0.as_str()),
            token.as_deref(),
        )?;
        if resp.status == 304 {
            if let Some((_etag, body, link)) = cached {
                return Ok((body, link));
            }
            let mut fresh = self.do_get(url, "application/vnd.github+json", None, token.as_deref())?;
            if fresh.status == 401 && token.is_some() {
                self.clear_token();
                fresh = self.do_get(url, "application/vnd.github+json", None, None)?;
            }
            if fresh.status >= 400 {
                return Err(format!("GitHub returned HTTP {}", fresh.status));
            }
            let link = fresh.link.unwrap_or_default();
            if let Some(tag) = fresh.etag.as_deref().filter(|t| !t.is_empty())
                && !fresh.body.is_empty()
            {
                self.write_cache(url, tag, &fresh.body, &link);
            }
            return Ok((fresh.body, link));
        }
        if resp.status == 401 && token.is_some() {
            self.clear_token();
            let retry = self.do_get(url, "application/vnd.github+json", None, None)?;
            if retry.status >= 400 {
                return Err(format!("GitHub returned HTTP {}", retry.status));
            }
            if let Some(tag) = retry.etag.as_deref().filter(|t| !t.is_empty())
                && !retry.body.is_empty()
            {
                self.write_cache(url, tag, &retry.body, retry.link.as_deref().unwrap_or(""));
            }
            return Ok((retry.body, retry.link.unwrap_or_default()));
        }
        if resp.status >= 400 {
            return Err(format!("GitHub returned HTTP {}", resp.status));
        }
        let link = resp.link.unwrap_or_default();
        if let Some(tag) = resp.etag.as_deref().filter(|t| !t.is_empty())
            && !resp.body.is_empty()
        {
            self.write_cache(url, tag, &resp.body, &link);
        } else {
            self.remove_cache(url);
        }
        Ok((resp.body, link))
    }

    pub fn download_verified_to_dir(
        &self,
        url: &str,
        expected_sha256_hex: &str,
        dest_dir: &Path,
        prefix: &str,
        mode: u32,
        accept: &str,
    ) -> Result<PathBuf, String> {
        if !is_sha256_hex(expected_sha256_hex) {
            return Err("invalid expected SHA-256 digest".to_owned());
        }
        let token = self.current_token();
        let make_req = |tok: Option<&str>| {
            let mut req = self
                .agent
                .get(url)
                .header("Accept", accept)
                .header("User-Agent", USER_AGENT);
            if let Some(t) = tok {
                req = req.header("Authorization", &format!("Bearer {t}"));
            }
            req
        };
        let call_req = |tok: Option<&str>| {
            make_req(tok)
                .config()
                .timeout_global(Some(Duration::from_secs(DOWNLOAD_TIMEOUT_SECS)))
                .build()
                .call()
        };
        let mut resp = call_req(token.as_deref())
            .map_err(|e| format!("download request failed: {e}"))?;
        if resp.status().as_u16() == 401 && token.is_some() {
            self.clear_token();
            resp = call_req(None)
                .map_err(|e| format!("download retry failed: {e}"))?;
        }
        let status = resp.status().as_u16();
        if status >= 400 {
            return Err(format!("download returned HTTP {status}"));
        }

        let (temp_path, mut temp_file) = create_temp_file_in(dest_dir, prefix, mode)
            .map_err(|e| format!("could not create staging file: {e}"))?;
        let download_result = (|| -> Result<String, String> {
            let mut reader = resp.body_mut().as_reader();
            let mut hasher = Sha256::new();
            let mut buf = [0u8; 65536];
            let mut total: u64 = 0;
            loop {
                let n = reader
                    .read(&mut buf)
                    .map_err(|e| format!("download read failed: {e}"))?;
                if n == 0 {
                    break;
                }
                total = total.saturating_add(n as u64);
                if total > MAX_DOWNLOAD_BYTES {
                    return Err("downloaded asset exceeds maximum allowed size".to_owned());
                }
                temp_file
                    .write_all(&buf[..n])
                    .map_err(|e| format!("could not write staging file: {e}"))?;
                hasher.update(&buf[..n]);
            }
            temp_file
                .flush()
                .and_then(|_| temp_file.sync_all())
                .map_err(|e| format!("could not flush staging file: {e}"))?;
            Ok(hex_encode(&hasher.finalize()[..]))
        })();

        drop(temp_file);
        match download_result {
            Ok(actual) if actual == expected_sha256_hex => Ok(temp_path),
            Ok(actual) => {
                let _ = fs::remove_file(&temp_path);
                Err(format!(
                    "SHA-256 mismatch: expected {expected_sha256_hex}, got {actual}"
                ))
            }
            Err(err) => {
                let _ = fs::remove_file(&temp_path);
                Err(err)
            }
        }
    }
}

fn is_valid_token(token: &str) -> bool {
    !token.is_empty()
        && token
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
}

fn resolve_github_token() -> Option<String> {
    if let Ok(tok) = std::env::var("GITHUB_TOKEN") {
        let trimmed = tok.trim();
        if is_valid_token(trimmed) {
            return Some(trimmed.to_owned());
        }
    }
    if let Ok(tok) = std::env::var("GH_TOKEN") {
        let trimmed = tok.trim();
        if is_valid_token(trimmed) {
            return Some(trimmed.to_owned());
        }
    }
    let gh = which("gh")?;
    let output = crate::systemd::run_command_with_timeout(
        &gh.to_string_lossy(),
        &["auth", "token", "--hostname", "github.com"],
        Duration::from_secs(5),
    );
    if output.code != 0 {
        return None;
    }
    let token = output.stdout.trim().to_owned();
    is_valid_token(&token).then_some(token)
}
