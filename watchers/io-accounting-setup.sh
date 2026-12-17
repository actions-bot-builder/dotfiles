#!/bin/bash
# Purpose: Enables systemd cgroup-v2 IO accounting so `watchers diskio` can read per-app
# io.stat. systemd only turns the io controller on for units with IO accounting, and
# DefaultIOAccounting defaults to no.
#
# Two halves, matching who owns the manager:
#   --system  root: install the drop-ins and switch system.slice/user@.service over.
#             Run by install-scripts/system-setup.sh (arch-setup.sh).
#   default   user: reload the user manager and switch the user slices over.
#             Run by setup-symlinks.sh; it must never need sudo.
#
# Idempotent: the drop-ins are only rewritten when they differ, the managers are only
# reloaded after a change, and slices are only switched over while accounting is off.
set -e

# Runnable from anywhere, including after the apps/ directory is relocated.
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DOTFILES_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
cd "$DOTFILES_ROOT"
source "$DOTFILES_ROOT/libs/utils.sh"
LOG_FILE="${LOG_GENERAL:-/dev/stdout}"

CONF_SOURCE="$DOTFILES_ROOT/services/io-accounting.conf"
SYSTEM_CONF="/etc/systemd/system.conf.d/50-watchers-io-accounting.conf"
USER_CONF="/etc/systemd/user.conf.d/50-watchers-io-accounting.conf"

if [ ! -f /sys/fs/cgroup/cgroup.controllers ]; then
	echo "${WARN} cgroup v2 is not available; IO accounting setup skipped." | tee -a "$LOG_FILE"
	exit 0
fi

if [ ! -f "$CONF_SOURCE" ]; then
	echo "${ERROR} $CONF_SOURCE is missing." | tee -a "$LOG_FILE"
	exit 1
fi

if [ "${1:-}" == "--system" ]; then
	if [ "$(id -u)" -ne 0 ]; then
		echo "${ERROR} --system must run as root (install-scripts/system-setup.sh does this)." | tee -a "$LOG_FILE"
		exit 1
	fi

	changed=0
	for dest in "$SYSTEM_CONF" "$USER_CONF"; do
		if cmp -s "$CONF_SOURCE" "$dest"; then
			continue
		fi
		install -Dm644 -o root -g root "$CONF_SOURCE" "$dest"
		echo "${INFO} Installed $dest" | tee -a "$LOG_FILE"
		changed=1
	done

	if [ "$changed" -eq 1 ]; then
		systemctl daemon-reload
	fi

	# DefaultIOAccounting reaches units loaded after the reload; the running slices are
	# switched over with a runtime property (kept in /run, gone at reboot, by which time
	# the drop-in covers them). user@.service needs io before the user manager can use it,
	# which is why setup-symlinks.sh only handles the user slices.
	target_uid="$(stat -c %u "$DOTFILES_ROOT")"
	systemctl set-property --runtime system.slice IOAccounting=yes || true
	systemctl set-property --runtime "user@${target_uid}.service" IOAccounting=yes || true
	echo "${OK} IO accounting enabled on the system slices." | tee -a "$LOG_FILE"
	exit 0
fi

uid=$(id -u)
user_manager="/sys/fs/cgroup/user.slice/user-${uid}.slice/user@${uid}.service"

# The io controller is enabled per parent: a slice whose subtree_control lists "io" gives
# every unit below it an io.stat. A slice that does not exist yet has nothing to account;
# units created later inherit the drop-in default.
user_accounting_active() {
	local dir
	for dir in "$user_manager/app.slice" "$user_manager/session.slice" \
		"$user_manager/background.slice"; do
		[ -d "$dir" ] || continue
		grep -qw io "$dir/cgroup.subtree_control" 2>/dev/null || return 1
	done
	return 0
}

if [ ! -f "$SYSTEM_CONF" ] || [ ! -f "$USER_CONF" ]; then
	echo "${WARN} IO accounting drop-ins are missing; run 'sudo bash install-scripts/system-setup.sh'." |
		tee -a "$LOG_FILE"
	exit 0
fi

# The drop-ins are readable by the user manager, but it only picks them up on reload.
systemctl --user daemon-reload 2>/dev/null || true

if user_accounting_active; then
	echo "${OK} IO accounting already active." | tee -a "$LOG_FILE"
	exit 0
fi

echo "${INFO} Enabling IO accounting on the user slices..." | tee -a "$LOG_FILE"
for slice in app.slice session.slice background.slice; do
	systemctl --user set-property --runtime "$slice" IOAccounting=yes 2>/dev/null || true
done

if user_accounting_active; then
	echo "${OK} IO accounting enabled. Verify with: watchers diskio once" | tee -a "$LOG_FILE"
else
	echo "${WARN} Some slices still lack IO accounting; log out and back in (or reboot) to apply it everywhere." |
		tee -a "$LOG_FILE"
fi
