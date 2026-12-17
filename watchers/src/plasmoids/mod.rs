//! Data collectors and IPC shared by the monitoring plasmoids.

mod config;
mod devices;
mod diskusage;
mod export;
mod ipc;
mod monitor;
mod mytoolbox;
mod pss;
mod scheduler;
mod smart;

/// Runs the collectors as part of the existing watchers daemon.
pub fn run_daemon() -> ! {
    loop {
        if let Err(err) = daemon_once() {
            eprintln!("watchers plasmoids: {err}; restarting in 2s");
            std::thread::sleep(std::time::Duration::from_secs(2));
        }
    }
}

fn daemon_once() -> Result<(), String> {
    let publisher = export::Publisher::new()?;
    let config = config::MonitorConfig::load()?;
    let (actions, receiver) = ipc::action_channel();
    let connection = ipc::serve(actions.clone())?;

    publisher.publish(
        "status",
        export::Status::Initializing,
        None,
        serde_json::json!({"pid": std::process::id()}),
    )?;
    for (source, data) in [
        ("diskusage", serde_json::json!({"disks": [], "issues": []})),
        (
            "psssnapshot",
            serde_json::json!({"rows": [], "skipped": 0, "swap_total": 0, "swap_used": 0}),
        ),
        (
            "mytoolbox",
            serde_json::json!({
                "remotes": [], "remote_errors": [], "dotfiles_error": "", "blocked": [],
                "dotfiles_status": "", "dotfiles_last_sync": "", "dotfiles_paused": false,
                "links": [], "twitch_streams": [],
                "l4d2_enabled": false, "l4d2_last_check_ms": null, "l4d2_servers": [], "failed_services": []
            }),
        ),
        (
            "devices-alerts",
            serde_json::json!({"alerts": [], "batteries": []}),
        ),
        (
            "smart",
            serde_json::to_value(smart::SmartData::default()).unwrap_or_default(),
        ),
    ] {
        if let Err(error) = publisher.initialize(source, data) {
            eprintln!("watchers plasmoids: could not initialize {source} export: {error}");
        }
    }

    scheduler::spawn(publisher.clone(), config, receiver, actions, connection);

    loop {
        std::thread::park();
    }
}
