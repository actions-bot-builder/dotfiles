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
# over to it and exits.
if [[ -x $relaunch ]]; then
	printf '\n== relaunching %s ==\n' "$relaunch"
	if command -v setsid >/dev/null 2>&1; then
		setsid "$relaunch" >/dev/null 2>&1 &
	else
		"$relaunch" >/dev/null 2>&1 &
	fi
fi

printf '\n== exit %s ==\n' "$build_status"
exit "$build_status"
