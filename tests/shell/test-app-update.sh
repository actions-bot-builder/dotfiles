#!/usr/bin/env bash
# Tests scripts/app-update.sh, the detached updater every app's update
# chip starts: a failed pull must stop before the build, a good one must build
# and install, and the relaunch must happen either way.
set -euo pipefail

APPS_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TEST_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/dotfiles-app-update.XXXXXX")"
# The updater relaunches the app in the background and that helper writes its
# marker into TEST_ROOT. A create landing between rm's unlink and rmdir makes
# the removal fail with "Directory not empty", so retry until it is done.
cleanup() {
	local attempt
	for attempt in $(seq 1 40); do
		rm -rf "$TEST_ROOT" 2>/dev/null && return 0
		sleep 0.05
	done
	printf 'warning: could not remove %s\n' "$TEST_ROOT" >&2
}
trap cleanup EXIT

WORK="$TEST_ROOT/dotfiles"
SCRIPT="$WORK/apps/scripts/app-update.sh"
DEMO="$WORK/apps/demo"
mkdir -p "$WORK/apps/scripts" "$DEMO"
cp "$APPS_ROOT/scripts/app-update.sh" "$WORK/apps/scripts/"

fail() {
	printf 'FAIL: %s\n' "$1" >&2
	exit 1
}

git_c() {
	git -C "$WORK" -c user.email=test@example.com -c user.name=test "$@"
}

# The demo app's install target proves the build ran; it fails on demand so the
# exit status of a broken build can be checked too.
cat >"$DEMO/Makefile" <<'MAKE'
install:
	@printf installed >"$(CURDIR)/installed.txt"
	@printf 'building demo\n'
MAKE

printf '#!/usr/bin/env bash\nprintf launched >"%s/relaunched.txt"\n' "$TEST_ROOT" \
	>"$TEST_ROOT/relaunch.sh"
chmod +x "$TEST_ROOT/relaunch.sh"

git -C "$WORK" init -q
git_c add -A
git_c commit -q -m seed

# 1. A checkout with no upstream answers `git pull` with an error. The run has
#    to stop there, leaving the tree alone for a manual fix.
log="$TEST_ROOT/no-upstream.log"
if bash "$SCRIPT" demo "$WORK" "$log" "$TEST_ROOT/relaunch.sh"; then
	fail "update reported success without an upstream"
fi
grep -q '\$ git pull' "$log" || fail "the pull was not logged"
grep -q 'git pull failed; stopping before the build' "$log" ||
	fail "a failed pull did not stop the run"
grep -q '\$ make' "$log" && fail "make ran after a failed pull"
[[ -f $DEMO/installed.txt ]] && fail "the build ran after a failed pull"
[[ "$(cat "$log.status")" == 1 ]] || fail "a failed pull did not record status 1"

# 2. With an upstream the pull succeeds, the app is built and installed, the
#    exit status is recorded, and the app is relaunched for the new binary.
BARE="$TEST_ROOT/origin.git"
git init -q --bare "$BARE"
git_c remote add origin "$BARE"
git_c push -q -u origin HEAD:main

log="$TEST_ROOT/success.log"
bash "$SCRIPT" demo "$WORK" "$log" "$TEST_ROOT/relaunch.sh" ||
	fail "a good update reported failure"
grep -q '\$ make -C apps/demo install' "$log" || fail "the build command was not logged"
grep -q 'building demo' "$log" || fail "the build output was not captured"
[[ -f $DEMO/installed.txt ]] || fail "the install target did not run"
[[ "$(cat "$log.status")" == 0 ]] || fail "a good update did not record status 0"

for _ in $(seq 1 50); do
	[[ -f $TEST_ROOT/relaunched.txt ]] && break
	sleep 0.1
done
[[ -f $TEST_ROOT/relaunched.txt ]] || fail "the app was not relaunched"

# 3. A failing build is reported with its own status, and the log still ends up
#    where the dialog reads it.
cat >"$DEMO/Makefile" <<'MAKE'
install:
	@printf 'compile error\n' >&2
	@exit 2
MAKE
git_c add -A
git_c commit -q -m break
git_c push -q origin HEAD:main

log="$TEST_ROOT/broken.log"
if bash "$SCRIPT" demo "$WORK" "$log" "$TEST_ROOT/relaunch.sh"; then
	fail "a failing build reported success"
fi
grep -q 'compile error' "$log" || fail "stderr from the build was not captured"
[[ "$(cat "$log.status")" == 2 ]] || fail "the build's exit status was not recorded"

# 4. In a flattened apps-only checkout there is no `apps/` directory. The
#    updater must build the component directly from the repository root.
FLAT="$TEST_ROOT/flat"
mkdir -p "$FLAT/demo"
cp "$APPS_ROOT/scripts/app-update.sh" "$FLAT/app-update.sh"
cat >"$FLAT/demo/Makefile" <<'MAKE'
install:
	@printf installed >"$(CURDIR)/flat-installed.txt"
	@printf 'building flat demo\n'
MAKE
git -C "$FLAT" init -q --initial-branch=main
git -C "$FLAT" -c user.email=test@example.com -c user.name=test add -A
git -C "$FLAT" -c user.email=test@example.com -c user.name=test commit -q -m seed
FLAT_ORIGIN="$TEST_ROOT/flat-origin.git"
git init -q --bare "$FLAT_ORIGIN"
git -C "$FLAT" remote add origin "$FLAT_ORIGIN"
git -C "$FLAT" push -q -u origin HEAD:main

log="$TEST_ROOT/flat.log"
bash "$FLAT/app-update.sh" demo "$FLAT" "$log" "$TEST_ROOT/relaunch.sh" ||
	fail "the flattened checkout update reported failure"
grep -q '\$ make -C demo install' "$log" || fail "flat build path was not selected"
[[ -f "$FLAT/demo/flat-installed.txt" ]] || fail "flat app install target did not run"
[[ "$(cat "$log.status")" == 0 ]] || fail "flat update did not record status 0"

# 5. A sync-dependent app is not relaunched when the dotfiles-sync gate helper
#    is unavailable; silently skipping the gate would bypass shared checkout
#    checks.
mkdir -p "$TEST_ROOT/gate-home"
printf '#!/usr/bin/env bash\nprintf launched >"%s/gate-relaunched.txt"\n' "$TEST_ROOT" \
	>"$TEST_ROOT/mymedia"
chmod +x "$TEST_ROOT/mymedia"
log="$TEST_ROOT/missing-gate.log"
HOME="$TEST_ROOT/gate-home" XDG_DATA_HOME="$TEST_ROOT/gate-home/.local/share" \
	APP_UPDATE_SYNC_GATE_HELPER="$TEST_ROOT/no-such-dotfiles-sync-gate" \
	bash "$FLAT/app-update.sh" demo "$FLAT" "$log" "$TEST_ROOT/mymedia" ||
	fail "update with a missing sync gate reported failure"
grep -q 'dotfiles-sync gate helper is missing; not relaunching mymedia' "$log" ||
	fail "a missing sync gate was not reported"
for _ in $(seq 1 20); do
	[[ -f $TEST_ROOT/gate-relaunched.txt ]] && fail "sync app relaunched without the gate"
	sleep 0.05
done

printf 'app-update.sh: all checks passed\n'
