use crate::config::CONFIG_DIRECTORY;
use crate::logging::InstallerLog;
use crate::manifest::install_order;
use serde_json::Value;
use std::collections::{BTreeMap, HashSet};
use std::io::{BufRead, BufReader};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

#[derive(Debug, Clone)]
pub struct ReleaseBackend {
    pub python: String,
    pub release_script: PathBuf,
    pub manifest_path: PathBuf,
    pub repo: String,
    pub downloads_root: PathBuf,
    pub install_dir: PathBuf,
    pub data_home: PathBuf,
}

impl ReleaseBackend {
    pub fn command(&self, app_id: &str, cpu: &str, release_version: Option<&str>) -> Vec<String> {
        let mut cmd = vec![
            self.python.clone(),
            self.release_script.to_string_lossy().into_owned(),
            "--manifest".to_owned(),
            self.manifest_path.to_string_lossy().into_owned(),
            "--repo".to_owned(),
            self.repo.clone(),
            "--downloads-root".to_owned(),
            self.downloads_root.to_string_lossy().into_owned(),
            "install".to_owned(),
            "--app".to_owned(),
            app_id.to_owned(),
            "--cpu".to_owned(),
            cpu.to_owned(),
            "--install-dir".to_owned(),
            self.install_dir.to_string_lossy().into_owned(),
            "--data-dir".to_owned(),
            self.data_home.to_string_lossy().into_owned(),
        ];
        if let Some(ver) = release_version {
            cmd.push("--release-version".to_owned());
            cmd.push(ver.to_owned());
        }
        cmd
    }

    pub fn for_paths(
        release_script: PathBuf,
        manifest_path: PathBuf,
        repo: String,
        install_dir: PathBuf,
        data_home: PathBuf,
    ) -> Self {
        Self {
            python: crate::which("python3")
                .map(|p| p.to_string_lossy().into_owned())
                .unwrap_or_else(|| "python3".to_owned()),
            release_script,
            manifest_path,
            repo,
            downloads_root: data_home.join(CONFIG_DIRECTORY).join("downloads"),
            install_dir,
            data_home,
        }
    }
}

#[derive(Debug, Clone)]
pub struct QueueSummary {
    pub total: usize,
    pub succeeded: Vec<String>,
    pub failed: BTreeMap<String, String>,
}

pub fn deduplicate_install_queue(app_ids: &[String], manifest: &Value) -> Result<Vec<String>, String> {
    let mut selected = Vec::new();
    let mut seen = HashSet::new();
    for id in app_ids {
        if seen.insert(id.clone()) {
            selected.push(id.clone());
        }
    }
    let mut covered = HashSet::new();
    for id in &selected {
        let order = install_order(id, manifest)?;
        for dep in order.iter().take(order.len().saturating_sub(1)) {
            covered.insert(dep.clone());
        }
    }
    Ok(selected.into_iter().filter(|id| !covered.contains(id)).collect())
}

pub fn run_install_queue(
    backend: &ReleaseBackend,
    manifest: &Value,
    app_ids: &[String],
    cpu: &str,
    available_versions: &BTreeMap<String, BTreeMap<String, String>>,
    log: &InstallerLog,
) -> Result<QueueSummary, String> {
    let queue = deduplicate_install_queue(app_ids, manifest)?;
    let total = queue.len();
    let mut succeeded = Vec::new();
    let mut failed = BTreeMap::new();
    if queue.is_empty() {
        return Ok(QueueSummary {
            total: 0,
            succeeded,
            failed,
        });
    }
    log.write(
        "INFO",
        &format!("Starting install queue for CPU {cpu}: {}", queue.join(", ")),
    );
    for app_id in queue {
        let rel_ver = available_versions
            .get(&app_id)
            .and_then(|m| m.get(cpu))
            .map(String::as_str);
        let cmd = backend.command(&app_id, cpu, rel_ver);
        log.write("INFO", &format!("Starting command: {}", cmd.join(" ")));
        let mut child = match Command::new(&cmd[0])
            .args(&cmd[1..])
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()
        {
            Ok(c) => c,
            Err(err) => {
                let msg = format!("failed to start: {err}");
                log.write("ERROR", &format!("{app_id} install {msg}"));
                failed.insert(app_id, msg);
                continue;
            }
        };
        if let Some(stdout) = child.stdout.take() {
            let log_clone = log.clone();
            let app_clone = app_id.clone();
            let reader_thread = std::thread::spawn(move || {
                for line in BufReader::new(stdout).lines().map_while(Result::ok) {
                    log_clone.write("PROCESS", &format!("{app_clone} install stdout: {line}"));
                }
            });
            if let Some(stderr) = child.stderr.take() {
                for line in BufReader::new(stderr).lines().map_while(Result::ok) {
                    log.write("PROCESS", &format!("{app_id} install stderr: {line}"));
                }
            }
            let _ = reader_thread.join();
        }
        match child.wait() {
            Ok(status) if status.success() => {
                log.write("INFO", &format!("{app_id} install finished: exit_code=0"));
                succeeded.push(app_id);
            }
            Ok(status) => {
                let code = status.code().unwrap_or(1);
                log.write("ERROR", &format!("{app_id} install finished: exit_code={code}"));
                failed.insert(app_id, format!("exit {code}"));
            }
            Err(err) => {
                log.write("ERROR", &format!("{app_id} install wait failed: {err}"));
                failed.insert(app_id, err.to_string());
            }
        }
    }
    Ok(QueueSummary {
        total,
        succeeded,
        failed,
    })
}

pub fn format_queue_summary(summary: &QueueSummary) -> String {
    if !summary.failed.is_empty() {
        let failures = summary
            .failed
            .iter()
            .map(|(id, detail)| format!("{id} ({detail})"))
            .collect::<Vec<_>>()
            .join(", ");
        format!(
            "Installed {}/{}; failed: {failures}. See Logs.",
            summary.succeeded.len(),
            summary.total
        )
    } else if summary.total == 1 {
        format!("Installed {}.", summary.succeeded[0])
    } else {
        format!("Installed all {} apps.", summary.succeeded.len())
    }
}

pub fn check_target_script_exists(path: &Path) -> bool {
    path.is_file()
}
