//! Turns the Makefile build stamp environment into compile-time constants.

use std::env;
use std::fs;
use std::path::PathBuf;

const VARIABLES: &[&str] = &[
    "COMMONUI_BUILD_INFO_VERSION",
    "COMMONUI_BUILD_INFO_COMMIT",
    "COMMONUI_BUILD_INFO_BRANCH",
    "COMMONUI_BUILD_INFO_CHANNEL",
];

fn rust_string(value: &str) -> String {
    let mut escaped = String::with_capacity(value.len() + 2);
    escaped.push('"');
    for character in value.chars() {
        match character {
            '\\' => escaped.push_str("\\\\"),
            '"' => escaped.push_str("\\\""),
            '\n' => escaped.push_str("\\n"),
            '\r' => escaped.push_str("\\r"),
            '\t' => escaped.push_str("\\t"),
            character if character.is_control() => {
                escaped.push_str(&format!("\\u{{{:x}}}", character as u32));
            }
            character => escaped.push(character),
        }
    }
    escaped.push('"');
    escaped
}

fn main() {
    for variable in VARIABLES {
        println!("cargo:rerun-if-env-changed={variable}");
    }

    let stamp = |name: &str| rust_string(&env::var(name).unwrap_or_default());
    let contents = format!(
        "const STAMPED_VERSION: &str = {};\n\
         const STAMPED_COMMIT: &str = {};\n\
         const STAMPED_BRANCH: &str = {};\n\
         const STAMPED_CHANNEL: &str = {};\n",
        stamp("COMMONUI_BUILD_INFO_VERSION"),
        stamp("COMMONUI_BUILD_INFO_COMMIT"),
        stamp("COMMONUI_BUILD_INFO_BRANCH"),
        stamp("COMMONUI_BUILD_INFO_CHANNEL"),
    );
    let output = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR is set by Cargo"));
    fs::write(output.join("build_stamp.rs"), contents).expect("write build stamp source");
}
