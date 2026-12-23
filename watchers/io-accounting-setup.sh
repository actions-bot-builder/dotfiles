#!/bin/bash
# Purpose: Enables systemd cgroup-v2 IO accounting so `watchers diskio` can read per-app
# io.stat. systemd only turns the io controller on for units with IO accounting, and
# DefaultIOAccounting defaults to no.
#
# Two halves, matching who owns the manager:
#   --system  root: install the drop-ins and switch system.slice/user@.service over.
#             Run with `sudo bash watchers/io-accounting-setup.sh --system`.
#   default   user: reload the user manager and switch the user slices over.
#             Run with `make -C watchers install-io-accounting`; it needs no sudo.
#
# Idempotent: the drop-ins are only rewritten when they differ, the managers are only
# reloaded after a change, and slices are only switched over while accounting is off.
set -e

# This repository is standalone; the script and its configuration live under it.
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DOTFILES_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
LOG_FILE="${LOG_GENERAL:-/dev/stdout}"

SYSTEM_CONF="/etc/systemd/system.conf.d/50-watchers-io-accounting.conf"
USER_CONF="/etc/systemd/user.conf.d/50-watchers-io-accounting.conf"
CONF_CONTENT=$'[Manager]\nDefaultIOAccounting=yes\n'

info() { echo "INFO: $*" | tee -a "$LOG_FILE"; }
warn() { echo "WARNING: $*" | tee -a "$LOG_FILE"; }
error() { echo "ERROR: $*" | tee -a "$LOG_FILE" >&2; }

if [ ! -f /sys/fs/cgroup/cgroup.controllers ]; then
		warn "cgroup v2 is not available; IO accounting setup skipped."
	exit 0
fi

if [ "${1:-}" == "--system" ]; then
	if [ "$(id -u)" -ne 0 ]; then
		error "--system must run as root (use: sudo bash watchers/io-accounting-setup.sh --system)."
		exit 1
	fi

	changed=0
	for dest in "$SYSTEM_CONF" "$USER_CONF"; do
		if [ -f "$dest" ] && cmp -s <(printf '%s' "$CONF_CONTENT") "$dest"; then
			continue
		fi
		install -d -m755 -o root -g root "$(dirname "$dest")"
		printf '%s' "$CONF_CONTENT" | install -m644 -o root -g root /dev/stdin "$dest"
		info "Installed $dest"
		changed=1
	done

	if [ "$changed" -eq 1 ]; then
		systemctl daemon-reload
	fi

	# DefaultIOAccounting reaches units loaded after the reload; the running slices are
	# switched over with a runtime property (kept in /run, gone at reboot, by which time
	# the drop-in covers them). user@.service needs io before the user manager can use it,
	# which is why the user-manager target handles only the user slices.
	target_uid="${SUDO_UID:-$(stat -c %u "$DOTFILES_ROOT")}"
	systemctl set-property --runtime system.slice IOAccounting=yes || true
	systemctl set-property --runtime "user@${target_uid}.service" IOAccounting=yes || true
	info "IO accounting enabled on the system slices."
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
	warn "IO accounting drop-ins are missing; run 'sudo bash watchers/io-accounting-setup.sh --system'."
	exit 0
fi

# The drop-ins are readable by the user manager, but it only picks them up on reload.
systemctl --user daemon-reload 2>/dev/null || true

if user_accounting_active; then
	info "IO accounting already active."
	exit 0
fi

info "Enabling IO accounting on the user slices..."
for slice in app.slice session.slice background.slice; do
	systemctl --user set-property --runtime "$slice" IOAccounting=yes 2>/dev/null || true
done

if user_accounting_active; then
	info "IO accounting enabled. Verify with: watchers diskio once"
else
	warn "Some slices still lack IO accounting; log out and back in (or reboot) to apply it everywhere."
fi
