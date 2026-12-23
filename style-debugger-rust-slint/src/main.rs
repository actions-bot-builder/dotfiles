//! Slint counterpart of `style-debugger`.
//!
//! The window, its client-drawn chrome and all six gallery pages are `.slint`
//! files under `ui/`. Every colour, length and type step comes from the
//! generated `DesignTokens` global, the same DTCG source that produces the C++
//! header and the QML singleton.

mod kit_theme;
mod ui {
    include!(concat!(env!("OUT_DIR"), "/kit-app.rs"));
}

use rust_common::devbuild;
use rust_common::versioncheck::{self, Build};
use slint::ComponentHandle;
use ui::AppWindow;

fn main() -> Result<(), slint::PlatformError> {
    versioncheck::start_startup(
        "style-debugger-rust-slint",
        Build::stamped("style-debugger-rust-slint"),
    );
    let app = AppWindow::new()?;
    app.set_development_build(devbuild::is_dev_build());
    // The kit's services and the token-derived theme, before the window shows.
    slint_kit::install(&app);
    kit_theme::apply(&app);
    let weak = app.as_weak();

    // The chrome replaces the native titlebar (`no-frame`), so its three
    // controls are the window's only minimize/maximize/close path. The
    // max/restore glyph tracks the compositor's state after the request.
    app.on_minimize_window({
        let weak = weak.clone();
        move || {
            if let Some(app) = weak.upgrade() {
                app.window().set_minimized(true);
            }
        }
    });
    app.on_toggle_maximize_window({
        let weak = weak.clone();
        move || {
            if let Some(app) = weak.upgrade() {
                let window = app.window();
                let maximized = !window.is_maximized();
                window.set_maximized(maximized);
                app.set_window_maximized(maximized);
            }
        }
    });
    app.on_close_window({
        let weak = weak.clone();
        move || {
            if let Some(app) = weak.upgrade() {
                let _ = app.window().hide();
            }
        }
    });

    app.run()
}
