//! Parsing of the FocusNotifier payload plus the small amount of `/proc` inspection the daemon
//! needs.
//!
//! The decision rules themselves live in `config.rs`, because they are loaded from
//! `~/.config/watchers/focus-watcher.json` rather than compiled in.

/// State published by the FocusNotifier KWin script.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct FocusState {
    pub pid: Option<u32>,
    pub pname: String,
    pub wname: String,
    pub wclass: String,
    pub wcaption: String,
}

/// Parses the `§key: value` block that FocusNotifier sends over D-Bus.
///
/// Captions may contain `:`, so only the first separator is consumed. Unknown keys and
/// unparsable PIDs are ignored rather than failing the whole update.
pub fn parse_payload(payload: &str) -> FocusState {
    let mut state = FocusState::default();
    for raw_line in payload.lines() {
        let line = raw_line.trim();
        let Some(rest) = line.strip_prefix('§') else {
            continue;
        };
        let Some((key, value)) = rest.split_once(':') else {
            continue;
        };
        let value = value.trim();
        match key.trim() {
            "pid" => state.pid = value.parse().ok(),
            "pname" => state.pname = value.to_string(),
            "wname" => state.wname = value.to_string(),
            "wclass" => state.wclass = value.to_string(),
            "wcaption" => state.wcaption = value.to_string(),
            _ => {}
        }
    }
    state
}

/// Reads the process name the kernel reports for `pid` (same value `ps -o comm=` prints).
pub fn process_comm(pid: u32) -> Option<String> {
    let comm = std::fs::read_to_string(format!("/proc/{pid}/comm")).ok()?;
    let comm = comm.trim().to_string();
    (!comm.is_empty()).then_some(comm)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_the_focusnotifier_payload() {
        let payload = "
        §pid: 4242
        §wname: steam
        §wclass: steam_app_393380
        §wcaption: SQUAD v1.0
        §end
    ";
        let parsed = parse_payload(payload);
        assert_eq!(parsed.pid, Some(4242));
        assert_eq!(parsed.wname, "steam");
        assert_eq!(parsed.wclass, "steam_app_393380");
        assert_eq!(parsed.wcaption, "SQUAD v1.0");
    }

    #[test]
    fn keeps_colons_and_ignores_malformed_lines() {
        let payload = "§pid: 7\n§wcaption: Bomb: defused\nnot a field\n§end\n";
        let parsed = parse_payload(payload);
        assert_eq!(parsed.pid, Some(7));
        assert_eq!(parsed.wcaption, "Bomb: defused");
    }

    #[test]
    fn unknown_pid_does_not_break_parsing() {
        let parsed = parse_payload("§pid: unknown\n§wclass: rofi\n");
        assert_eq!(parsed.pid, None);
        assert_eq!(parsed.wclass, "rofi");
    }

    #[test]
    fn reads_own_process_name() {
        let pid = std::process::id();
        assert!(process_comm(pid).is_some());
    }
}
