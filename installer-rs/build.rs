use std::env;
use std::fs;
use std::path::Path;
use std::process::Command;

fn is_semver(value: &str) -> bool {
    let mut parts = value.split('.');
    let Some(major) = parts.next() else { return false };
    let Some(minor) = parts.next() else { return false };
    let Some(patch) = parts.next() else { return false };
    if parts.next().is_some() {
        return false;
    }
    [major, minor, patch].iter().all(|part| {
        !part.is_empty()
            && part.bytes().all(|b| b.is_ascii_digit())
            && (part.len() == 1 || !part.starts_with('0'))
    })
}

fn is_full_revision(value: &str) -> bool {
    value.len() == 40 && value.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

fn main() {
    println!("cargo::rerun-if-changed=VERSION");
    println!("cargo::rerun-if-env-changed=COMMONUI_INSTALLER_VERSION");
    println!("cargo::rerun-if-env-changed=COMMONUI_INSTALLER_REVISION");

    let version = env::var("COMMONUI_INSTALLER_VERSION")
        .ok()
        .map(|s| s.trim().to_owned())
        .filter(|s| !s.is_empty())
        .or_else(|| {
            let path = Path::new("VERSION");
            fs::read_to_string(path).ok().map(|s| s.trim().to_owned())
        })
        .unwrap_or_else(|| env::var("CARGO_PKG_VERSION").unwrap_or_else(|_| "0.1.0".to_owned()));

    if !is_semver(&version) {
        panic!("invalid installer build version: {version}");
    }

    let revision = env::var("COMMONUI_INSTALLER_REVISION")
        .ok()
        .map(|s| s.trim().to_owned())
        .filter(|s| is_full_revision(s))
        .or_else(|| {
            let output = Command::new("git").args(["rev-parse", "HEAD"]).output().ok()?;
            if !output.status.success() {
                return None;
            }
            let rev = String::from_utf8(output.stdout).ok()?.trim().to_owned();
            is_full_revision(&rev).then_some(rev)
        })
        .unwrap_or_default();

    println!("cargo::rustc-env=INSTALLER_BUILD_VERSION={version}");
    println!("cargo::rustc-env=INSTALLER_BUILD_REVISION={revision}");
}
