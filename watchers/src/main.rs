//! The desktop watcher stack as a single binary.
//!
//! Focus, per-app audio, taskbar sync, hydration, diskio, browser media, OpenLinkHub
//! profile guarding, Logitech HID++ monitoring and userscript delivery run together in one
//! binary. `watchers daemon` runs all watchers as threads of a single process: one
//! address space, and the dependency code they have in common (zbus, inotify, serde)
//! is only mapped once.
//!
//! The subcommands keep individual entry points for CLI checks and bindings:
//!   watchers toggle, watchers vol+, watchers focus decide, watchers taskbar ...,
//!   watchers media-menu

mod app;
mod chrome_cache;
mod completions;
mod daemon;
mod data_revision;
mod dbus;
mod diskio;
mod focus;
mod gmail;
mod hydration;
mod logitech;
mod media;
mod music;
mod openlinkhub;
mod osd;
mod plasmoids;
mod sync_guard;
mod taskbar;
mod userscripts;
mod userscripts_update;

pub(crate) fn trim_process_heap() {
    rust_common::fs_util::trim_process_heap();
}

fn version_string() -> String {
    format!(
        "{} {}",
        env!("CARGO_PKG_NAME"),
        include_str!("../VERSION").trim()
    )
}

fn print_usage() {
    eprintln!(
        "Usage: watchers [-d|--debug] [command]

Global options:
  -d, --debug            print debug lines to stderr where supported

Commands:
  daemon                 run the desktop watchers and userscript server (systemd unit)
  focus [daemon]         window focus watcher: publish FocusNotifier state, switch Kanata layers
  focus notify <block>   process a single §-formatted FocusNotifier block
  focus decide [opts]    print the layer for a window without touching the session
                         --class <wclass> --pname <pname> --caption <wcaption>
                         --name <wname> --pid <pid>
  app [daemon]           focus-aware audio manager only
  taskbar [command]      sync pinned launchers across KDE Plasma task managers
                         subcommands: daemon|watch, once, status, doctor, self-test
  hydration [command]    hydration reminder tray icon
                         subcommands: daemon, status, trigger
  diskio [command]       SSD write-churn watcher: per-app cgroup IO totals to ~/.cache/disk-churn.json
                         subcommands: daemon, once
  mail [-d] [command]    Gmail IMAP IDLE notifier and Slint mail viewer
                         subcommands: daemon, view [account], accounts (alias: gmail)
                         viewer folders: Primary, Promotions, Social, Updates, Forums, Spam
  media [command]        browser media hub: Native Messaging bridge, daemon, CLI & pie menu
                         subcommands: daemon, bridge, menu, list, cmd, install-host
  music import-v1 <file> one-time import of a legacy Apps Script history into music-db batches
  media-menu | --media   open/toggle the cursor-anchored media controller popup (pie_menu media)
  chrome-cache [command] check /dev/shm/chrome_cache at the configured interval (subcommands: daemon, once; CHROME_CACHE_MIN_MB defaults to 100 MiB; CHROME_CACHE_INTERVAL_MINUTES defaults to 10)
  openlinkhub [command]  keep only defaultnightsoword active for the Nightsword RGB
                         subcommands: daemon, once
  logitech [command]     keep G502 X PLUS onboard profiles disabled, set RGB, and report battery
                         (daemon auto-installs its hidraw udev rule; subcommands: daemon, once, rgb)
  plasmoids             run the shared plasmoid data and action service
  userscripts            serve userscript bundles and Spotify music API on 127.0.0.1:8788
  completion [bash]      print the bash completion script
  toggle | vol+ | vol-   mute or change the volume of the focused window's streams
  -V, --version          print version information and exit"
    );
}

fn main() {
    let mut args: Vec<String> = std::env::args().skip(1).collect();
    let mut debug = false;
    while matches!(args.first().map(String::as_str), Some("-d" | "--debug")) {
        debug = true;
        args.remove(0);
    }

    // Chrome Native Messaging spawns the host directly without extra CLI flags,
    // passing `chrome-extension://<extension-id>/` as argv[1].
    if args
        .first()
        .is_some_and(|arg| arg.starts_with("chrome-extension://"))
    {
        let code = match sync_guard::require_gate_if_configured("watchers") {
            Ok(()) => media::run_bridge(),
            Err(code) => code,
        };
        std::process::exit(code);
    }

    let code = match args.first().map(String::as_str) {
        Some("daemon") => daemon::run_all(debug),
        Some("focus") => focus::run(&args[1..]),
        Some("app") => app::run(&args[1..]),
        Some("taskbar") => taskbar::run(&args[1..]),
        Some("hydration") => hydration::run(&args[1..]),
        Some("diskio") => diskio::run(&args[1..]),
        Some("mail" | "gmail") => {
            let mut mail_args = args[1..].to_vec();
            if debug {
                mail_args.insert(0, "-d".to_string());
            }
            gmail::run(&mail_args)
        }
        Some("media") => media::run(&args[1..]),
        Some("music") => music::run(&args[1..]),
        Some("chrome-cache") => chrome_cache::run(&args[1..]),
        Some("openlinkhub") => openlinkhub::run(&args[1..]),
        Some("logitech") => logitech::run(&args[1..]),
        Some("plasmoids") if args.len() == 1 => plasmoids::run_daemon(),
        Some("userscripts") if args.len() == 1 => userscripts::run(),
        Some("completion") => match args.get(1).map(String::as_str).unwrap_or("bash") {
            "bash" => {
                print!("{}", completions::bash_completion());
                0
            }
            other => {
                eprintln!("watchers: unsupported shell '{other}' (supported: bash)");
                2
            }
        },
        Some("media-menu" | "--media") => media::open_menu(),
        Some("toggle" | "vol+" | "vol-up" | "vol-" | "vol-down") => app::run(&args),
        None => {
            print_usage();
            2
        }
        Some("-V" | "--version" | "version") => {
            println!("{}", version_string());
            0
        }
        Some("-h" | "--help" | "help") => {
            print_usage();
            0
        }
        Some(other) => {
            eprintln!("watchers: unknown command '{other}'");
            print_usage();
            2
        }
    };
    std::process::exit(code);
}
