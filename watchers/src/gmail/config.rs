//! Gmail IMAP IDLE watcher configuration loading and validation.
//!
//! The user-editable JSONC file lives at
//! `$XDG_CONFIG_HOME/watchers/gmail-watcher.json` (or
//! `~/.config/watchers/gmail-watcher.json`). `WATCHERS_GMAIL_EMAIL` and
//! `WATCHERS_GMAIL_APP_PASSWORD` override the file credentials, and
//! `WATCHERS_GMAIL_CONFIG` selects another config path. Unknown keys and
//! future `data_revision` values stay readable.

use crate::data_revision::parse_jsonc;
use serde::Deserialize;
use std::env;
use std::fmt;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};

const DEFAULT_HOST: &str = "imap.gmail.com";
const DEFAULT_PORT: u16 = 993;
const DEFAULT_MAILBOX: &str = "INBOX";
const DEFAULT_KEEP_MAILS: usize = 30;
const DEFAULT_MAX_BODY_BYTES: usize = 64 * 1024;
const DEFAULT_IDLE_TIMEOUT_SECS: u64 = 1740;
const DEFAULT_RECONNECT_DELAY_SECS: u64 = 10;

#[derive(Clone, Debug, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct GmailConfig {
    pub host: String,
    pub port: u16,
    pub email: String,
    pub app_password: String,
    pub mailbox: String,
    pub keep_mails: usize,
    pub max_body_bytes: usize,
    pub idle_timeout_secs: u64,
    pub reconnect_delay_secs: u64,
}

impl Default for GmailConfig {
    fn default() -> Self {
        Self {
            host: DEFAULT_HOST.to_string(),
            port: DEFAULT_PORT,
            email: String::new(),
            app_password: String::new(),
            mailbox: DEFAULT_MAILBOX.to_string(),
            keep_mails: DEFAULT_KEEP_MAILS,
            max_body_bytes: DEFAULT_MAX_BODY_BYTES,
            idle_timeout_secs: DEFAULT_IDLE_TIMEOUT_SECS,
            reconnect_delay_secs: DEFAULT_RECONNECT_DELAY_SECS,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ConfigError {
    NotConfigured(String),
    Invalid(String),
}

impl fmt::Display for ConfigError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::NotConfigured(message) | Self::Invalid(message) => f.write_str(message),
        }
    }
}

impl std::error::Error for ConfigError {}

pub fn config_path() -> PathBuf {
    if let Some(path) = env::var_os("WATCHERS_GMAIL_CONFIG") {
        if !path.is_empty() {
            return PathBuf::from(path);
        }
    }
    config_home().join("watchers").join("gmail-watcher.json")
}

pub fn cache_dir() -> PathBuf {
    if let Some(home) = env::var_os("XDG_CACHE_HOME") {
        if !home.is_empty() {
            return PathBuf::from(home).join("watchers").join("gmail");
        }
    }
    home_dir().join(".cache").join("watchers").join("gmail")
}

fn config_home() -> PathBuf {
    if let Some(home) = env::var_os("XDG_CONFIG_HOME") {
        if !home.is_empty() {
            return PathBuf::from(home);
        }
    }
    home_dir().join(".config")
}

fn home_dir() -> PathBuf {
    env::var_os("HOME")
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("."))
}

pub fn load_config() -> Result<GmailConfig, ConfigError> {
    load_config_at(
        &config_path(),
        env::var("WATCHERS_GMAIL_EMAIL").ok(),
        env::var("WATCHERS_GMAIL_APP_PASSWORD").ok(),
    )
}

pub fn load_config_at(
    path: &Path,
    email_override: Option<String>,
    password_override: Option<String>,
) -> Result<GmailConfig, ConfigError> {
    let mut config = GmailConfig::default();
    match fs::read_to_string(path) {
        Ok(text) => {
            let value = parse_jsonc(&text)
                .map_err(|error| ConfigError::Invalid(format!("{}: {error}", path.display())))?;
            config = serde_json::from_value(value)
                .map_err(|error| ConfigError::Invalid(format!("{}: {error}", path.display())))?;
        }
        Err(error) if error.kind() == io::ErrorKind::NotFound => {}
        Err(error) => {
            return Err(ConfigError::Invalid(format!(
                "could not read {}: {error}",
                path.display()
            )));
        }
    }

    if let Some(email) = email_override.filter(|value| !value.trim().is_empty()) {
        config.email = email;
    }
    if let Some(password) = password_override.filter(|value| !value.trim().is_empty()) {
        config.app_password = password;
    }
    config.email = config.email.trim().to_string();
    config.app_password = config.app_password.trim().to_string();
    config.host = config.host.trim().to_string();
    config.mailbox = config.mailbox.trim().to_string();

    if config.email.is_empty() || config.app_password.is_empty() {
        return Err(ConfigError::NotConfigured(format!(
            "Gmail watcher is not configured; set email and app_password in {} or set WATCHERS_GMAIL_EMAIL and WATCHERS_GMAIL_APP_PASSWORD (use a Gmail app password, not your account password)",
            path.display()
        )));
    }

    reject_unsafe("host", &config.host)?;
    if config
        .host
        .bytes()
        .any(|byte| byte.is_ascii_whitespace() || !byte.is_ascii_graphic())
    {
        return Err(ConfigError::Invalid(
            "Gmail host must be a plain hostname".to_string(),
        ));
    }
    if config.port == 0 {
        return Err(ConfigError::Invalid(
            "Gmail port must not be zero".to_string(),
        ));
    }
    reject_unsafe("email", &config.email)?;
    reject_unsafe("app_password", &config.app_password)?;
    reject_unsafe("mailbox", &config.mailbox)?;
    if config.mailbox.is_empty() {
        return Err(ConfigError::Invalid(
            "Gmail mailbox must not be empty".to_string(),
        ));
    }

    config.keep_mails = config.keep_mails.clamp(1, 500);
    config.max_body_bytes = config.max_body_bytes.clamp(1024, 1_048_576);
    // Gmail drops an IDLE connection after about 30 minutes; re-issue DONE
    // before that even if the file asks for a longer timeout.
    config.idle_timeout_secs = config.idle_timeout_secs.clamp(30, 1740);
    config.reconnect_delay_secs = config.reconnect_delay_secs.clamp(1, 3600);
    Ok(config)
}

fn reject_unsafe(name: &str, value: &str) -> Result<(), ConfigError> {
    if value.is_empty() {
        return Err(ConfigError::Invalid(format!(
            "Gmail {name} must not be empty"
        )));
    }
    if value.bytes().any(|byte| matches!(byte, 0 | b'\r' | b'\n')) {
        return Err(ConfigError::Invalid(format!(
            "Gmail {name} must not contain control characters"
        )));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{load_config_at, ConfigError, GmailConfig};
    use std::fs;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};

    static NEXT_ID: AtomicU64 = AtomicU64::new(0);

    fn temp_path() -> PathBuf {
        let dir = std::env::temp_dir().join(format!(
            "watchers-gmail-config-{}-{}",
            std::process::id(),
            NEXT_ID.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir_all(&dir).expect("create test dir");
        dir.join("gmail-watcher.json")
    }

    #[test]
    fn missing_file_uses_env_overrides_and_app_password_defaults() {
        let path = temp_path();
        let error = load_config_at(&path, None, None).expect_err("not configured");
        assert!(matches!(error, ConfigError::NotConfigured(_)));
        assert!(error.to_string().contains("WATCHERS_GMAIL_EMAIL"));

        let config = load_config_at(
            &path,
            Some(" user@gmail.com ".to_string()),
            Some(" app-password ".to_string()),
        )
        .expect("env credentials configure watcher");
        assert_eq!(config, GmailConfig {
            email: "user@gmail.com".to_string(),
            app_password: "app-password".to_string(),
            ..GmailConfig::default()
        });
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn jsonc_file_reads_known_fields_ignores_unknown_and_allows_env_override() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{
                // comments are supported
                "data_revision": 99,
                "email": "file@gmail.com",
                "app_password": "file-password",
                "keep_mails": 99999,
                "max_body_bytes": 1,
                "idle_timeout_secs": 1,
                "future_setting": { "nested": true },
            }"#,
        )
        .expect("write config");
        let config = load_config_at(&path, None, Some("env-password".to_string()))
            .expect("load future rev config");
        assert_eq!(config.email, "file@gmail.com");
        assert_eq!(config.app_password, "env-password");
        assert_eq!(config.keep_mails, 500);
        assert_eq!(config.max_body_bytes, 1024);
        assert_eq!(config.idle_timeout_secs, 30);
        assert_eq!(config.host, "imap.gmail.com");
        assert_eq!(config.mailbox, "INBOX");
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn invalid_json_and_control_characters_are_rejected() {
        let path = temp_path();
        fs::write(&path, "{ not json").expect("write invalid config");
        assert!(matches!(
            load_config_at(&path, Some("a@gmail.com".into()), Some("pw".into())),
            Err(ConfigError::Invalid(_))
        ));

        fs::write(
            &path,
            r#"{ "email": "a@gmail.com\r\nA0001 LOGOUT", "app_password": "pw" }"#,
        )
        .expect("write injection config");
        let error = load_config_at(&path, None, None).expect_err("reject controls");
        assert!(matches!(error, ConfigError::Invalid(_)));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }
}
