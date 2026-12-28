use std::process::Command;

#[test]
fn version_reports_the_release_version_file() {
    let output = Command::new(env!("CARGO_BIN_EXE_watchers"))
        .arg("--version")
        .output()
        .unwrap();
    assert!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );
    assert_eq!(
        String::from_utf8(output.stdout).unwrap().trim(),
        format!("watchers {}", include_str!("../VERSION").trim())
    );
}
