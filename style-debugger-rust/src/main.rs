//! A Rust/QML counterpart of `style-debugger`'s first tab.
//!
//! The gallery itself is QML (`src/qml/`); this crate starts Qt Quick through
//! `qtbridge` and exposes [`backend::Backend`] so the QML side can report status
//! the way the C++ tab's `statusMessage` signal does.

mod backend;

use backend::Backend;
use qtbridge::QApp;
use rust_common::versioncheck::{self, Build};
use std::env;
use std::path::{Path, PathBuf};
use url::Url;

const COMMON_UI_NATIVE_ENV: &str = "COMMON_UI_NATIVE_IMPORT_PATH";
const RUNTIME_DIR_ENV: &str = "STYLE_DEBUGGER_RUST_RUNTIME_DIR";

fn runtime_directory() -> Option<PathBuf> {
    let override_path = env::var_os(RUNTIME_DIR_ENV).map(PathBuf::from);
    let data_path = env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .or_else(|| env::var_os("HOME").map(|home| PathBuf::from(home).join(".local/share")))
        .map(|path| path.join("style-debugger-rust"));
    [override_path, data_path]
        .into_iter()
        .flatten()
        .find(|path| path.join("src/qml/Main.qml").is_file())
}

fn source_directory() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
}

fn local_file_url(path: &Path) -> String {
    Url::from_file_path(path)
        .expect("runtime QML path must be an absolute local path")
        .to_string()
}

fn main() {
    versioncheck::start_startup("style-debugger-rust", Build::stamped("style-debugger-rust"));
    let runtime_dir = runtime_directory();
    let source_dir = source_directory();
    let common_ui_path = runtime_dir
        .as_ref()
        .map(|path| path.join("CommonUi"))
        .unwrap_or_else(|| source_dir.join("../libs/common-qt-qml"));
    let main_qml = runtime_dir
        .as_ref()
        .map(|path| path.join("src/qml/Main.qml"))
        .unwrap_or_else(|| source_dir.join("src/qml/Main.qml"));

    let mut app = QApp::new();
    app.register::<Backend>()
        .add_import_path(&common_ui_path.to_string_lossy());
    if let Some(runtime_dir) = &runtime_dir {
        app.add_import_path(&runtime_dir.to_string_lossy());
    }
    if let Ok(native_import_path) = env::var(COMMON_UI_NATIVE_ENV) {
        app.add_import_path(&native_import_path);
    }
    if let Some(home) = env::var_os("HOME") {
        let installed_native_path = PathBuf::from(home).join(".local/lib/qt6/qml");
        if installed_native_path.is_dir() {
            app.add_import_path(&installed_native_path.to_string_lossy());
        }
    }
    app.load_qml_from_file(&local_file_url(&main_qml)).run();
}
