use std::env;
use std::fs;
use std::os::unix::fs::symlink;
use std::path::PathBuf;
use std::process::Command;
use std::sync::atomic::{AtomicU64, Ordering};

static NEXT_ID: AtomicU64 = AtomicU64::new(0);

struct TempDir(PathBuf);

impl TempDir {
    fn new(name: &str) -> Self {
        let path = env::temp_dir().join(format!(
            "watchers-completion-{name}-{}-{}",
            std::process::id(),
            NEXT_ID.fetch_add(1, Ordering::Relaxed)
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

fn write_synthetic_config(dir: &TempDir) -> PathBuf {
    let path = dir.0.join("gmail-watcher.json");
    fs::write(
        &path,
        r#"{
            "accounts": [
                { "email": "alice@example.com", "app_password": "synthetic-app-password" },
                { "email": "bob@example.com", "app_password": "synthetic-app-password" }
            ]
        }"#,
    )
    .unwrap();
    path
}

#[test]
fn mail_accounts_prints_only_configured_account_names() {
    let tmp = TempDir::new("accounts");
    let config = write_synthetic_config(&tmp);
    let output = Command::new(env!("CARGO_BIN_EXE_watchers"))
        .args(["mail", "accounts"])
        .env("WATCHERS_GMAIL_CONFIG", &config)
        .output()
        .unwrap();
    assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
    let stdout = String::from_utf8(output.stdout).unwrap();
    assert_eq!(stdout.lines().collect::<Vec<_>>(), ["alice", "bob"]);
    assert!(!stdout.contains("example.com"));
    assert!(!stdout.contains("password"));
}

#[test]
fn bash_completion_parses_and_completes_commands_and_gmail_accounts() {
    let tmp = TempDir::new("bash");
    let config = write_synthetic_config(&tmp);
    let exe = env!("CARGO_BIN_EXE_watchers");

    let completion = Command::new(exe).args(["completion", "bash"]).output().unwrap();
    assert!(
        completion.status.success(),
        "{}",
        String::from_utf8_lossy(&completion.stderr)
    );
    let script = String::from_utf8(completion.stdout).unwrap();
    assert!(script.contains("_watchers_complete"));
    assert!(script.contains("mail accounts"));

    let script_path = tmp.0.join("watchers.bash");
    fs::write(&script_path, &script).unwrap();
    let syntax = Command::new("bash")
        .args(["-n", &script_path.to_string_lossy()])
        .output()
        .unwrap();
    assert!(
        syntax.status.success(),
        "{}",
        String::from_utf8_lossy(&syntax.stderr)
    );

    let bin = tmp.0.join("bin");
    fs::create_dir_all(&bin).unwrap();
    symlink(exe, bin.join("watchers")).unwrap();
    let path_env = format!(
        "{}:{}",
        bin.display(),
        env::var("PATH").unwrap_or_default()
    );
    let run_probe = |words: &[&str]| -> Vec<String> {
        let cword = words.len() - 1;
        let words = words
            .iter()
            .map(|word| format!("'{}'", word.replace('\'', "'\\''")))
            .collect::<Vec<_>>()
            .join(" ");
        let probe = Command::new("bash")
            .args([
                "--noprofile",
                "--norc",
                "-c",
                &format!(
                    "source \"$1\"; COMP_WORDS=({words}); COMP_CWORD={cword}; _watchers_complete; printf '%s\\n' \"${{COMPREPLY[@]}}\""
                ),
                "bash",
                &script_path.to_string_lossy(),
            ])
            .env("PATH", &path_env)
            .env("WATCHERS_GMAIL_CONFIG", &config)
            .output()
            .unwrap();
        assert!(
            probe.status.success(),
            "{}",
            String::from_utf8_lossy(&probe.stderr)
        );
        String::from_utf8(probe.stdout)
            .unwrap()
            .lines()
            .filter(|line| !line.is_empty())
            .map(str::to_string)
            .collect()
    };

    assert_eq!(run_probe(&["watchers", "completion", ""]), ["bash"]);
    assert_eq!(run_probe(&["watchers", "mail", ""]), ["daemon", "view", "accounts", "help"]);
    assert_eq!(run_probe(&["watchers", "mail", "view", ""]), ["alice", "bob"]);
    assert_eq!(run_probe(&["watchers", "mail", "view", "al"]), ["alice"]);
    assert_eq!(run_probe(&["watchers", "gmail", "view", "bo"]), ["bob"]);
}
