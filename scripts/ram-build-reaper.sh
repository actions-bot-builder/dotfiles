#!/usr/bin/env bash
# Reap inactive RAM build trees and compiler caches when memory or their tmpfs
# is short, and report broken or nearly full /tmp and /dev/shm mounts.
#
# Run by ram-build-reaper.timer every 2 seconds. Idle reaping is disabled by
# default: a build tree persists for the whole session unless the system runs
# short on free memory. That matters for developers who build many times a day
# -- every reaped tree means the next build recompiles from cold and churns
# ccache (see the ccache note in make/ram-build.mk). tmpfs is wiped on reboot
# anyway, so a stale tree cannot survive into the next session.
#
# By default, low free memory (MIN_AVAILABLE_MIB) or low free space on /tmp
# (MIN_TMP_FREE_MIB) is the reclaim trigger. Even then a tree is only deleted
# when it is demonstrably not in use:
#
#   * no file in the tree was modified within ACTIVE_GRACE_SECONDS, AND
#   * no process has its cwd at or under the tree, AND
#   * no process has an open file inside the tree.
#
# The mtime check alone is not enough: a slow link step, a network fetch during
# a configure, or a compiler stuck in a long template expansion can leave the
# newest mtime more than a minute old while the build is still in flight. A cwd
# check covers `cd $tree && make`-style builds; `lsof +D` (or a /proc fd scan
# when lsof is missing) covers compilers that write output files without living
# in the tree.
#
# Env overrides:
#   RAM_BUILD_ROOT        in-memory root holding the trees. Default: the same
#                         tree make/ram-build.mk builds into,
#                         /tmp/ram-build/$(id -un)-dotfiles. Keep the two
#                         resolutions in step, or the reaper watches a directory
#                         nothing ever writes to. Set to a non-empty absolute
#                         path other than "/", or the script refuses.
#   RAM_CACHE_ROOT        compiler cache root (default /tmp/ram-cache/<user>-dotfiles)
#   MIN_AVAILABLE_MIB     low-memory threshold (default 4096)
#   RECOVERY_AVAILABLE_MIB stop reclaiming at this threshold (default 6144,
#                         or MIN_AVAILABLE_MIB if that is higher)
#   MIN_TMP_FREE_MIB      start reclaiming below this much free /tmp space
#                         (default 4096)
#   RECOVERY_TMP_FREE_MIB stop reclaiming at this much free /tmp space
#                         (default 6144, or MIN_TMP_FREE_MIB if higher)
#   MIN_SHM_FREE_MIB      critical alert threshold for /dev/shm (default 1024)
#   TMPFS_TMP_PATH        /tmp mount path (default /tmp; test/override only)
#   TMPFS_SHM_PATH        /dev/shm mount path (default /dev/shm)
#   ACTIVE_GRACE_SECONDS  window that counts as "just written" (default 60)
#   ALERT_COOLDOWN_SECONDS repeat critical alerts after this interval
#                         (default 1800 seconds)
#   IDLE_MINUTES          opt-in legacy knob: also reap trees idle for N
#                         minutes regardless of memory. Unset by default;
#                         setting it restores the old "reap idle trees
#                         proactively" behaviour. 0 is treated as unset.
#   DRY_RUN=1             log what would be deleted, delete nothing
#
# Typical systemd override (`systemctl --user edit ram-build-reaper.service`):
#
#   [Service]
#   Environment=MIN_AVAILABLE_MIB=3072
#   Environment=ACTIVE_GRACE_SECONDS=60
#
# Do NOT set IDLE_MINUTES in the override unless you specifically want the
# reaper to delete idle trees (this removes the whole point of keeping the
# tree warm between build sessions).
set -euo pipefail

export LC_ALL=C

# `+set` (not `:-`): an explicitly empty RAM_BUILD_ROOT is a misconfiguration
# and must reach the safety check below instead of silently defaulting. Only an
# unset variable takes the default path, which is the one make/ram-build.mk
# resolves.
if [[ -z "${RAM_BUILD_ROOT+set}" ]]; then
	RAM_BUILD_ROOT="/tmp/ram-build/$(id -un)-dotfiles"
fi
RAM_CACHE_ROOT="${RAM_CACHE_ROOT-/tmp/ram-cache/$(id -un)-dotfiles}"
MIN_AVAILABLE_MIB="${MIN_AVAILABLE_MIB:-4096}"
RECOVERY_AVAILABLE_MIB="${RECOVERY_AVAILABLE_MIB:-6144}"
TMPFS_TMP_PATH="${TMPFS_TMP_PATH:-/tmp}"
TMPFS_SHM_PATH="${TMPFS_SHM_PATH:-/dev/shm}"
MIN_TMP_FREE_MIB="${MIN_TMP_FREE_MIB:-4096}"
RECOVERY_TMP_FREE_MIB="${RECOVERY_TMP_FREE_MIB:-6144}"
MIN_SHM_FREE_MIB="${MIN_SHM_FREE_MIB:-1024}"
ACTIVE_GRACE_SECONDS="${ACTIVE_GRACE_SECONDS:-60}"
ALERT_COOLDOWN_SECONDS="${ALERT_COOLDOWN_SECONDS:-1800}"
DRY_RUN="${DRY_RUN:-0}"

# Opt-in legacy knob: unset = never reap on idle alone.
IDLE_MINUTES="${IDLE_MINUTES:-}"

log() { printf 'ram-build-reaper: %s\n' "$*"; }

# Never operate on a path that could take the system or the repo with it.
if [[ -z "$RAM_BUILD_ROOT" || "$RAM_BUILD_ROOT" != /* || "$RAM_BUILD_ROOT" == "/" ]]; then
	log "refusing unsafe RAM_BUILD_ROOT '$RAM_BUILD_ROOT'"
	exit 1
fi

if [[ -z "$RAM_CACHE_ROOT" || "$RAM_CACHE_ROOT" != /* || "$RAM_CACHE_ROOT" == "/" ]]; then
	log "refusing unsafe RAM_CACHE_ROOT '$RAM_CACHE_ROOT'"
	exit 1
fi

for threshold in \
	"$MIN_AVAILABLE_MIB" "$RECOVERY_AVAILABLE_MIB" \
	"$MIN_TMP_FREE_MIB" "$RECOVERY_TMP_FREE_MIB" \
	"$MIN_SHM_FREE_MIB" "$ALERT_COOLDOWN_SECONDS"; do
	if [[ ! "$threshold" =~ ^(0|[1-9][0-9]*)$ ]]; then
		log "invalid threshold '$threshold'"
		exit 1
	fi
done

if ((RECOVERY_AVAILABLE_MIB < MIN_AVAILABLE_MIB)); then
	RECOVERY_AVAILABLE_MIB="$MIN_AVAILABLE_MIB"
fi
if ((RECOVERY_TMP_FREE_MIB < MIN_TMP_FREE_MIB)); then
	RECOVERY_TMP_FREE_MIB="$MIN_TMP_FREE_MIB"
fi

if [[ "$TMPFS_TMP_PATH" != /* || "$TMPFS_SHM_PATH" != /* ]]; then
	log "tmpfs paths must be absolute"
	exit 1
fi

read_mount_type() {
	stat -f -c %T -- "$1" 2>/dev/null || true
}

read_mount_mode() {
	stat -c %a -- "$1" 2>/dev/null || true
}

read_filesystem_device() {
	stat -c %d -- "$1" 2>/dev/null || true
}

read_mount_available_mib() {
	df -Pm -- "$1" 2>/dev/null | awk 'END { if (NF >= 4) print $4 }'
}

if [[ -n "${XDG_RUNTIME_DIR:-}" ]]; then
	ALERT_STATE_DIR="$XDG_RUNTIME_DIR/dotfiles-ram-build-reaper"
else
	ALERT_STATE_DIR="${XDG_STATE_HOME:-$HOME/.local/state}/dotfiles/ram-build-reaper"
fi
now=$(date +%s)

alert_state_path() {
	printf '%s/%s' "$ALERT_STATE_DIR" "$1"
}

clear_alert_state() {
	local state_file
	state_file="$(alert_state_path "$1")"
	[[ -e "$state_file" || -L "$state_file" ]] || return 0
	rm -f -- "$state_file" 2>/dev/null || true
}

notify_critical() {
	local key="$1" title="$2" message="$3"
	local state_file last_alert state_dir_ok=1
	state_file="$(alert_state_path "$key")"
	if ! mkdir -p -- "$ALERT_STATE_DIR" 2>/dev/null; then
		state_dir_ok=0
	fi
	if ((state_dir_ok)) && [[ -f "$state_file" && ! -L "$state_file" ]]; then
		last_alert="$(cat -- "$state_file" 2>/dev/null || true)"
		if [[ "$last_alert" =~ ^[0-9]+$ ]] && ((now - last_alert < ALERT_COOLDOWN_SECONDS)); then
			return 0
		fi
	fi

	if command -v notify-send >/dev/null 2>&1; then
		if ! notify-send -u critical -a "RAM build reaper" "$title" "$message"; then
			log "notify-send failed for: $title"
		fi
	else
		log "notify-send is unavailable: $title — $message"
	fi
	if ((state_dir_ok)); then
		printf '%s\n' "$now" >"$state_file" 2>/dev/null || true
	fi
	log "critical: $title"
}

tmp_type="$(read_mount_type "$TMPFS_TMP_PATH")"
tmp_mode="$(read_mount_mode "$TMPFS_TMP_PATH")"
tmp_device="$(read_filesystem_device "$TMPFS_TMP_PATH")"
shm_type="$(read_mount_type "$TMPFS_SHM_PATH")"
shm_mode="$(read_mount_mode "$TMPFS_SHM_PATH")"

if [[ "$tmp_type" != tmpfs || "$tmp_mode" != 1777 ]]; then
	notify_critical tmp-setup "Temporary directory setup needs attention" \
		"$TMPFS_TMP_PATH is type '${tmp_type:-unknown}' with mode '${tmp_mode:-unknown}'; expected tmpfs with mode 1777. Check the system mount configuration and permissions."
else
	clear_alert_state tmp-setup
fi
if [[ "$shm_type" != tmpfs || "$shm_mode" != 1777 ]]; then
	notify_critical shm-setup "Shared memory setup needs attention" \
		"$TMPFS_SHM_PATH is type '${shm_type:-unknown}' with mode '${shm_mode:-unknown}'; expected tmpfs with mode 1777. Check the system mount configuration and permissions."
else
	clear_alert_state shm-setup
fi

tmp_available_mib=""
shm_available_mib=""
tmp_space_check_failed=0
if [[ "$tmp_type" == tmpfs ]]; then
	tmp_available_mib="$(read_mount_available_mib "$TMPFS_TMP_PATH" || true)"
	if [[ ! "$tmp_available_mib" =~ ^[0-9]+$ ]]; then
		tmp_space_check_failed=1
		tmp_available_mib=""
	else
		clear_alert_state tmp-space-check
	fi
fi
if [[ "$shm_type" == tmpfs ]]; then
	shm_available_mib="$(read_mount_available_mib "$TMPFS_SHM_PATH" || true)"
	if [[ ! "$shm_available_mib" =~ ^[0-9]+$ ]]; then
		notify_critical shm-space-check "Cannot check shared memory" \
			"Could not read free space for $TMPFS_SHM_PATH. Check 'df -h $TMPFS_SHM_PATH'."
		shm_available_mib=""
	else
		clear_alert_state shm-space-check
	fi
fi

low_tmp=0
if [[ "$tmp_available_mib" =~ ^[0-9]+$ ]] && ((tmp_available_mib < MIN_TMP_FREE_MIB)); then
	low_tmp=1
else
	clear_alert_state tmp-space-low
fi
if [[ "$shm_available_mib" =~ ^[0-9]+$ ]] && ((shm_available_mib < MIN_SHM_FREE_MIB)); then
	notify_critical shm-space-low "Shared memory is nearly full" \
		"$TMPFS_SHM_PATH has only ${shm_available_mib} MiB free (critical threshold: ${MIN_SHM_FREE_MIB} MiB). Check 'df -h $TMPFS_SHM_PATH' and identify the process using it."
else
	clear_alert_state shm-space-low
fi

read_available_mib() {
	awk '/^MemAvailable:/ { print int($2 / 1024) }' /proc/meminfo
}

low_memory=0
available_mib="$(read_available_mib || true)"
if [[ "$available_mib" =~ ^[0-9]+$ ]]; then
	if ((available_mib < MIN_AVAILABLE_MIB)); then
		low_memory=1
	fi
else
	log "cannot determine available memory; memory-triggered reaping is disabled"
	available_mib=0
fi

refresh_pressure() {
	local current_available current_tmp_available
	current_available="$(read_available_mib || true)"
	if [[ "$current_available" =~ ^[0-9]+$ ]]; then
		available_mib="$current_available"
		if ((available_mib >= RECOVERY_AVAILABLE_MIB)); then
			low_memory=0
		fi
	else
		low_memory=0
	fi

	if [[ "$tmp_type" == tmpfs ]]; then
		current_tmp_available="$(read_mount_available_mib "$TMPFS_TMP_PATH" || true)"
		if [[ "$current_tmp_available" =~ ^[0-9]+$ ]]; then
			tmp_available_mib="$current_tmp_available"
			tmp_space_check_failed=0
			if ((tmp_available_mib >= MIN_TMP_FREE_MIB)); then
				clear_alert_state tmp-space-low
			fi
			if ((tmp_available_mib >= RECOVERY_TMP_FREE_MIB)); then
				low_tmp=0
			fi
		else
			tmp_available_mib=""
			tmp_space_check_failed=1
			low_tmp=0
		fi
	fi
}

idle_seconds=0
if [[ -n "$IDLE_MINUTES" ]] && ((IDLE_MINUTES > 0)); then
	idle_seconds=$((IDLE_MINUTES * 60))
fi

# Nothing to do: memory and /tmp are fine and idle reaping is off.
if ((low_memory == 0 && low_tmp == 0 && idle_seconds == 0 && tmp_space_check_failed == 0)); then
	exit 0
fi

# A tree is in use when any of the checks below fires. Returns 0 (true) when
# the tree must be preserved.
tree_in_use() {
	local tree="$1"
	local real_tree entry target
	real_tree=$(readlink -f -- "$tree" 2>/dev/null || true)
	if [[ -z "$real_tree" ]]; then
		# Cannot resolve the tree: treat it as in use rather than delete
		# something we could not inspect.
		return 0
	fi

	# lsof does not reliably report processes whose only handle into the tree
	# is cwd. Check it before walking a large tree; a build can be quiet while a
	# link step or compiler runs, and the frequent timer should avoid needless walks.
	for entry in /proc/[0-9]*/cwd; do
		target=$(readlink "$entry" 2>/dev/null || true)
		[[ -n "$target" ]] || continue
		if [[ "$target" == "$real_tree" || "$target" == "$real_tree"/* ]]; then
			return 0
		fi
	done

	# A recent write also protects builds whose working directory is outside
	# the output tree, such as plain Makefiles writing with explicit -o paths.
	if [[ -n "$(find "$tree" -newermt "@$((now - ACTIVE_GRACE_SECONDS))" -print -quit 2>/dev/null)" ]]; then
		return 0
	fi

	# Open-files check: prefer lsof +D (fast, exact), fall back to a /proc
	# scan when lsof is not installed.
	if command -v lsof >/dev/null 2>&1; then
		local lsof_rc=0
		lsof +D "$real_tree" >/dev/null 2>&1 || lsof_rc=$?
		# Exit 0 = matches found. Exit 1 = no matches (safe to reap: cwd was
		# already covered above, and an open file without a recent write is
		# rare enough that a slow link step always updates mtime first).
		# Any other code means lsof itself failed; be conservative and keep
		# the tree rather than delete something we could not inspect.
		if ((lsof_rc == 0)); then
			return 0
		fi
		if ((lsof_rc != 1)); then
			return 0
		fi
		return 1
	fi

	for entry in /proc/[0-9]*/fd/*; do
		target=$(readlink "$entry" 2>/dev/null || true)
		[[ -n "$target" ]] || continue
		if [[ "$target" == "$real_tree" || "$target" == "$real_tree"/* ]]; then
			return 0
		fi
	done
	return 1
}

tree_uses_tmpfs() {
	local path_device
	[[ "$tmp_type" == tmpfs && "$tmp_device" =~ ^[0-9]+$ ]] || return 1
	path_device="$(read_filesystem_device "$1")"
	[[ "$path_device" =~ ^[0-9]+$ && "$path_device" == "$tmp_device" ]]
}

# Compiler caches are cheaper to reconstruct than complete native build
# trees. Only consider known cache directories, never arbitrary siblings.
pressure_reason() {
	if ((low_memory && low_tmp)); then
		printf 'memory and tmpfs pressure'
	elif ((low_tmp)); then
		printf 'tmpfs pressure'
	else
		printf 'memory pressure'
	fi
}

if ((low_memory || low_tmp)); then
	for cache_name in go-build ccache sccache; do
		refresh_pressure
		if ((low_memory == 0 && low_tmp == 0)); then
			break
		fi
		tree="$RAM_CACHE_ROOT/$cache_name"
		[[ -d "$tree" && ! -L "$tree" && ! -L "$RAM_CACHE_ROOT" ]] || continue
		# A tmpfs-space trigger must only reclaim data on that same tmpfs. A
		# user override may point the cache root at a disk-backed filesystem.
		if ((low_tmp && low_memory == 0)) && ! tree_uses_tmpfs "$tree"; then
			continue
		fi
		# Cache clients can open files between the process scan and deletion.
		# Conservatively defer reclamation while a relevant client is running.
		case "$cache_name" in
			go-build) process_pattern='^(go|compile|link)$' ;;
			ccache) process_pattern='^(ccache|cmake|ninja|make|gmake|cc1|cc1plus|clang|clang\+\+|gcc|g\+\+)$' ;;
			sccache) process_pattern='^(sccache|cargo|rustc)$' ;;
		esac
		if ! command -v pgrep >/dev/null 2>&1; then
			continue
		fi
		pgrep_rc=0
		pgrep -u "$(id -u)" "$process_pattern" >/dev/null 2>&1 || pgrep_rc=$?
		if ((pgrep_rc != 1)); then
			continue
		fi
		if tree_in_use "$tree"; then
			continue
		fi
		if ((DRY_RUN)); then
			log "would delete $cache_name ($(pressure_reason), not in use)"
		else
			# Preserve the cache directory itself for clients that expect it.
			find "$tree" -mindepth 1 -maxdepth 1 -exec rm -rf -- {} +
			log "deleted $cache_name contents ($(pressure_reason), not in use)"
			refresh_pressure
		fi
	done
fi

for tree in "$RAM_BUILD_ROOT"/*; do
	[[ -d "$tree" && ! -L "$tree" ]] || continue
	[[ ! -L "$RAM_BUILD_ROOT" ]] || continue

	refresh_pressure
	if ((low_tmp && low_memory == 0)) && ! tree_uses_tmpfs "$tree"; then
		continue
	fi

	# Idle age alone does not establish that a build is inactive.
	# Apply the same active-process checks to opt-in idle reclamation.
	if ((idle_seconds > 0)); then
		if [[ -z "$(find "$tree" -newermt "@$((now - idle_seconds))" -print -quit 2>/dev/null)" ]] && ! tree_in_use "$tree"; then
			if ((DRY_RUN)); then
				log "would delete $(basename "$tree") (idle for ${IDLE_MINUTES}m)"
			else
				rm -rf -- "$tree"
				log "deleted $(basename "$tree") (idle for ${IDLE_MINUTES}m)"
				refresh_pressure
			fi
			continue
		fi
	fi

	# Pressure triggers: reap only when memory or /tmp space is short AND the
	# tree is not in use.
	if ((low_memory == 0 && low_tmp == 0)); then
		continue
	fi
	if tree_in_use "$tree"; then
		continue
	fi
	if ((DRY_RUN)); then
		log "would delete $(basename "$tree") ($(pressure_reason), ${available_mib}MiB memory available, not in use)"
	else
		rm -rf -- "$tree"
		log "deleted $(basename "$tree") ($(pressure_reason), ${available_mib}MiB memory available, not in use)"
		refresh_pressure
	fi
done

refresh_pressure

if ((tmp_space_check_failed)); then
	notify_critical tmp-space-check "Cannot check temporary storage" \
		"Could not recheck free space for $TMPFS_TMP_PATH after cleanup. Check 'df -h $TMPFS_TMP_PATH'."
elif [[ "$tmp_available_mib" =~ ^[0-9]+$ ]] && ((tmp_available_mib < MIN_TMP_FREE_MIB)); then
	notify_critical tmp-space-low "Temporary storage is nearly full" \
		"$TMPFS_TMP_PATH still has only ${tmp_available_mib} MiB free after automatic cleanup (threshold: ${MIN_TMP_FREE_MIB} MiB). The reaper has no more safe inactive build trees or compiler caches to remove; free space manually or stop an active workload."
elif [[ "$tmp_available_mib" =~ ^[0-9]+$ ]] && ((tmp_available_mib >= MIN_TMP_FREE_MIB)); then
	clear_alert_state tmp-space-low
fi

exit 0
