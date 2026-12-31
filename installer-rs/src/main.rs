use commonui_installer::completions::bash_completion;
use commonui_installer::config::{
    CONFIG_DIRECTORY, DEFAULT_REPO, PRIVATE_REPO_VARIABLE, SYNC_REPO_VARIABLE,
    ZETTELKASTEN_DIRECTORY_VARIABLE, add_missing_env_assignments, clear_stored_sudo_password,
    config_path, load_config, load_config_fields, load_config_login_update_check,
    private_checkout_roots, save_config, save_login_update_check, store_sudo_password,
    stored_sudo_password, validate_sudo_password, xdg_config_home, xdg_data_home,
};
use commonui_installer::daemon::{DaemonOptions, fetch_updates_report_with_api_base, run_daemon};
use commonui_installer::desktop::{launch_app_main, sync_desktop_entries};
use commonui_installer::github::GitHubClient;
use commonui_installer::ipc::{IpcEndpoints, SingleInstance};
use commonui_installer::logging::{DEFAULT_LOG_HOURS, InstallerLog};
use commonui_installer::login_check::execute_login_update_check_with_api_base;
use commonui_installer::manifest::{
    env_requirement_names, installable_components, load_manifest, read_installed_state,
};
use commonui_installer::notify::{
    default_login_update_check_command, login_update_autostart_path, remove_login_update_autostart,
    write_login_update_autostart,
};
use commonui_installer::plasmoids::{inspect_plasmoids, setup_plasmoids};
use commonui_installer::self_update::{
    DEFAULT_ASSET_NAME, DEFAULT_GITHUB_API_ROOT, UpdateOutcome, check_for_self_update_with_api_root,
    current_version_banner, github_api_base_https_only, install_self_with_api_root,
    normalize_github_api_base, perform_self_update_with_api_root, resolve_self_binary_path,
};
use commonui_installer::systemd::reconcile_user_services;
use commonui_installer::themes::setup_themes;
use commonui_installer::{BUILD_VERSION, default_apps_root, expanduser, is_valid_repo};
use serde_json::Value;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::Duration;

fn print_help() {
    println!(
        "\
commonui-installer — headless Rust daemon and CLI for CommonUI app releases

Usage:
  commonui-installer install-self [--no-systemd] [--force]
  commonui-installer daemon [OPTIONS]
  commonui-installer sync <all|outdated|reinstall-all|<app>>
  commonui-installer updates [--json] [--refresh] [--standalone]
  commonui-installer update [--check-only] [--standalone] [--force]
  commonui-installer status
  commonui-installer refresh
  commonui-installer stop
  commonui-installer list-apps
  commonui-installer completion [bash]
  commonui-installer logs [--hours N | --all]
  commonui-installer check-updates
  commonui-installer reinstall-all
  commonui-installer save-paths [--private P] [--sync P] [--zettelkasten P]
  commonui-installer set-login-check <on|off>
  commonui-installer add-missing-env
  commonui-installer setup-plasmoids [--dry-run] [--repair]
  commonui-installer setup-themes [--dry-run] [--replace-foreign-links]
  commonui-installer sync-desktop
  commonui-installer sudo-password <set|status|clear>
  commonui-installer launch-app [OPTIONS] -- [ARGS...]
  commonui-installer --version

Global options:
  --repo OWNER/NAME         Override release repository (default: {DEFAULT_REPO})
  --data-home PATH          Override XDG_DATA_HOME (isolated mode)
  --install-dir PATH        Override binary install dir (default: ~/.local/bin)
  --apps-root PATH          Override app checkout/payload root
  --manifest PATH           Override release-components.json path
  --release-script PATH     Override scripts/app_release.py path
  --github-api-base URL     Override GitHub API base (http allowed only for loopback tests)
  --skip-release-check      Disable GitHub polling (daemon mode)"
    );
}

fn home_bin_dir() -> PathBuf {
    std::env::var_os("HOME").map(PathBuf::from).unwrap_or_else(|| PathBuf::from("/")).join(".local/bin")
}

fn send_daemon_command(data_home: &Path, repo: &str, isolated: bool, req: &str, arg: Option<&str>) -> i32 {
    let endpoints = IpcEndpoints::for_instance(data_home, repo, isolated);
    let Some(reply) = SingleInstance::send_request_endpoints(&endpoints, req, arg) else {
        eprintln!(
            "commonui-installer: daemon is not running. Start it with: systemctl --user enable --now commonui-installer.service"
        );
        return 1;
    };
    if let Ok(val) = serde_json::from_str::<Value>(&reply) {
        if val.get("ok").and_then(Value::as_bool) == Some(false) {
            eprintln!(
                "commonui-installer: {}",
                val.get("error").and_then(Value::as_str).unwrap_or("request rejected")
            );
            return 1;
        }
        println!("{reply}");
        return 0;
    }
    if !reply.is_empty() {
        println!("{reply}");
    }
    0
}

fn resolve_manifest_path(data_home: &Path, apps_root_opt: Option<&Path>, manifest_opt: Option<&Path>) -> Option<PathBuf> {
    if let Some(m) = manifest_opt {
        return Some(m.to_path_buf());
    }
    if let Some(root) = apps_root_opt {
        let p = root.join("release-components.json");
        if p.is_file() {
            return Some(p);
        }
    }
    let cached = data_home.join(CONFIG_DIRECTORY).join("release-components.json");
    if cached.is_file() {
        return Some(cached);
    }
    default_apps_root().ok().map(|r| r.join("release-components.json")).filter(|p| p.is_file())
}

fn require_opt_value(args: &[String], index: &mut usize, flag: &str) -> String {
    *index += 1;
    match args.get(*index) {
        Some(val) => val.clone(),
        None => {
            eprintln!("commonui-installer: missing value for {flag}");
            std::process::exit(2);
        }
    }
}

fn reject_unknown_flags(command_flags: &[String], allowed: &[&str], cmd: &str) {
    for flag in command_flags {
        if !allowed.contains(&flag.as_str()) {
            eprintln!("commonui-installer: unknown option '{flag}' for '{cmd}'");
            std::process::exit(2);
        }
    }
}

fn print_updates_report(report: &Value) {
    let cpu = report.get("cpu").and_then(Value::as_str).unwrap_or("unknown");
    let repo = report.get("repo").and_then(Value::as_str).unwrap_or("");
    println!("CPU target: {cpu} ({repo})");
    if let Some(self_upd) = report.get("self_update") {
        let cur = self_upd.get("current_version").and_then(Value::as_str).unwrap_or(BUILD_VERSION);
        if self_upd.get("update_available").and_then(Value::as_bool) == Some(true) {
            let avail = self_upd.get("available_version").and_then(Value::as_str).unwrap_or("");
            println!("Installer: {cur} -> {avail} available (run: commonui-installer update)");
        } else {
            println!("Installer: {cur} (up to date)");
        }
    }
    let updates = report.get("updates").and_then(Value::as_array).cloned().unwrap_or_default();
    let up_to_date_count = report.get("up_to_date_count").and_then(Value::as_u64).unwrap_or(0);
    if updates.is_empty() {
        println!("App updates: none ({up_to_date_count} installed app(s) up to date)");
    } else {
        println!("App updates available ({}):", updates.len());
        for item in &updates {
            let id = item.get("id").and_then(Value::as_str).unwrap_or("");
            let installed = item.get("installed").and_then(Value::as_str).unwrap_or("");
            let available = item.get("available").and_then(Value::as_str).unwrap_or("");
            let inst_cpu = item.get("installed_cpu").and_then(Value::as_str).unwrap_or(cpu);
            if inst_cpu != cpu {
                println!("  {id}: {installed} ({inst_cpu}) -> {available} ({cpu})");
            } else {
                println!("  {id}: {installed} -> {available}");
            }
        }
        println!("Up to date: {up_to_date_count} installed app(s)");
        println!("Apply updates: commonui-installer sync outdated");
    }
    if let Some(not_installed) = report.get("not_installed").and_then(Value::as_array)
        && !not_installed.is_empty()
    {
        let items: Vec<String> = not_installed
            .iter()
            .filter_map(|item| {
                Some(format!(
                    "{} ({})",
                    item.get("id")?.as_str()?,
                    item.get("available")?.as_str()?
                ))
            })
            .collect();
        println!("Not installed ({}): {}", items.len(), items.join(", "));
    }
    if let Some(dev_builds) = report.get("dev_builds").and_then(Value::as_array)
        && !dev_builds.is_empty()
    {
        let names: Vec<&str> = dev_builds.iter().filter_map(|d| d.get("id").and_then(Value::as_str)).collect();
        println!("Development builds (skipped): {}", names.join(", "));
    }
}

fn main() {
    let raw_args: Vec<String> = std::env::args().skip(1).collect();
    if raw_args.first().map(String::as_str) == Some("launch-app") {
        std::process::exit(launch_app_main(&raw_args[1..]));
    }
    let mut repo = std::env::var("COMMONUI_APPS_REPO").unwrap_or_else(|_| DEFAULT_REPO.to_owned());
    let mut data_home_override: Option<PathBuf> = None;
    let mut install_dir = home_bin_dir();
    let mut apps_root_opt: Option<PathBuf> = None;
    let mut manifest_opt: Option<PathBuf> = None;
    let mut release_script_opt: Option<PathBuf> = None;
    let mut github_api_base_override: Option<String> = None;
    let mut skip_release_check = false;
    let mut positional = Vec::new();
    let mut command_flags = Vec::new();

    let mut i = 0;
    while i < raw_args.len() {
        let arg = &raw_args[i];
        if matches!(arg.as_str(), "--version" | "-V") {
            println!("{}", current_version_banner());
            return;
        } else if matches!(arg.as_str(), "--help" | "-h") {
            print_help();
            return;
        } else if let Some(val) = arg.strip_prefix("--repo=") {
            repo = val.to_owned();
        } else if let Some(val) = arg.strip_prefix("--data-home=") {
            data_home_override = Some(expanduser(val));
        } else if let Some(val) = arg.strip_prefix("--install-dir=") {
            install_dir = expanduser(val);
        } else if let Some(val) = arg.strip_prefix("--apps-root=") {
            apps_root_opt = Some(expanduser(val));
        } else if let Some(val) = arg.strip_prefix("--manifest=") {
            manifest_opt = Some(expanduser(val));
        } else if let Some(val) = arg.strip_prefix("--release-script=") {
            release_script_opt = Some(expanduser(val));
        } else if let Some(val) = arg.strip_prefix("--github-api-base=") {
            github_api_base_override = Some(val.to_owned());
        } else {
            match arg.as_str() {
                "--repo" => repo = require_opt_value(&raw_args, &mut i, "--repo"),
                "--data-home" => data_home_override = Some(expanduser(&require_opt_value(&raw_args, &mut i, "--data-home"))),
                "--install-dir" => install_dir = expanduser(&require_opt_value(&raw_args, &mut i, "--install-dir")),
                "--apps-root" => apps_root_opt = Some(expanduser(&require_opt_value(&raw_args, &mut i, "--apps-root"))),
                "--manifest" => manifest_opt = Some(expanduser(&require_opt_value(&raw_args, &mut i, "--manifest"))),
                "--release-script" => release_script_opt = Some(expanduser(&require_opt_value(&raw_args, &mut i, "--release-script"))),
                "--github-api-base" => github_api_base_override = Some(require_opt_value(&raw_args, &mut i, "--github-api-base")),
                "--skip-release-check" => skip_release_check = true,
                other if other.starts_with("--") => {
                    if matches!(other, "--hours" | "--private" | "--sync" | "--zettelkasten") {
                        let val = require_opt_value(&raw_args, &mut i, other);
                        command_flags.push(other.to_owned());
                        command_flags.push(val);
                    } else {
                        command_flags.push(other.to_owned());
                    }
                }
                other => positional.push(other.to_owned()),
            }
        }
        i += 1;
    }
    if positional.first().map(String::as_str) == Some("version") {
        println!("{}", current_version_banner());
        return;
    }
    if positional.first().map(String::as_str) == Some("help") {
        print_help();
        return;
    }

    let isolated_data_home = data_home_override.is_some();
    let data_home = match data_home_override.or_else(|| xdg_data_home().ok()) {
        Some(p) if p.is_absolute() => p,
        _ => {
            eprintln!("commonui-installer: --data-home must be an absolute path");
            std::process::exit(1);
        }
    };
    if !install_dir.is_absolute() {
        eprintln!("commonui-installer: --install-dir must be an absolute path");
        std::process::exit(2);
    }
    let github_api_base = match github_api_base_override.as_deref() {
        Some(raw) => match normalize_github_api_base(raw) {
            Ok(base) => base,
            Err(err) => {
                eprintln!("commonui-installer: {err}");
                std::process::exit(2);
            }
        },
        None => DEFAULT_GITHUB_API_ROOT.to_owned(),
    };

    let cmd = positional
        .first()
        .map(String::as_str)
        .unwrap_or("daemon");

    let code = match cmd {
        "completion" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            match positional.get(1).map(String::as_str).unwrap_or("bash") {
            "bash" => {
                print!("{}", bash_completion());
                0
            }
            other => {
                eprintln!("commonui-installer: unsupported shell '{other}' (supported: bash)");
                2
            }
        }
        }
        "list-apps" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            let Some(mpath) = resolve_manifest_path(&data_home, apps_root_opt.as_deref(), manifest_opt.as_deref()) else {
                eprintln!("commonui-installer: could not locate release-components.json");
                std::process::exit(1);
            };
            match load_manifest(&mpath) {
                Ok(m) => {
                    for comp in installable_components(&m) {
                        if let Some(id) = comp.get("id").and_then(Value::as_str) {
                            println!("{id}");
                        }
                    }
                    0
                }
                Err(e) => {
                    eprintln!("commonui-installer: {e}");
                    1
                }
            }
        }
        "install-self" | "bootstrap" => {
            reject_unknown_flags(&command_flags, &["--no-systemd", "--force"], cmd);
            if !is_valid_repo(&repo) {
                eprintln!("commonui-installer: repository must use owner/name form");
                std::process::exit(2);
            }
            let no_systemd = command_flags.iter().any(|f| f == "--no-systemd");
            let force = command_flags.iter().any(|f| f == "--force");
            let cfg_home = if isolated_data_home {
                data_home.join("isolated-config-home")
            } else {
                xdg_config_home().unwrap_or_else(|_| data_home.join("config"))
            };
            let client = GitHubClient::new(
                Duration::from_secs(30),
                Some(&data_home),
                github_api_base_https_only(&github_api_base),
            );
            match install_self_with_api_root(
                &client,
                commonui_installer::self_update::InstallSelfRequest {
                    repo: &repo,
                    data_home: &data_home,
                    config_home: &cfg_home,
                    install_dir: &install_dir,
                    api_root: &github_api_base,
                    allow_any_link_host: false,
                    asset_name: DEFAULT_ASSET_NAME,
                    isolated_data_home,
                    run_systemd: !no_systemd,
                    force,
                },
            ) {
                Ok(msg) => { println!("{msg}"); 0 }
                Err(err) => { eprintln!("commonui-installer: {err}"); 1 }
            }
        }
        "daemon" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            if !is_valid_repo(&repo) {
                eprintln!("commonui-installer: repository must use owner/name form");
                std::process::exit(2);
            }
            let apps_root = match apps_root_opt.or_else(|| default_apps_root().ok()) {
                Some(p) => p,
                None => {
                    eprintln!("commonui-installer: could not locate release-components.json");
                    std::process::exit(2);
                }
            };
            run_daemon(DaemonOptions {
                apps_root,
                data_home,
                install_dir,
                repo,
                github_api_base: github_api_base.clone(),
                manifest_path: manifest_opt,
                release_script: release_script_opt,
                skip_release_check,
                isolated_data_home,
                restart_args: raw_args,
            })
        }
        "sync" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            match positional.get(1).map(String::as_str) {
            Some("all") => send_daemon_command(&data_home, &repo, isolated_data_home, "sync-all", None),
            Some("outdated" | "updates") => send_daemon_command(&data_home, &repo, isolated_data_home, "sync-outdated", None),
            Some("reinstall-all") => send_daemon_command(&data_home, &repo, isolated_data_home, "reinstall-all", None),
            Some(app) => send_daemon_command(&data_home, &repo, isolated_data_home, "sync-app", Some(app)),
            None => {
                eprintln!("Usage: commonui-installer sync <all|outdated|reinstall-all|<app>>");
                2
            }
        }
        }
        "check-updates" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            if !is_valid_repo(&repo) {
                eprintln!("commonui-installer: repository must use owner/name form");
                std::process::exit(2);
            }
            execute_login_update_check_with_api_base(&repo, &data_home, &github_api_base)
        }
        "install" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            match positional.get(1).cloned() {
                Some(app) => send_daemon_command(&data_home, &repo, isolated_data_home, "sync-app", Some(&app)),
                None => {
                    eprintln!("Usage: commonui-installer sync <app>");
                    2
                }
            }
        }
        "reinstall-all" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            send_daemon_command(&data_home, &repo, isolated_data_home, "reinstall-all", None)
        }
        "updates" | "available-updates" => {
            reject_unknown_flags(&command_flags, &["--json", "--refresh", "--standalone"], cmd);
            if !is_valid_repo(&repo) {
                eprintln!("commonui-installer: repository must use owner/name form");
                std::process::exit(2);
            }
            let json_output = command_flags.iter().any(|f| f == "--json");
            let refresh = command_flags.iter().any(|f| f == "--refresh");
            let standalone = command_flags.iter().any(|f| f == "--standalone");
            let daemon_reply = if standalone {
                None
            } else {
                let endpoints = IpcEndpoints::for_instance(&data_home, &repo, isolated_data_home);
                SingleInstance::send_request_endpoints(
                    &endpoints,
                    "updates",
                    refresh.then_some("refresh"),
                )
            };
            if let Some(reply) = daemon_reply {
                match serde_json::from_str::<Value>(&reply) {
                    Ok(val) if val.get("ok").and_then(Value::as_bool) == Some(false) => {
                        eprintln!(
                            "commonui-installer: {}",
                            val.get("error").and_then(Value::as_str).unwrap_or("request rejected")
                        );
                        1
                    }
                    Ok(val) => {
                        if json_output {
                            println!("{reply}");
                        } else {
                            print_updates_report(&val);
                        }
                        0
                    }
                    Err(_) => {
                        println!("{reply}");
                        0
                    }
                }
            } else {
                let client = GitHubClient::new(
                    Duration::from_secs(30),
                    Some(&data_home),
                    github_api_base_https_only(&github_api_base),
                );
                match fetch_updates_report_with_api_base(
                    &client,
                    &repo,
                    &data_home,
                    &install_dir,
                    &github_api_base,
                ) {
                    Ok(report) => {
                        if json_output {
                            println!("{report}");
                        } else {
                            print_updates_report(&report);
                        }
                        0
                    }
                    Err(e) => {
                        eprintln!("commonui-installer: {e}");
                        1
                    }
                }
            }
        }
        "status" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            send_daemon_command(&data_home, &repo, isolated_data_home, "status", None)
        }
        "refresh" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            send_daemon_command(&data_home, &repo, isolated_data_home, "refresh", None)
        }
        "stop" | "quit" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            send_daemon_command(&data_home, &repo, isolated_data_home, "stop", None)
        }
        "update" | "self-update" => {
            reject_unknown_flags(&command_flags, &["--check-only", "--force", "--standalone"], cmd);
            let check_only = command_flags.iter().any(|f| f == "--check-only");
            let force = command_flags.iter().any(|f| f == "--force");
            let standalone = command_flags.iter().any(|f| f == "--standalone");
            if !standalone {
                let arg = if check_only {
                    Some("check-only")
                } else if force {
                    Some("force")
                } else {
                    None
                };
                send_daemon_command(&data_home, &repo, isolated_data_home, "update", arg)
            } else {
                let client = GitHubClient::new(
                    Duration::from_secs(30),
                    Some(&data_home),
                    github_api_base_https_only(&github_api_base),
                );
                if check_only {
                    match check_for_self_update_with_api_root(
                        &client,
                        &repo,
                        &github_api_base,
                        false,
                        DEFAULT_ASSET_NAME,
                        BUILD_VERSION,
                        force,
                    ) {
                        Ok(Some(rel)) => { println!("Update available: {} ({})", rel.version_str, rel.tag_name); 0 }
                        Ok(None) => { println!("Up to date ({BUILD_VERSION})"); 0 }
                        Err(e) => { eprintln!("commonui-installer: {e}"); 1 }
                    }
                } else {
                    let exe = resolve_self_binary_path().unwrap_or_else(|e| { eprintln!("commonui-installer: {e}"); std::process::exit(1); });
                    match perform_self_update_with_api_root(
                        &client,
                        commonui_installer::self_update::SelfUpdateRequest {
                            repo: &repo,
                            data_home: &data_home,
                            target_exe: &exe,
                            asset_name: DEFAULT_ASSET_NAME,
                            current_version: BUILD_VERSION,
                            api_root: &github_api_base,
                            allow_any_link_host: false,
                            force,
                        },
                    ) {
                        Ok(UpdateOutcome::UpToDate) => { println!("Already up to date ({BUILD_VERSION})."); 0 }
                        Ok(UpdateOutcome::NotWritable(rel)) => { eprintln!("Update {} is available, but {} is not writable.", rel.version_str, exe.display()); 1 }
                        Ok(UpdateOutcome::Updated(rel)) => { println!("Updated {BUILD_VERSION} -> {}.", rel.version_str); 0 }
                        Err(e) => { eprintln!("commonui-installer: {e}"); 1 }
                    }
                }
            }
        }
        "setup-themes" => {
            reject_unknown_flags(&command_flags, &["--dry-run", "--replace-foreign-links"], cmd);
            let dry_run = command_flags.iter().any(|f| f == "--dry-run");
            let replace_foreign = command_flags.iter().any(|f| f == "--replace-foreign-links");
            let apps_root = apps_root_opt.or_else(|| default_apps_root().ok()).unwrap_or_else(|| {
                eprintln!("commonui-installer: could not locate release-components.json");
                std::process::exit(2);
            });
            let cfg_home = if isolated_data_home {
                data_home.join("isolated-config-home")
            } else {
                xdg_config_home().unwrap_or_else(|_| data_home.join("config"))
            };
            match setup_themes(&apps_root, &data_home, &cfg_home, dry_run, replace_foreign) {
                Ok(res) => { println!("{}", res.message); 0 }
                Err(e) => { eprintln!("commonui-installer: {e}"); 1 }
            }
        }
        "sync-desktop" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            let apps_root = match apps_root_opt.clone().or_else(|| default_apps_root().ok()) {
                Some(p) => p,
                None => {
                    eprintln!("commonui-installer: could not locate release-components.json");
                    std::process::exit(2);
                }
            };
            let Some(manifest_path) = resolve_manifest_path(&data_home, apps_root_opt.as_deref(), manifest_opt.as_deref()) else {
                eprintln!("commonui-installer: could not locate release-components.json");
                std::process::exit(2);
            };
            let manifest = load_manifest(&manifest_path).unwrap_or_else(|e| { eprintln!("commonui-installer: {e}"); std::process::exit(2); });
            let installed = read_installed_state(&commonui_installer::config::installed_state_path(&data_home)).unwrap_or_default();
            let exe = resolve_self_binary_path().unwrap_or_else(|_| PathBuf::from("commonui-installer"));
            match sync_desktop_entries(&manifest, &apps_root, &data_home, &install_dir, &installed, &exe) {
                Ok(out) => { println!("Updated {} desktop entries.", out.len()); 0 }
                Err(e) => { eprintln!("commonui-installer: {e}"); 1 }
            }
        }
        "setup-plasmoids" => {
            reject_unknown_flags(&command_flags, &["--dry-run", "--repair"], cmd);
            let dry_run = command_flags.iter().any(|f| f == "--dry-run");
            let repair = command_flags.iter().any(|f| f == "--repair");
            let apps_root = apps_root_opt.or_else(|| default_apps_root().ok()).unwrap_or_else(|| {
                eprintln!("commonui-installer: could not locate release-components.json");
                std::process::exit(2);
            });
            let cfg_home = if isolated_data_home { data_home.join("isolated-config-home") } else { xdg_config_home().unwrap_or_else(|_| data_home.join("config")) };
            let private_repo = load_config(&config_path(&data_home))
                .ok()
                .and_then(|m| m.get(PRIVATE_REPO_VARIABLE).cloned())
                .unwrap_or_default();
            let mut extra_roots = private_checkout_roots(&private_repo);
            if repair
                && let Ok(status) = inspect_plasmoids(&apps_root, &data_home, &cfg_home, &extra_roots, None)
            {
                for root in status.foreign_package_roots {
                    if !extra_roots.contains(&root) {
                        extra_roots.push(root);
                    }
                }
            }
            match setup_plasmoids(&apps_root, &data_home, &cfg_home, dry_run, &extra_roots, None) {
                Ok(res) => { println!("{}", res.message); 0 }
                Err(e) => { eprintln!("commonui-installer: {e}"); 1 }
            }
        }
        "save-paths" => {
            let existing = load_config_fields(&config_path(&data_home)).unwrap_or_default();
            let mut private_opt: Option<String> = None;
            let mut sync_opt: Option<String> = None;
            let mut zettel_opt: Option<String> = None;
            let mut j = 0;
            while j < command_flags.len() {
                let flag = &command_flags[j];
                if let Some(val) = flag.strip_prefix("--private=") {
                    private_opt = Some(val.to_owned());
                } else if let Some(val) = flag.strip_prefix("--sync=") {
                    sync_opt = Some(val.to_owned());
                } else if let Some(val) = flag.strip_prefix("--zettelkasten=") {
                    zettel_opt = Some(val.to_owned());
                } else {
                    match flag.as_str() {
                        "--private" => { j += 1; private_opt = command_flags.get(j).cloned(); }
                        "--sync" => { j += 1; sync_opt = command_flags.get(j).cloned(); }
                        "--zettelkasten" => { j += 1; zettel_opt = command_flags.get(j).cloned(); }
                        other => {
                            eprintln!("commonui-installer: unknown option '{other}'");
                            std::process::exit(2);
                        }
                    }
                }
                j += 1;
            }
            let private_repo = private_opt.unwrap_or_else(|| existing.get(PRIVATE_REPO_VARIABLE).cloned().unwrap_or_default());
            let sync_repo = sync_opt.unwrap_or_else(|| existing.get(SYNC_REPO_VARIABLE).cloned().unwrap_or_default());
            let zettel = zettel_opt.unwrap_or_else(|| existing.get(ZETTELKASTEN_DIRECTORY_VARIABLE).cloned().unwrap_or_default());
            if let Err(e) = save_config(&config_path(&data_home), &private_repo, &sync_repo, &zettel, None) {
                eprintln!("commonui-installer: {e}");
                std::process::exit(1);
            }
            if !isolated_data_home
                && let Ok(msg) = reconcile_user_services(
                    &xdg_config_home().unwrap_or_else(|_| data_home.join("config")),
                    &private_repo,
                    &sync_repo,
                    Some(&data_home.join("watchers/userscripts")),
                )
            {
                println!("{msg}");
            }
            println!("Paths saved.");
            0
        }
        "set-login-check" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            let enabled = match positional.get(1).map(String::as_str) {
                Some("on" | "true" | "enable") => true,
                Some("off" | "false" | "disable") => false,
                _ => {
                    eprintln!("Usage: commonui-installer set-login-check <on|off>");
                    std::process::exit(2);
                }
            };
            let cfg_file = config_path(&data_home);
            let prior = match load_config_login_update_check(&cfg_file) {
                Ok(v) => v,
                Err(e) => { eprintln!("commonui-installer: {e}"); std::process::exit(1); }
            };
            if let Err(e) = save_login_update_check(&cfg_file, enabled) {
                eprintln!("commonui-installer: {e}");
                std::process::exit(1);
            }
            let cfg_home = if isolated_data_home { data_home.join("isolated-config-home") } else { xdg_config_home().unwrap_or_else(|_| data_home.join("config")) };
            let autostart = login_update_autostart_path(&cfg_home);
            if enabled {
                let mut check_cmd = default_login_update_check_command();
                if repo != DEFAULT_REPO {
                    check_cmd.push("--repo".to_owned());
                    check_cmd.push(repo.clone());
                }
                if isolated_data_home {
                    check_cmd.push("--data-home".to_owned());
                    check_cmd.push(data_home.to_string_lossy().into_owned());
                }
                if github_api_base != DEFAULT_GITHUB_API_ROOT {
                    check_cmd.push("--github-api-base".to_owned());
                    check_cmd.push(github_api_base.clone());
                }
                if let Err(e) = write_login_update_autostart(&autostart, &check_cmd) {
                    let _ = save_login_update_check(&cfg_file, prior);
                    eprintln!("commonui-installer: {e}");
                    std::process::exit(1);
                }
                println!("Enabled login update checks.");
            } else {
                if autostart.exists() && !remove_login_update_autostart(&autostart) {
                    let _ = save_login_update_check(&cfg_file, prior);
                    eprintln!("commonui-installer: could not remove unmanaged autostart entry {}", autostart.display());
                    std::process::exit(1);
                }
                println!("Disabled login update checks.");
            }
            0
        }
        "add-missing-env" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            let cfg = load_config(&config_path(&data_home)).unwrap_or_else(|e| { eprintln!("commonui-installer: {e}"); std::process::exit(1); });
            let private_repo = cfg.get("DOTFILES_PRIVATE_REPO").map(String::as_str).unwrap_or("");
            if private_repo.is_empty() {
                eprintln!("commonui-installer: DOTFILES_PRIVATE_REPO is not configured");
                std::process::exit(1);
            }
            let Some(mpath) = resolve_manifest_path(&data_home, apps_root_opt.as_deref(), manifest_opt.as_deref()) else {
                eprintln!("commonui-installer: could not locate release-components.json");
                std::process::exit(1);
            };
            let manifest = load_manifest(&mpath).unwrap_or_else(|e| { eprintln!("commonui-installer: {e}"); std::process::exit(1); });
            let names = env_requirement_names(&manifest).unwrap_or_else(|e| { eprintln!("commonui-installer: {e}"); std::process::exit(1); });
            match add_missing_env_assignments(&PathBuf::from(private_repo).join(".env"), &names) {
                Ok(added) => { println!("Added {} blank .env entries.", added.len()); 0 }
                Err(e) => { eprintln!("commonui-installer: {e}"); 1 }
            }
        }
        "logs" => {
            let log = InstallerLog::with_echo(data_home.join(CONFIG_DIRECTORY).join("installer.log"), false);
            if command_flags.iter().any(|f| f == "--all") {
                reject_unknown_flags(&command_flags, &["--all"], cmd);
                print!("{}", log.read_all());
                0
            } else {
                let mut hours = DEFAULT_LOG_HOURS as i64;
                let mut j = 0;
                while j < command_flags.len() {
                    let flag = &command_flags[j];
                    let raw = if let Some(val) = flag.strip_prefix("--hours=") {
                        Some(val)
                    } else if flag == "--hours" {
                        j += 1;
                        command_flags.get(j).map(String::as_str)
                    } else {
                        eprintln!("commonui-installer: unknown option '{flag}'");
                        std::process::exit(2);
                    };
                    let Some(val) = raw else {
                        eprintln!("commonui-installer: missing value for --hours");
                        std::process::exit(2);
                    };
                    match val.parse::<i64>() {
                        Ok(parsed) if parsed >= 0 => hours = parsed,
                        _ => {
                            eprintln!("commonui-installer: --hours must be a non-negative integer");
                            std::process::exit(2);
                        }
                    }
                    j += 1;
                }
                match log.read_recent(hours, None) {
                    Ok(text) => { print!("{text}"); 0 }
                    Err(e) => { eprintln!("commonui-installer: {e}"); 1 }
                }
            }
        }
        "sudo-password" => {
            reject_unknown_flags(&command_flags, &[], cmd);
            match positional.get(1).map(String::as_str) {
            Some("status") => if stored_sudo_password().is_some() { println!("remembered"); 0 } else { println!("not set"); 1 },
            Some("clear") => if clear_stored_sudo_password() { println!("Cleared remembered sudo password."); 0 } else { eprintln!("commonui-installer: could not clear sudo password"); 1 },
            Some("set") => {
                let mut password = String::new();
                if std::io::stdin().read_to_string(&mut password).is_err() {
                    eprintln!("commonui-installer: failed reading password from stdin");
                    std::process::exit(1);
                }
                let trimmed = password.trim_end_matches(['\r', '\n']);
                let (ok, detail) = validate_sudo_password(trimmed);
                if !ok { eprintln!("commonui-installer: {detail}"); std::process::exit(1); }
                if store_sudo_password(trimmed) { println!("Stored sudo password in desktop wallet."); 0 } else { eprintln!("commonui-installer: desktop wallet unavailable (install libsecret)"); 1 }
            }
            _ => { eprintln!("Usage: commonui-installer sudo-password <set|status|clear>"); 2 }
        }
        },
        other => {
            eprintln!("commonui-installer: unknown command '{other}'");
            print_help();
            2
        }
    };
    std::process::exit(code);
}
