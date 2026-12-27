//! Gmail IMAP IDLE watcher configuration loading and validation.
//!
//! The user-editable JSONC file lives at
//! `$XDG_CONFIG_HOME/watchers/gmail-watcher.json` (or
//! `~/.config/watchers/gmail-watcher.json`). Credentials can use a Gmail app
//! password (`app_password`) or OAuth2 Personal mode
//! (`"auth": "oauth2"`, `client_id`, `client_secret`, plus a refresh token from
//! `watchers gmail auth`). `WATCHERS_GMAIL_CONFIG` selects another config
//! path; `WATCHERS_GMAIL_EMAIL`, `WATCHERS_GMAIL_APP_PASSWORD`,
//! `WATCHERS_GMAIL_CLIENT_ID`, `WATCHERS_GMAIL_CLIENT_SECRET`, and
//! `WATCHERS_GMAIL_REFRESH_TOKEN` override file values. Unknown keys and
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

pub const PERSONAL_MODE_URL: &str = "https://console.cloud.google.com/auth/overview/personal";

#[derive(Clone, Debug, Deserialize, PartialEq, Eq)]
#[serde(default)]
pub struct GmailConfig {
    pub host: String,
    pub port: u16,
    pub email: String,
    pub app_password: String,
    /// `"app_password"`, `"oauth2"`, or empty to infer from which fields are set.
    pub auth: String,
    pub client_id: String,
    pub client_secret: String,
    pub refresh_token: String,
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
            auth: String::new(),
            client_id: String::new(),
            client_secret: String::new(),
            refresh_token: String::new(),
            mailbox: DEFAULT_MAILBOX.to_string(),
            keep_mails: DEFAULT_KEEP_MAILS,
            max_body_bytes: DEFAULT_MAX_BODY_BYTES,
            idle_timeout_secs: DEFAULT_IDLE_TIMEOUT_SECS,
            reconnect_delay_secs: DEFAULT_RECONNECT_DELAY_SECS,
        }
    }
}

impl GmailConfig {
    pub fn uses_oauth(&self) -> bool {
        match self.auth.trim().to_ascii_lowercase().as_str() {
            "oauth2" | "oauth" => true,
            "app_password" | "app-password" | "password" | "basic" => false,
            _ => {
                self.app_password.is_empty()
                    && (!self.client_id.is_empty()
                        || !self.client_secret.is_empty()
                        || !self.refresh_token.is_empty())
            }
        }
    }

    pub fn oauth_client(&self) -> OAuthClientConfig {
        OAuthClientConfig {
            email: self.email.clone(),
            client_id: self.client_id.clone(),
            client_secret: self.client_secret.clone(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OAuthClientConfig {
    pub email: String,
    pub client_id: String,
    pub client_secret: String,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ConfigOverrides {
    pub email: Option<String>,
    pub app_password: Option<String>,
    pub client_id: Option<String>,
    pub client_secret: Option<String>,
    pub refresh_token: Option<String>,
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

pub fn oauth_token_path() -> PathBuf {
    super::store::oauth_token_path(&cache_dir())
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

fn env_overrides() -> ConfigOverrides {
    ConfigOverrides {
        email: env::var("WATCHERS_GMAIL_EMAIL").ok(),
        app_password: env::var("WATCHERS_GMAIL_APP_PASSWORD").ok(),
        client_id: env::var("WATCHERS_GMAIL_CLIENT_ID").ok(),
        client_secret: env::var("WATCHERS_GMAIL_CLIENT_SECRET").ok(),
        refresh_token: env::var("WATCHERS_GMAIL_REFRESH_TOKEN").ok(),
    }
}

pub fn load_config() -> Result<GmailConfig, ConfigError> {
    let cached_refresh = super::store::read_refresh_token(&oauth_token_path());
    load_config_at(&config_path(), env_overrides(), cached_refresh)
}

pub fn load_config_at(
    path: &Path,
    overrides: ConfigOverrides,
    cached_refresh_token: Option<String>,
) -> Result<GmailConfig, ConfigError> {
    let mut config = read_config_file(path)?;
    let refresh_from_env = clean_override(overrides.refresh_token.clone());
    apply_override(&mut config.email, overrides.email);
    apply_override(&mut config.app_password, overrides.app_password);
    apply_override(&mut config.client_id, overrides.client_id);
    apply_override(&mut config.client_secret, overrides.client_secret);
    apply_override(&mut config.refresh_token, overrides.refresh_token);
    if refresh_from_env.is_none() {
        if let Some(cached) = clean_override(cached_refresh_token) {
            config.refresh_token = cached;
        }
    }
    config.email = config.email.trim().to_string();
    config.app_password = config.app_password.trim().to_string();
    config.client_id = config.client_id.trim().to_string();
    config.client_secret = config.client_secret.trim().to_string();
    config.refresh_token = config.refresh_token.trim().to_string();
    config.host = config.host.trim().to_string();
    config.mailbox = config.mailbox.trim().to_string();

    let auth = config.auth.trim().to_ascii_lowercase();
    match auth.as_str() {
        "" | "oauth2" | "oauth" | "app_password" | "app-password" | "password" | "basic" => {}
        _ => {
            return Err(ConfigError::Invalid(
                "Gmail auth must be \"oauth2\" or \"app_password\"".to_string(),
            ));
        }
    }
    let oauth = config.uses_oauth();

    if config.email.is_empty() {
        return Err(ConfigError::NotConfigured(not_configured_message(path)));
    }
    reject_unsafe("email", &config.email)?;
    if oauth {
        if config.client_id.is_empty() {
            return Err(ConfigError::NotConfigured(format!(
                "Gmail OAuth needs a Personal mode Desktop app client_id; create one at {PERSONAL_MODE_URL} and add client_id/client_secret to {}",
                path.display()
            )));
        }
        reject_unsafe("client_id", &config.client_id)?;
        if !config.client_secret.is_empty() {
            reject_unsafe("client_secret", &config.client_secret)?;
        }
        if config.refresh_token.is_empty() {
            return Err(ConfigError::NotConfigured(format!(
                "Gmail OAuth is not authorized yet; add client_id and client_secret, then run `watchers gmail auth` (Personal mode setup: {PERSONAL_MODE_URL})"
            )));
        }
        reject_unsafe("refresh_token", &config.refresh_token)?;
    } else {
        if config.app_password.is_empty() {
            return Err(ConfigError::NotConfigured(not_configured_message(path)));
        }
        reject_unsafe("app_password", &config.app_password)?;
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

pub fn load_oauth_client() -> Result<OAuthClientConfig, ConfigError> {
    load_oauth_client_at(&config_path(), env_overrides())
}

pub fn load_oauth_client_at(
    path: &Path,
    overrides: ConfigOverrides,
) -> Result<OAuthClientConfig, ConfigError> {
    let mut config = read_config_file(path)?;
    apply_override(&mut config.email, overrides.email);
    apply_override(&mut config.client_id, overrides.client_id);
    apply_override(&mut config.client_secret, overrides.client_secret);
    let email = config.email.trim().to_string();
    let client_id = config.client_id.trim().to_string();
    let client_secret = config.client_secret.trim().to_string();
    if email.is_empty() {
        return Err(ConfigError::NotConfigured(format!(
            "Gmail OAuth needs an email address in {} or WATCHERS_GMAIL_EMAIL",
            path.display()
        )));
    }
    reject_unsafe("email", &email)?;
    if client_id.is_empty() {
        return Err(ConfigError::NotConfigured(format!(
            "Gmail OAuth needs client_id and client_secret from a Personal mode Desktop app ({PERSONAL_MODE_URL}); add them to {} or set WATCHERS_GMAIL_CLIENT_ID / WATCHERS_GMAIL_CLIENT_SECRET",
            path.display()
        )));
    }
    reject_unsafe("client_id", &client_id)?;
    if !client_secret.is_empty() {
        reject_unsafe("client_secret", &client_secret)?;
    }
    Ok(OAuthClientConfig {
        email,
        client_id,
        client_secret,
    })
}

fn read_config_file(path: &Path) -> Result<GmailConfig, ConfigError> {
    match fs::read_to_string(path) {
        Ok(text) => {
            let value = parse_jsonc(&text)
                .map_err(|error| ConfigError::Invalid(format!("{}: {error}", path.display())))?;
            serde_json::from_value(value)
                .map_err(|error| ConfigError::Invalid(format!("{}: {error}", path.display())))
        }
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(GmailConfig::default()),
        Err(error) => Err(ConfigError::Invalid(format!(
            "could not read {}: {error}",
            path.display()
        ))),
    }
}

fn apply_override(field: &mut String, value: Option<String>) {
    if let Some(clean) = clean_override(value) {
        *field = clean;
    }
}

fn clean_override(value: Option<String>) -> Option<String> {
    value
        .map(|value| value.trim().to_string())
        .filter(|value| !value.is_empty())
}

fn not_configured_message(path: &Path) -> String {
    format!(
        "Gmail watcher is not configured in {}.\nApp password: set email and app_password (requires 2-Step Verification), or WATCHERS_GMAIL_EMAIL / WATCHERS_GMAIL_APP_PASSWORD.\nOAuth2 (no app password): set \"auth\": \"oauth2\", email, client_id, and client_secret from a Personal mode Desktop app ({PERSONAL_MODE_URL}), then run `watchers gmail auth`.",
        path.display()
    )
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
    use super::{
        load_config_at, load_oauth_client_at, ConfigError, ConfigOverrides, GmailConfig,
        PERSONAL_MODE_URL,
    };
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

    fn overrides(email: Option<&str>, password: Option<&str>) -> ConfigOverrides {
        ConfigOverrides {
            email: email.map(str::to_string),
            app_password: password.map(str::to_string),
            ..ConfigOverrides::default()
        }
    }

    #[test]
    fn missing_file_uses_env_overrides_and_app_password_defaults() {
        let path = temp_path();
        let error =
            load_config_at(&path, ConfigOverrides::default(), None).expect_err("not configured");
        assert!(matches!(error, ConfigError::NotConfigured(_)));
        assert!(error.to_string().contains("WATCHERS_GMAIL_EMAIL"));
        assert!(error.to_string().contains("watchers gmail auth"));

        let config = load_config_at(
            &path,
            overrides(Some(" user@gmail.com "), Some(" app-password ")),
            None,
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
        let config = load_config_at(
            &path,
            ConfigOverrides {
                app_password: Some("env-password".to_string()),
                ..ConfigOverrides::default()
            },
            None,
        )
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
            load_config_at(
                &path,
                overrides(Some("a@gmail.com"), Some("pw")),
                None
            ),
            Err(ConfigError::Invalid(_))
        ));

        fs::write(
            &path,
            r#"{ "email": "a@gmail.com\r\nA0001 LOGOUT", "app_password": "pw" }"#,
        )
        .expect("write injection config");
        let error = load_config_at(&path, ConfigOverrides::default(), None)
            .expect_err("reject controls");
        assert!(matches!(error, ConfigError::Invalid(_)));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn oauth_mode_uses_cached_refresh_token_and_env_overrides() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{
                "auth": "oauth2",
                "email": "file@gmail.com",
                "client_id": "client-id.apps.googleusercontent.com",
                "client_secret": "GOCSPX-secret",
                "future_setting": true,
            }"#,
        )
        .expect("write oauth config");
        let config = load_config_at(
            &path,
            ConfigOverrides::default(),
            Some("cached-refresh-token".to_string()),
        )
        .expect("load oauth config with cached token");
        assert!(config.uses_oauth());
        assert_eq!(config.refresh_token, "cached-refresh-token");
        assert_eq!(
            config.oauth_client().client_id,
            "client-id.apps.googleusercontent.com"
        );

        let config = load_config_at(
            &path,
            ConfigOverrides {
                email: Some("env@gmail.com".to_string()),
                refresh_token: Some("env-refresh-token".to_string()),
                ..ConfigOverrides::default()
            },
            Some("cached-refresh-token".to_string()),
        )
        .expect("env overrides win");
        assert_eq!(config.email, "env@gmail.com");
        assert_eq!(config.refresh_token, "env-refresh-token");
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn oauth_requires_client_id_and_authorization() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{ "auth": "oauth2", "email": "a@gmail.com" }"#,
        )
        .expect("write config");
        let error = load_config_at(&path, ConfigOverrides::default(), None)
            .expect_err("missing client id");
        assert!(matches!(error, ConfigError::NotConfigured(_)));
        assert!(error.to_string().contains(PERSONAL_MODE_URL));

        fs::write(
            &path,
            r#"{ "auth": "oauth2", "email": "a@gmail.com", "client_id": "cid" }"#,
        )
        .expect("write config");
        let error = load_config_at(&path, ConfigOverrides::default(), None)
            .expect_err("missing refresh token");
        assert!(matches!(error, ConfigError::NotConfigured(_)));
        assert!(error.to_string().contains("watchers gmail auth"));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn oauth_is_inferred_when_only_oauth_fields_are_present() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{
                "email": "a@gmail.com",
                "client_id": "cid",
                "client_secret": "secret",
                "refresh_token": "manual-token",
            }"#,
        )
        .expect("write config");
        let config = load_config_at(&path, ConfigOverrides::default(), None)
            .expect("infer oauth from fields");
        assert!(config.uses_oauth());
        assert_eq!(config.refresh_token, "manual-token");
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn oauth_client_setup_reads_config_and_env_without_refresh_token() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{ "email": "file@gmail.com", "client_id": "file-client", "client_secret": "file-secret" }"#,
        )
        .expect("write config");
        let client = load_oauth_client_at(
            &path,
            ConfigOverrides {
                client_id: Some("env-client".to_string()),
                ..ConfigOverrides::default()
            },
        )
        .expect("load oauth client");
        assert_eq!(client.email, "file@gmail.com");
        assert_eq!(client.client_id, "env-client");
        assert_eq!(client.client_secret, "file-secret");

        let missing = path.with_file_name("missing.json");
        let error = load_oauth_client_at(&missing, overrides(Some("a@gmail.com"), None))
            .expect_err("missing client id is rejected");
        assert!(matches!(error, ConfigError::NotConfigured(_)));
        assert!(error.to_string().contains(PERSONAL_MODE_URL));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }
}
