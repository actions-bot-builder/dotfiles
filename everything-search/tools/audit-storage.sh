#!/usr/bin/env bash
set -euo pipefail

status=0

pass() {
	printf 'PASS  %s\n' "$*"
}

warn() {
	printf 'WARN  %s\n' "$*"
	status=1
}

info() {
	printf 'INFO  %s\n' "$*"
}

config_dir="${XDG_CONFIG_HOME:-$HOME/.config}/everything-search"
db_path=""

if [[ -d "$config_dir" ]]; then
	if command -v python3 >/dev/null 2>&1; then
		db_path="$(
			python3 - "$config_dir" <<'PY'
import glob
import json
import os
import sys

config_dir = sys.argv[1]
candidates = sorted(glob.glob(os.path.join(config_dir, "*_config.json")))
candidates.append(os.path.join(config_dir, "config.json"))
value = ""
for path in candidates:
    try:
        with open(path, encoding="utf-8") as handle:
            item = json.load(handle).get("hdd_index_path", "")
        if isinstance(item, str) and item:
            value = item
            break
    except (OSError, ValueError, json.JSONDecodeError):
        continue
print(value)
PY
		)"
	fi
else
	info "No Everything Search configuration at $config_dir; HDD indexing may not be configured."
fi

printf '\nStorage inventory\n'
lsblk -o NAME,TYPE,TRAN,ROTA,SCHED,SIZE,FSTYPE,MOUNTPOINTS

printf '\nMounted filesystems\n'
while read -r target source fstype options; do
	case "$fstype" in
	ext4 | btrfs | xfs | f2fs)
		if [[ ",$options," == *,noatime,* ]] || [[ ",$options," == *,relatime,* ]]; then
			pass "$target ($fstype) has bounded access-time updates"
		else
			warn "$target ($fstype) lacks relatime/noatime; measure before changing mount options"
		fi
		;;
	esac
done < <(findmnt -rno TARGET,SOURCE,FSTYPE,OPTIONS)

printf '\nBlock-device checks\n'
while read -r name type rota sched mountpoints; do
	[[ "$type" == "disk" || "$type" == "nvme" ]] || continue

	device="/sys/block/$name"
	[[ -d "$device" ]] || continue
	[[ "$name" == zram* ]] && continue
	[[ -r "$device/size" ]] && [[ "$(<"$device/size")" == "0" ]] && continue

	active_sched="$sched"
	if [[ -r "$device/queue/scheduler" ]]; then
		active_sched="$(<"$device/queue/scheduler")"
	fi

	case "$rota" in
	1)
		if [[ "$active_sched" == *"[bfq]"* ]] || [[ "$active_sched" == "bfq" ]]; then
			pass "$name is rotational and uses bfq"
		else
			warn "$name is rotational; scheduler is '$active_sched'. Benchmark before changing it"
		fi
		;;
	0)
		if [[ "$active_sched" == *"[none]"* ]] ||
			[[ "$active_sched" == *"[mq-deadline]"* ]] ||
			[[ "$active_sched" == *"[kyber]"* ]] ||
			[[ "$active_sched" == "none" ]] ||
			[[ "$active_sched" == "mq-deadline" ]] ||
			[[ "$active_sched" == "kyber" ]]; then
			pass "$name is non-rotational and uses '$active_sched'"
		else
			warn "$name is non-rotational; scheduler is '$active_sched'. Benchmark before changing it"
		fi
		;;
	*)
		info "$name rotational status is unavailable"
		;;
	esac

	if [[ -r "$device/queue/read_ahead_kb" ]]; then
		info "$name read_ahead_kb=$(<"$device/queue/read_ahead_kb")"
	fi

	if [[ -r "$device/queue/nr_requests" ]]; then
		info "$name nr_requests=$(<"$device/queue/nr_requests")"
	fi

	if [[ "$rota" == "0" ]] && command -v fstrim >/dev/null 2>&1; then
		pass "$name is SSD/NVMe; verify fstrim.timer separately for mounted filesystems"
	fi
done < <(lsblk -dn -o NAME,TYPE,ROTA,SCHED,MOUNTPOINTS)

printf '\nService checks\n'
if systemctl --user is-enabled everything-search-hdd-indexer.timer >/dev/null 2>&1; then
	pass "everything-search HDD index timer is enabled"
else
	warn "everything-search HDD index timer is not enabled"
fi

if systemctl is-enabled fstrim.timer >/dev/null 2>&1; then
	pass "fstrim.timer is enabled"
else
	warn "fstrim.timer is not enabled; enable it for mounted SSD/NVMe filesystems if discard is supported"
fi

printf '\nIndex database checks\n'
if [[ -z "$db_path" ]]; then
	warn "hdd_index_path is unset; HDD roots will not use the SQLite metadata index"
elif [[ ! -d "$db_path" ]]; then
	warn "Configured hdd_index_path does not exist: $db_path"
else
	db_mount="$(findmnt -no TARGET -T "$db_path")"
	db_source="$(findmnt -no SOURCE -T "$db_path")"
	info "HDD index database directory: $db_path ($db_source mounted at $db_mount)"

	if [[ -e "$db_path/hdd_index.db" ]]; then
		pass "HDD index database exists"

		if command -v sqlite3 >/dev/null 2>&1; then
			integrity="$(sqlite3 "$db_path/hdd_index.db" 'PRAGMA integrity_check;' 2>/dev/null || true)"

			if [[ "$integrity" == "ok" ]]; then
				pass "SQLite integrity_check is ok"
			else
				warn "SQLite integrity_check failed: $integrity"
			fi
		else
			info "Install sqlite to run SQLite integrity checks"
		fi
	else
		warn "HDD index database is absent: $db_path/hdd_index.db"
	fi
fi

printf '\nAudit result\n'
if ((status)); then
	printf 'Completed with warnings. Capture a baseline before applying one storage-related change, then repeat the same workload.\n'
else
	printf 'Completed without warnings.\n'
fi
