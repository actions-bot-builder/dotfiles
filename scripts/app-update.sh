#!/usr/bin/env bash
#
# Pull dotfiles, rebuild and reinstall one app, then relaunch it.
#
#   app-update.sh <app-dir> <repo-root> <log> <relaunch-binary>
#
# Runs from the process the app starts for it and outlives the app: the install
# target stops the running copy (the process names handed to
# make/ram-build.mk install_binary) before it replaces the binary. Everything
# both commands print goes to <log>, and the
# build's exit status goes to <log>.status, so the app can show the output and
# whether it worked.
#
# A failed `git pull` stops the run before anything is built: the checkout is
# left exactly as it was for a manual fix.
set -uo pipefail

if [[ $# -ne 4 ]]; then
	printf 'usage: %s <app-dir> <repo-root> <log> <relaunch-binary>\n' "$(basename "$0")" >&2
	exit 2
fi

app_dir=$1
repo_root=$2
log=$3
relaunch=$4
status="$log.status"

mkdir -p "$(dirname "$log")" 2>/dev/null || true
: >"$log"
rm -f "$status"
# stdout and stderr alike, for the dialog that tails this file.
exec >>"$log" 2>&1

# Nothing here has a terminal or a person behind it: an authentication prompt
# would hang the update forever instead of failing.
export GIT_TERMINAL_PROMPT=0
export GIT_SSH_COMMAND="${GIT_SSH_COMMAND:-ssh -o BatchMode=yes}"

# Writes the result first: the relaunched app reads it as soon as it starts.
finish() {
	local code=$1
	printf '\n== exit %s ==\n' "$code"
	printf '%s\n' "$code" >"$status"
	exit "$code"
}

printf '== updating %s ==\n' "$app_dir"
cd "$repo_root" || {
	printf 'cannot enter %s\n' "$repo_root"
	finish 1
}

# Serialize checkout updates: two apps must not run git pull and make install
# against the same working tree at once.
if command -v flock >/dev/null 2>&1; then
	git_dir="$(git -C "$repo_root" rev-parse --absolute-git-dir 2>/dev/null || true)"
	lock_root="${git_dir:-$repo_root}"
	lock_file="$lock_root/app-update.lock"
	exec 9>"$lock_file"
	if ! flock -n 9; then
		printf 'another app update is already running in %s\n' "$repo_root"
		finish 1
	fi
fi

printf '\n$ git pull --ff-only\n'
if ! git pull --ff-only; then
	printf '\ngit pull failed; stopping before the build.\n'
	finish 1
fi

app_root="$repo_root/apps"
make_path="apps/$app_dir"
if [[ ! -d $app_root ]]; then
	app_root=$repo_root
	make_path=$app_dir
fi
printf '\n$ make -C %s install\n' "$make_path"
make -C "$make_path" install
build_status=$?

printf '%s\n' "$build_status" >"$status"

# The install target stopped the app. Relaunch it so the new binary is what the
# user gets back; if it is still running (a failed build), this launch hands
# over to it and exits. Sync-dependent apps still go through the startup gate
# so an update cannot bypass dotfiles-sync checks.
relaunch_allowed=1
app_id="$(basename "$relaunch")"
case "$app_id" in
	mymedia|mytoolbox|watchers|watchlistd)
		data_home="${XDG_DATA_HOME:-$HOME/.local/share}"
		gate=""
		gate_candidates=(
			"$data_home/commonui-apps-launcher/dotfiles_sync_gate.py"
			"${HOME:-}/.local/bin/dotfiles-sync-gate"
			/usr/bin/dotfiles-sync-gate
		)
		# Keep gate discovery testable and allow an installation to pin the
		# helper path. An explicitly configured but missing helper still fails
		# closed; it never falls through to another copy.
		if [[ -n ${APP_UPDATE_SYNC_GATE_HELPER:-} ]]; then
			gate_candidates=("$APP_UPDATE_SYNC_GATE_HELPER")
		fi
		for candidate in "${gate_candidates[@]}"; do
			if [[ -f $candidate && ! -L $candidate ]]; then
				gate=$candidate
				break
			fi
		done
		if [[ -z $gate ]]; then
			printf '\ndotfiles-sync gate helper is missing; not relaunching %s.\n' "$app_id"
			relaunch_allowed=0
		elif [[ $gate == *.py ]]; then
			printf '\n$ python3 %s --app %s\n' "$gate" "$app_id"
			if ! python3 "$gate" --app "$app_id"; then
				printf '\ndotfiles-sync gate failed; not relaunching %s.\n' "$app_id"
				relaunch_allowed=0
			fi
		else
			printf '\n$ %s --app %s\n' "$gate" "$app_id"
			if ! "$gate" --app "$app_id"; then
				printf '\ndotfiles-sync gate failed; not relaunching %s.\n' "$app_id"
				relaunch_allowed=0
			fi
		fi
		;;
esac
if [[ $relaunch_allowed -eq 1 && -x $relaunch ]]; then
	printf '\n== relaunching %s ==\n' "$relaunch"
	if command -v setsid >/dev/null 2>&1; then
		setsid "$relaunch" >/dev/null 2>&1 9>&- &
	else
		"$relaunch" >/dev/null 2>&1 9>&- &
	fi
fi

printf '\n== exit %s ==\n' "$build_status"
exit "$build_status"
