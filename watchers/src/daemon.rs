//! Supervisor for the watcher loops.
//!
//! Each loop is event-driven on its own thread, so the process sleeps at 0% CPU between
//! events. Running them together is what saves memory: one binary, one process, one copy of the
//! shared dependencies.

use rust_common::devbuild;
use rust_common::versioncheck::{self, Build};
use std::thread::JoinHandle;

pub fn run_all(debug: bool) -> ! {
    // A malformed rules file must be loud instead of silently falling back, because it decides
    // which applications get muted. The focus rules are loaded the same way by the focus thread.
    if let Err(err) = crate::app::config::init() {
        eprintln!("watchers: {err}");
        std::process::exit(1);
    }

    // Opt-in `DEV=1` builds replace a single critical development toast;
    // production builds compile this to a no-op.
    devbuild::notify_dev_startup("watchers", devbuild::NOTIFY_ID_WATCHERS);

    // Startup only: clean main release builds check for published updates in
    // the background; development, dirty, and feature builds skip GitHub.
    versioncheck::start_startup("watchers", Build::stamped("watchers"));
    crate::trim_process_heap();

    let handles = [
        spawn("focus", || crate::focus::run_daemon()),
        spawn("app", || crate::app::daemon::run()),
        spawn("taskbar", || crate::taskbar::run_daemon()),
        spawn("hydration", || crate::hydration::run_daemon()),
        spawn("diskio", || crate::diskio::run_daemon()),
        spawn("gmail", move || crate::gmail::run_daemon(debug)),
        spawn("media", || crate::media::run_daemon()),
        spawn("chrome-cache", || crate::chrome_cache::run_daemon()),
        spawn("openlinkhub", || crate::openlinkhub::run_daemon()),
        spawn("logitech", || crate::logitech::run_daemon()),
        spawn("plasmoids", || crate::plasmoids::run_daemon()),
        spawn("userscripts", || {
            crate::userscripts::run();
        }),
    ];

    for handle in handles {
        if handle.join().is_err() {
            eprintln!("watchers: a watcher thread panicked");
        }
    }
    eprintln!("watchers: every watcher loop exited; stopping");
    std::process::exit(1);
}

fn spawn<F>(name: &str, run: F) -> JoinHandle<()>
where
    F: FnOnce() + Send + 'static,
{
    std::thread::Builder::new()
        .name(name.to_string())
        .spawn(run)
        .unwrap_or_else(|err| {
            eprintln!("watchers: could not start the {name} thread: {err}");
            std::process::exit(1);
        })
}
