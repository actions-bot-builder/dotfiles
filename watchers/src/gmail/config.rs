//! Multi-account Gmail IMAP IDLE watcher configuration loading and validation.
//!
//! The user-editable JSONC file lives at
//! `$XDG_CONFIG_HOME/watchers/gmail-watcher.json` (or
//! `~/.config/watchers/gmail-watcher.json`). It lists accounts under
//! `"accounts"` or uses the legacy single-account top-level fields. Every
//! account authenticates with a Gmail app password (`app_password`) and may set
//! `toast_notification: false` to keep caching mail without showing a toast.
//! Each account may set `web_url_prefix` to its Gmail inbox URL prefix to enable
//! direct links from the viewer.
//!
//! The account name is the email local part (everything before `@`, lowercased)
//! for `watchers mail view <account>`. `WATCHERS_GMAIL_CONFIG` selects another
//! config path; single-account `WATCHERS_GMAIL_EMAIL` and
//! `WATCHERS_GMAIL_APP_PASSWORD` override file values. Unknown keys and future
//! `data_revision` values stay readable.

use crate::data_revision::parse_jsonc;
use serde::Deserialize;
use std::collections::HashSet;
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

fn default_true() -> bool {
    true
}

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
    #[serde(default = "default_true")]
    pub toast_notification: bool,
    pub web_url_prefix: String,
    /// Derived from the email local part; never read from the config file.
    #[serde(skip)]
    pub account: String,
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
            toast_notification: true,
            web_url_prefix: String::new(),
            account: String::new(),
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ConfigOverrides {
    pub email: Option<String>,
    pub app_password: Option<String>,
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

#[derive(Clone, Debug, Default, Deserialize)]
#[serde(default)]
struct GmailConfigFile {
    accounts: Option<Vec<GmailConfig>>,
    #[serde(flatten)]
    defaults: GmailConfig,
}

pub fn config_path() -> PathBuf {
    if let Some(path) = env::var_os("WATCHERS_GMAIL_CONFIG") {
        if !path.is_empty() {
            return PathBuf::from(path);
        }
    }
    config_home().join("watchers").join("gmail-watcher.json")
}

/// Root cache directory for the Gmail watcher; each account gets a subdirectory
/// under `accounts/<account>/`.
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

/// Derive the CLI/cache account name from an email address: the lowercased
/// local part before `@` (for `pushkaflow@gmail.com`, `pushkaflow`). Only a
/// conservative path-safe alphabet is accepted.
pub fn derive_account_name(email: &str) -> Option<String> {
    let trimmed = email.trim();
    let (local, domain) = trimmed.rsplit_once('@')?;
    if domain.trim().is_empty() {
        return None;
    }
    let account = local.trim().to_ascii_lowercase();
    if account.is_empty()
        || account.len() > 64
        || account.starts_with('.')
        || account.ends_with('.')
        || account.contains("..")
    {
        return None;
    }
    if !account.bytes().all(|byte| {
        byte.is_ascii_lowercase()
            || byte.is_ascii_digit()
            || matches!(byte, b'.' | b'_' | b'-' | b'+')
    }) {
        return None;
    }
    Some(account)
}

fn env_overrides() -> ConfigOverrides {
    ConfigOverrides {
        email: env::var("WATCHERS_GMAIL_EMAIL").ok(),
        app_password: env::var("WATCHERS_GMAIL_APP_PASSWORD").ok(),
    }
}

pub fn load_configs() -> Result<Vec<GmailConfig>, ConfigError> {
    resolve_configs_at(&config_path(), env_overrides())
}

fn resolve_configs_at(
    path: &Path,
    overrides: ConfigOverrides,
) -> Result<Vec<GmailConfig>, ConfigError> {
    let file = read_config_file(path)?;
    let GmailConfigFile {
        accounts,
        mut defaults,
    } = file;
    match accounts {
        Some(accounts) => {
            if accounts.is_empty() {
                return Err(ConfigError::Invalid(format!(
                    "{}: Gmail \"accounts\" must contain at least one account",
                    path.display()
                )));
            }
            let single_account = accounts.len() == 1;
            let mut resolved = Vec::with_capacity(accounts.len());
            for (index, mut account) in accounts.into_iter().enumerate() {
                if single_account {
                    apply_override(&mut account.email, overrides.email.clone());
                    apply_override(&mut account.app_password, overrides.app_password.clone());
                }
                resolved.push(validate_account(path, Some(index), account)?);
            }
            let mut seen = HashSet::new();
            for config in &resolved {
                if !seen.insert(config.account.clone()) {
                    return Err(ConfigError::Invalid(format!(
                        "{}: duplicate Gmail account name '{}'; each account email must have a distinct local part",
                        path.display(),
                        config.account
                    )));
                }
            }
            Ok(resolved)
        }
        None => {
            apply_override(&mut defaults.email, overrides.email);
            apply_override(&mut defaults.app_password, overrides.app_password);
            Ok(vec![validate_account(path, None, defaults)?])
        }
    }
}

fn validate_account(
    path: &Path,
    index: Option<usize>,
    mut config: GmailConfig,
) -> Result<GmailConfig, ConfigError> {
    config.email = config.email.trim().to_string();
    config.app_password = config.app_password.trim().to_string();
    config.host = config.host.trim().to_string();
    config.mailbox = config.mailbox.trim().to_string();
    config.web_url_prefix = config.web_url_prefix.trim().to_string();

    if config.email.is_empty() {
        return Err(match index {
            Some(index) => ConfigError::NotConfigured(format!(
                "{}: account {} needs an email address",
                path.display(),
                index + 1
            )),
            None => ConfigError::NotConfigured(not_configured_message(path)),
        });
    }
    reject_unsafe("email", &config.email)?;
    let account = derive_account_name(&config.email).ok_or_else(|| {
        ConfigError::Invalid(format!(
            "{}: Gmail email {:?} must have a local part usable as the account name (letters, digits, . _ - +)",
            path.display(),
            config.email
        ))
    })?;
    config.account = account.clone();
    let label = match index {
        Some(index) => format!("Gmail account {} ({account})", index + 1),
        None => format!("Gmail account {account}"),
    };

    if config.app_password.is_empty() {
        return Err(match index {
            Some(_) => ConfigError::NotConfigured(format!(
                "{label}: app_password is required (enable 2-Step Verification and create a Gmail app password)"
            )),
            None => ConfigError::NotConfigured(not_configured_message(path)),
        });
    }
    reject_unsafe("app_password", &config.app_password)?;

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
    if !config.web_url_prefix.is_empty() && !valid_web_url_prefix(&config.web_url_prefix) {
        return Err(ConfigError::Invalid(format!(
            "{label}: web_url_prefix must look like https://mail.google.com/mail/u/0/#inbox/"
        )));
    }

    config.keep_mails = config.keep_mails.clamp(1, 500);
    config.max_body_bytes = config.max_body_bytes.clamp(1024, 1_048_576);
    // Gmail drops an IDLE connection after about 30 minutes; re-issue DONE
    // before that even if the file asks for a longer timeout.
    config.idle_timeout_secs = config.idle_timeout_secs.clamp(30, 1740);
    config.reconnect_delay_secs = config.reconnect_delay_secs.clamp(1, 3600);
    Ok(config)
}

pub(super) fn valid_web_url_prefix(prefix: &str) -> bool {
    prefix
        .strip_prefix("https://mail.google.com/mail/u/")
        .and_then(|rest| rest.strip_suffix("/#inbox/"))
        .is_some_and(|account| {
            !account.is_empty() && account.bytes().all(|byte| byte.is_ascii_digit())
        })
}

fn read_config_file(path: &Path) -> Result<GmailConfigFile, ConfigError> {
    match fs::read_to_string(path) {
        Ok(text) => {
            let value = parse_jsonc(&text)
                .map_err(|error| ConfigError::Invalid(format!("{}: {error}", path.display())))?;
            serde_json::from_value(value)
                .map_err(|error| ConfigError::Invalid(format!("{}: {error}", path.display())))
        }
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(GmailConfigFile::default()),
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
        "Gmail watcher is not configured in {}.\nAdd one or more accounts under \"accounts\": [ {{ \"email\": \"you@gmail.com\", \"app_password\": \"...\", \"web_url_prefix\": \"https://mail.google.com/mail/u/0/#inbox/\" }} ], or use a single legacy top-level account.\nApp passwords require 2-Step Verification and IMAP enabled on each Gmail account; set email and app_password, or WATCHERS_GMAIL_EMAIL / WATCHERS_GMAIL_APP_PASSWORD.",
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
        derive_account_name, resolve_configs_at, ConfigError, ConfigOverrides, GmailConfig,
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
        }
    }

    #[test]
    fn account_name_is_lowercased_local_part_before_at() {
        assert_eq!(
            derive_account_name("PushkaFlow@Gmail.com").as_deref(),
            Some("pushkaflow")
        );
        assert_eq!(
            derive_account_name("first.last+tag@gmail.com").as_deref(),
            Some("first.last+tag")
        );
        assert_eq!(
            derive_account_name("  dotted-name_1@gmail.com  ").as_deref(),
            Some("dotted-name_1")
        );
        assert!(derive_account_name("no-at-sign").is_none());
        assert!(derive_account_name("@gmail.com").is_none());
        assert!(derive_account_name(".hidden@gmail.com").is_none());
        assert!(derive_account_name("trailing.@gmail.com").is_none());
        assert!(derive_account_name("double..dot@gmail.com").is_none());
        assert!(derive_account_name("../escape@gmail.com").is_none());
        assert!(derive_account_name("a/b@gmail.com").is_none());
        assert!(derive_account_name("a b@gmail.com").is_none());
    }

    #[test]
    fn missing_file_uses_env_overrides_and_app_password_defaults() {
        let path = temp_path();
        let error =
            resolve_configs_at(&path, ConfigOverrides::default()).expect_err("not configured");
        assert!(matches!(error, ConfigError::NotConfigured(_)));
        let message = error.to_string();
        assert!(message.contains("WATCHERS_GMAIL_EMAIL"));
        assert!(message.contains("app_password"));
        assert!(message.contains("2-Step Verification"));

        let configs = resolve_configs_at(
            &path,
            overrides(Some(" User@Gmail.com "), Some(" app-password ")),
        )
        .expect("env credentials configure watcher");
        assert_eq!(
            configs,
            vec![GmailConfig {
                email: "User@Gmail.com".to_string(),
                app_password: "app-password".to_string(),
                account: "user".to_string(),
                ..GmailConfig::default()
            }]
        );
        assert!(configs[0].toast_notification);
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn multi_account_config_reads_flags_and_unknown_keys() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{
                // comments are supported
                "data_revision": 99,
                "future_setting": { "nested": true },
                "accounts": [
                    {
                        "email": "PushkaFlow@gmail.com",
                        "app_password": "pushka-password",
                        "toast_notification": true,
                        "web_url_prefix": "https://mail.google.com/mail/u/0/#inbox/",
                        "future_account_key": "keep",
                    },
                    {
                        "email": "quiet@gmail.com",
                        "app_password": "quiet-password",
                        "toast_notification": false,
                    },
                    {
                        "email": "work@gmail.com",
                        "app_password": "work-password",
                    },
                ],
            }"#,
        )
        .expect("write config");
        let configs = resolve_configs_at(
            &path,
            ConfigOverrides {
                email: Some("env@gmail.com".to_string()),
                app_password: Some("env-password".to_string()),
            },
        )
        .expect("load accounts");
        assert_eq!(configs.len(), 3);
        assert_eq!(configs[0].account, "pushkaflow");
        assert_eq!(configs[0].email, "PushkaFlow@gmail.com");
        assert_eq!(configs[0].app_password, "pushka-password");
        assert!(configs[0].toast_notification);
        assert_eq!(
            configs[0].web_url_prefix,
            "https://mail.google.com/mail/u/0/#inbox/"
        );
        assert_eq!(configs[1].account, "quiet");
        assert_eq!(configs[1].email, "quiet@gmail.com");
        assert_eq!(configs[1].app_password, "quiet-password");
        assert!(!configs[1].toast_notification);
        assert_eq!(configs[2].account, "work");
        assert_eq!(configs[2].app_password, "work-password");
        assert!(configs[2].toast_notification);
        // Multi-account overrides are ignored so one env pair cannot replace
        // every configured account.
        assert!(
            configs
                .iter()
                .all(|config| config.email != "env@gmail.com"
                    && config.app_password != "env-password")
        );
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn web_url_prefix_must_be_a_gmail_inbox_prefix() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{
                "email": "user@gmail.com",
                "app_password": "password",
                "web_url_prefix": "https://example.com/"
            }"#,
        )
        .expect("write config");

        let error = resolve_configs_at(&path, ConfigOverrides::default())
            .expect_err("non-Gmail URL prefix should be rejected");
        assert!(error.to_string().contains("web_url_prefix"));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn single_account_in_accounts_array_accepts_env_overrides() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{ "accounts": [
                { "email": "file@gmail.com", "app_password": "file-password", "toast_notification": false }
            ] }"#,
        )
        .expect("write config");
        let configs = resolve_configs_at(
            &path,
            overrides(Some("env@gmail.com"), Some("env-password")),
        )
        .expect("load single account");
        assert_eq!(configs.len(), 1);
        assert_eq!(configs[0].account, "env");
        assert_eq!(configs[0].email, "env@gmail.com");
        assert_eq!(configs[0].app_password, "env-password");
        assert!(!configs[0].toast_notification);
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn multi_account_rejects_duplicates_and_empty_account_list() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{ "accounts": [
                { "email": "same@gmail.com", "app_password": "one" },
                { "email": "Same@googlemail.com", "app_password": "two" }
            ] }"#,
        )
        .expect("write duplicates");
        let error = resolve_configs_at(&path, ConfigOverrides::default())
            .expect_err("duplicate account names");
        assert!(matches!(error, ConfigError::Invalid(_)));
        assert!(error.to_string().contains("duplicate"));
        assert!(error.to_string().contains("same"));

        fs::write(&path, r#"{ "accounts": [] }"#).expect("write empty");
        let error =
            resolve_configs_at(&path, ConfigOverrides::default()).expect_err("empty accounts");
        assert!(matches!(error, ConfigError::Invalid(_)));
        assert!(error.to_string().contains("at least one account"));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn jsonc_legacy_single_account_reads_known_fields_ignores_unknown_and_allows_env_override() {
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
        let configs = resolve_configs_at(
            &path,
            ConfigOverrides {
                app_password: Some("env-password".to_string()),
                ..ConfigOverrides::default()
            },
        )
        .expect("load future rev config");
        assert_eq!(configs.len(), 1);
        let config = &configs[0];
        assert_eq!(config.email, "file@gmail.com");
        assert_eq!(config.account, "file");
        assert_eq!(config.app_password, "env-password");
        assert!(config.toast_notification);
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
            resolve_configs_at(&path, overrides(Some("a@gmail.com"), Some("pw"))),
            Err(ConfigError::Invalid(_))
        ));

        fs::write(
            &path,
            r#"{ "email": "a@gmail.com\r\nA0001 LOGOUT", "app_password": "pw" }"#,
        )
        .expect("write injection config");
        let error = resolve_configs_at(&path, ConfigOverrides::default())
            .expect_err("reject controls in email");
        assert!(matches!(error, ConfigError::Invalid(_)));
        assert!(error.to_string().contains("control characters"));

        fs::write(
            &path,
            r#"{ "email": "a@gmail.com", "app_password": "pw\r\nA0001 LOGOUT" }"#,
        )
        .expect("write password injection config");
        let error = resolve_configs_at(&path, ConfigOverrides::default())
            .expect_err("reject controls in app_password");
        assert!(matches!(error, ConfigError::Invalid(_)));
        assert!(error.to_string().contains("app_password"));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn account_without_app_password_is_rejected_even_with_unknown_fields() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{
                "accounts": [
                    {
                        "email": "a@gmail.com",
                        "future_auth_mode": "ignored",
                        "future_credential": "ignored",
                    },
                    { "email": "b@gmail.com" }
                ]
            }"#,
        )
        .expect("write missing password config");
        let error = resolve_configs_at(&path, ConfigOverrides::default())
            .expect_err("app_password is required");
        assert!(matches!(error, ConfigError::NotConfigured(_)));
        let message = error.to_string();
        assert!(message.contains("account 1 (a)"));
        assert!(message.contains("app_password"));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn toast_notification_must_be_boolean_when_present() {
        let path = temp_path();
        fs::write(
            &path,
            r#"{ "accounts": [{ "email": "a@gmail.com", "app_password": "pw", "toast_notification": "no" }] }"#,
        )
        .expect("write config");
        let error = resolve_configs_at(&path, ConfigOverrides::default())
            .expect_err("string toast flag rejected");
        assert!(matches!(error, ConfigError::Invalid(_)));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn empty_account_fields_and_invalid_limits_are_rejected() {
        let path = temp_path();
        fs::write(&path, r#"{ "accounts": [{ "app_password": "pw" }] }"#)
            .expect("write missing email");
        let error =
            resolve_configs_at(&path, ConfigOverrides::default()).expect_err("missing email");
        assert!(matches!(error, ConfigError::NotConfigured(_)));
        assert!(error
            .to_string()
            .contains("account 1 needs an email address"));

        fs::write(
            &path,
            r#"{ "email": "a@gmail.com", "app_password": "pw", "port": 0 }"#,
        )
        .expect("write zero port");
        let error = resolve_configs_at(&path, ConfigOverrides::default()).expect_err("zero port");
        assert!(matches!(error, ConfigError::Invalid(_)));

        fs::write(
            &path,
            r#"{ "email": "a@gmail.com", "app_password": "pw", "mailbox": " " }"#,
        )
        .expect("write empty mailbox");
        let error =
            resolve_configs_at(&path, ConfigOverrides::default()).expect_err("empty mailbox");
        assert!(matches!(error, ConfigError::Invalid(_)));

        fs::write(
            &path,
            r#"{ "email": "not-an-email", "app_password": "pw" }"#,
        )
        .expect("write invalid email");
        let error = resolve_configs_at(&path, ConfigOverrides::default())
            .expect_err("invalid account name");
        assert!(matches!(error, ConfigError::Invalid(_)));
        let _ = fs::remove_dir_all(path.parent().unwrap());
    }
}
