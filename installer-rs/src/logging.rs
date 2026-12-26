use crate::{format_timestamp_local, local_tz_offset_secs, now_epoch_secs, parse_iso_timestamp, set_mode};
use std::fs::{self, OpenOptions};
use std::io::{self, Read, Write};
use std::os::unix::fs::OpenOptionsExt;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

pub const MAX_LOG_BYTES: u64 = 5 * 1024 * 1024;
pub const DEFAULT_LOG_HOURS: u64 = 12;

#[derive(Clone)]
pub struct InstallerLog {
    path: PathBuf,
    echo_stdout: bool,
    lock: Arc<Mutex<()>>,
}

impl InstallerLog {
    pub fn new(path: impl Into<PathBuf>) -> Self {
        Self::with_echo(path, true)
    }

    pub fn with_echo(path: impl Into<PathBuf>, echo_stdout: bool) -> Self {
        Self {
            path: path.into(),
            echo_stdout,
            lock: Arc::new(Mutex::new(())),
        }
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    pub fn write(&self, level: &str, message: &str) -> String {
        let timestamp = format_timestamp_local(now_epoch_secs());
        let level_upper = level.to_ascii_uppercase();
        let mut rendered = String::new();
        let mut any_line = false;
        for line in message.lines() {
            any_line = true;
            rendered.push_str(&format!("{timestamp} {level_upper:<7} {line}\n"));
        }
        if !any_line {
            rendered.push_str(&format!("{timestamp} {level_upper:<7} \n"));
        }

        let _guard = self.lock.lock().unwrap_or_else(|e| e.into_inner());
        let write_result = self.append_locked(rendered.as_bytes());
        if let Err(err) = write_result {
            rendered.push_str(&format!(
                "{timestamp} ERROR   Could not append installer log {}: {err}\n",
                self.path.display()
            ));
        }

        if self.echo_stdout {
            let mut stdout = io::stdout();
            let _ = stdout.write_all(rendered.as_bytes());
            let _ = stdout.flush();
        }
        rendered
    }

    fn open_regular_append(&self) -> io::Result<fs::File> {
        let file = OpenOptions::new()
            .write(true)
            .append(true)
            .create(true)
            .mode(0o600)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .open(&self.path)?;
        if !file.metadata()?.file_type().is_file() {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "installer log must be a regular file",
            ));
        }
        set_mode(&file, 0o600)?;
        Ok(file)
    }

    fn append_locked(&self, encoded: &[u8]) -> io::Result<()> {
        if let Some(parent) = self.path.parent() {
            fs::create_dir_all(parent)?;
        }
        let max_len = MAX_LOG_BYTES as usize;
        let slice = if encoded.len() > max_len {
            &encoded[encoded.len() - max_len..]
        } else {
            encoded
        };
        let mut file = self.open_regular_append()?;
        let size = file.metadata()?.len();
        if size.saturating_add(slice.len() as u64) > MAX_LOG_BYTES {
            drop(file);
            let meta = fs::symlink_metadata(&self.path)?;
            if !meta.file_type().is_file() {
                return Err(io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "installer log must be a regular file",
                ));
            }
            let file_name = self
                .path
                .file_name()
                .map(|n| format!("{}.1", n.to_string_lossy()))
                .unwrap_or_else(|| "installer.log.1".to_owned());
            let rotated = self.path.with_file_name(file_name);
            fs::rename(&self.path, rotated)?;
            file = self.open_regular_append()?;
        }
        file.write_all(slice)?;
        file.flush()?;
        Ok(())
    }

    pub fn read_all(&self) -> String {
        self.read_filtered(None, None)
    }

    pub fn read_recent(&self, max_age_hours: i64, now_epoch: Option<i64>) -> Result<String, String> {
        if max_age_hours < 0 {
            return Err("max_age_hours must be non-negative".to_owned());
        }
        Ok(self.read_filtered(Some(max_age_hours), now_epoch))
    }

    fn read_filtered(&self, max_age_hours: Option<i64>, now_epoch: Option<i64>) -> String {
        let mut file = match OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .open(&self.path)
        {
            Ok(f) => f,
            Err(err) if err.kind() == io::ErrorKind::NotFound => {
                return "No installer log has been written yet.\n".to_owned();
            }
            Err(err) if err.raw_os_error() == Some(libc::ELOOP) => {
                return format!(
                    "Refusing to read installer log symlink: {}\n",
                    self.path.display()
                );
            }
            Err(err) => {
                return format!(
                    "Could not read installer log {}: {err}\n",
                    self.path.display()
                );
            }
        };
        match file.metadata() {
            Ok(meta) if meta.file_type().is_file() => {}
            _ => {
                return format!(
                    "Refusing to read non-regular installer log: {}\n",
                    self.path.display()
                );
            }
        }
        let mut bytes = Vec::new();
        if let Err(err) = file.read_to_end(&mut bytes) {
            return format!(
                "Could not read installer log {}: {err}\n",
                self.path.display()
            );
        }
        let text = String::from_utf8_lossy(&bytes);
        let Some(hours) = max_age_hours else {
            return text.into_owned();
        };
        let reference = now_epoch.unwrap_or_else(now_epoch_secs);
        let fallback_offset = local_tz_offset_secs(reference);
        let cutoff = reference.saturating_sub(hours.saturating_mul(3600));
        let mut kept = String::new();
        let mut keep_continuation = false;
        for segment in text.split_inclusive('\n') {
            let line = segment.trim_end_matches('\n');
            if let Some(ts) = parse_log_timestamp(line, fallback_offset) {
                keep_continuation = ts >= cutoff;
            }
            if keep_continuation {
                kept.push_str(segment);
            }
        }
        kept
    }
}

fn parse_log_timestamp(line: &str, fallback_offset_secs: i64) -> Option<i64> {
    let token = line.split_whitespace().next()?;
    parse_iso_timestamp(token, fallback_offset_secs)
}
