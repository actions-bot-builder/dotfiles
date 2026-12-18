#!/usr/bin/env bash
#
# Tests for the install guard in make/ram-build.mk (`install_binary` and
# `install_symlink`).
#
# The contract, in the order the helper performs it:
#   1. an unchanged destination is left alone AND its processes are not stopped
#   2. a change is staged and validated before the old file is touched
#   3. the owning processes are stopped immediately before the atomic rename
#   4. the optional after-replace command runs only when something was replaced
#
# Why it matters: the build tree lives in tmpfs, so a rebuild costs the SSD
# nothing until a binary changes, and on a machine that rebuilds all day,
# rewriting twelve unchanged 3-9 MB binaries per install was the largest source
# of writes. Stopping the owning process unconditionally was worse than the
# writes: `make install` on an unchanged build killed running apps, the audio
# router and editor sessions, then reported "unchanged, not reinstalled".

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APPS_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

source "$SCRIPT_DIR/test-helpers.sh"

WORK_ROOT="/tmp/dotfiles-test-install-binary-$$"
BUILT="$WORK_ROOT/built/app"
DEST="$WORK_ROOT/dest/app"

cleanup_test_env() {
	rm -rf "$WORK_ROOT"
}

# A throwaway makefile that installs the same way every app Makefile does.
# Extra arguments are appended to the install_binary call (process names, then
# an after-replace command), exactly as the app Makefiles pass them.
setup() {
	local stop="${1:-}" after="${2:-}" extra=""
	[ -n "$stop" ] && extra=",$stop"
	[ -n "$after" ] && extra="$extra,$after"
	rm -rf "$WORK_ROOT"
	mkdir -p "$WORK_ROOT/built" "$WORK_ROOT/dest" "$WORK_ROOT/bin"
	printf 'include %s\n\n.PHONY: install\ninstall:\n\t$(call install_binary,%s,%s%s)\n' \
		"$APPS_ROOT/make/ram-build.mk" "$BUILT" "$DEST" "$extra" >"$WORK_ROOT/probe.mk"
}

# Recording stand-ins: the real ones would kill this test's own processes and
# touch the developer's session. pkill also records what the destination held at
# the moment it ran, which is how the stop-before-rename order is pinned.
install_fake_commands() {
	cat >"$WORK_ROOT/bin/pkill" <<EOF
#!/bin/sh
printf '%s|%s\n' "\$*" "\$(cat "$DEST" 2>/dev/null)" >>"$WORK_ROOT/pkill.log"
EOF
	cat >"$WORK_ROOT/bin/systemctl" <<EOF
#!/bin/sh
printf '%s\n' "\$*" >>"$WORK_ROOT/systemctl.log"
EOF
	chmod +x "$WORK_ROOT/bin/pkill" "$WORK_ROOT/bin/systemctl"
}

install() {
	make --no-print-directory -f "$WORK_ROOT/probe.mk" install 2>&1
}

# What an untouched file looks like: inode, mtime, size, mode and content. An
# install that reuses the destination leaves all of it alone; a rewrite cannot.
identity() {
	if [ ! -e "$1" ]; then
		printf 'missing\n'
		return
	fi
	printf '%s %s %s\n' "$(stat -c '%i %Y %s %A' "$1")" \
		"$(sha256sum "$1" | cut -d' ' -f1)" "$(basename "$1")"
}

test_unchanged_binary_is_not_rewritten() {
	setup
	printf 'binary\n' >"$BUILT"
	chmod 755 "$BUILT"
	cp -p "$BUILT" "$DEST"

	local before after out
	before="$(identity "$DEST")"
	out="$(install)"
	after="$(identity "$DEST")"

	assert_contains "$out" "unchanged, not reinstalled" || return 1
	assert_equals "$before" "$after"
}

test_changed_binary_is_installed() {
	setup
	printf 'old\n' >"$DEST"
	printf 'new\n' >"$BUILT"
	chmod 755 "$BUILT"

	install >/dev/null

	assert_content_equal "$BUILT" "$DEST" || return 1
	assert_equals "755" "$(stat -c '%a' "$DEST")"
}

test_missing_destination_is_installed() {
	setup
	printf 'binary\n' >"$BUILT"
	chmod 755 "$BUILT"

	install >/dev/null

	assert_file_exists "$DEST" || return 1
	assert_content_equal "$BUILT" "$DEST"
}

test_lost_executable_bit_is_repaired() {
	setup
	printf 'binary\n' >"$BUILT"
	chmod 755 "$BUILT"
	cp "$BUILT" "$DEST"
	chmod 644 "$DEST"

	install >/dev/null

	assert_equals "755" "$(stat -c '%a' "$DEST")"
}

test_failed_copy_preserves_installed_binary() {
	setup
	printf 'new binary\n' >"$BUILT"
	chmod 755 "$BUILT"
	printf 'working old binary\n' >"$DEST"
	chmod 755 "$DEST"
	mkdir -p "$WORK_ROOT/bin"
	cat >"$WORK_ROOT/bin/install" <<'EOF'
#!/bin/sh
exit 1
EOF
	chmod +x "$WORK_ROOT/bin/install"

	if PATH="$WORK_ROOT/bin:$PATH" install >/dev/null 2>&1; then
		printf 'install unexpectedly succeeded with a failing copy command\n' >&2
		return 1
	fi
	assert_equals "working old binary" "$(cat "$DEST")" || return 1
	assert_equals "1" "$(find "$WORK_ROOT/dest" -maxdepth 1 -type f | wc -l | tr -d ' ')"
}

test_unchanged_binary_does_not_stop_its_process() {
	# The regression this pins: every install used to kill every app and then say
	# "unchanged, not reinstalled".
	setup myapp
	install_fake_commands
	printf 'binary\n' >"$BUILT"
	chmod 755 "$BUILT"
	cp -p "$BUILT" "$DEST"

	local out
	out="$(PATH="$WORK_ROOT/bin:$PATH" install)"

	assert_contains "$out" "unchanged, not reinstalled" || return 1
	assert_equals "false" "$(test -e "$WORK_ROOT/pkill.log" && echo true || echo false)" || return 1
	assert_equals "false" "$(test -e "$WORK_ROOT/systemctl.log" && echo true || echo false)"
}

test_replaced_binary_stops_its_process_before_the_rename() {
	setup myapp
	install_fake_commands
	printf 'old\n' >"$DEST"
	chmod 755 "$DEST"
	printf 'new\n' >"$BUILT"
	chmod 755 "$BUILT"

	PATH="$WORK_ROOT/bin:$PATH" install >/dev/null

	assert_file_exists "$WORK_ROOT/pkill.log" || return 1
	local stop_record
	stop_record="$(cat "$WORK_ROOT/pkill.log")"
	assert_contains "$stop_record" "myapp" "the owning process pattern is stopped" || return 1
	assert_contains "$stop_record" "|old" \
		"the process is stopped while the old binary is still in place" || return 1
	assert_content_equal "$BUILT" "$DEST"
}

test_after_replace_command_runs_only_on_a_change() {
	setup myapp 'systemctl --user try-restart myapp.service'
	install_fake_commands
	printf 'binary\n' >"$BUILT"
	chmod 755 "$BUILT"
	cp -p "$BUILT" "$DEST"

	PATH="$WORK_ROOT/bin:$PATH" install >/dev/null
	assert_equals "false" "$(test -e "$WORK_ROOT/systemctl.log" && echo true || echo false)" \
		"an unchanged install does not restart the owning service" || return 1

	printf 'changed\n' >"$BUILT"
	chmod 755 "$BUILT"
	PATH="$WORK_ROOT/bin:$PATH" install >/dev/null
	assert_contains "$(cat "$WORK_ROOT/systemctl.log" 2>/dev/null)" "try-restart myapp.service" \
		"a replaced binary restarts the owning service"
}

test_wrapped_arguments_fail_instead_of_installing_to_a_bogus_path() {
	# make folds a backslash-newline inside $(call) arguments into a space, so a
	# destination split across lines becomes " /home/...": it installs happily and
	# leaves the real file stale. The guard has to reject it.
	setup
	printf 'binary\n' >"$WORK_ROOT/built/app"
	chmod 755 "$WORK_ROOT/built/app"
	# printf, not a heredoc: this file has to contain a literal backslash-newline
	# inside the $(call) argument list, which a heredoc would fold away.
	printf 'include %s\n\n.PHONY: install\ninstall:\n\t$(call install_binary,%s,\\\n\t\t%s)\n' \
		"$APPS_ROOT/make/ram-build.mk" "$WORK_ROOT/built/app" \
		"$WORK_ROOT/dest/app" >"$WORK_ROOT/probe.mk"

	local out status
	out="$(make --no-print-directory -f "$WORK_ROOT/probe.mk" install 2>&1)" && status=0 || status=$?
	[ "$status" -ne 0 ] || {
		printf 'install unexpectedly succeeded:\n%s\n' "$out" >&2
		return 1
	}
	assert_contains "$out" "destination starts with a space" || return 1
	assert_equals "false" "$(test -e "$WORK_ROOT/dest/app" && echo true || echo false)"
}

test_link_pointing_at_the_checkout_file_is_left_alone() {
	local target link before after out
	setup
	printf 'unit\n' >"$WORK_ROOT/built/item.service"
	target="$WORK_ROOT/built/item.service"
	link="$WORK_ROOT/dest/item.service"
	printf 'include %s\n\n.PHONY: install\ninstall:\n\t$(call install_symlink,%s,%s)\n' \
		"$APPS_ROOT/make/ram-build.mk" "$target" "$link" >"$WORK_ROOT/probe.mk"

	install >/dev/null
	before="$(stat -c '%i %Y' "$link")"
	out="$(install)"
	after="$(stat -c '%i %Y' "$link")"

	assert_contains "$out" "unchanged" || return 1
	assert_equals "$before" "$after" || return 1
	assert_equals "$target" "$(readlink "$link")"
}

test_directory_destination_fails_before_restart() {
	setup
	printf 'new binary\n' >"$BUILT"
	chmod 755 "$BUILT"
	rm -rf "$DEST"
	mkdir -p "$DEST"
	cat >"$WORK_ROOT/probe.mk" <<EOF
include $APPS_ROOT/make/ram-build.mk

.PHONY: install
install:
	\$(call install_binary,$BUILT,$DEST)
	systemctl --user restart watchlistd.service
EOF
	mkdir -p "$WORK_ROOT/bin"
	cat >"$WORK_ROOT/bin/systemctl" <<EOF
#!/bin/sh
touch "$WORK_ROOT/restarted"
EOF
	chmod +x "$WORK_ROOT/bin/systemctl"

	if PATH="$WORK_ROOT/bin:$PATH" install >/dev/null 2>&1; then
		printf 'install unexpectedly succeeded with a directory destination\n' >&2
		return 1
	fi
	assert_equals "false" "$(test -e "$WORK_ROOT/restarted" && echo true || echo false)"
	assert_equals "0" "$(find "$DEST" -maxdepth 1 -type f | wc -l | tr -d ' ')"
}

test_app_makefiles_use_the_guard() {
	# A new app that copies its binary with a bare `install` would reintroduce the
	# writes the guard exists to avoid, so the recipes are pinned too.
	local offenders guarded
	offenders="$(git -C "$APPS_ROOT" grep -nF -e 'install -Dm755 $(APP)' -- \
		Makefile ':(glob)**/Makefile' 2>/dev/null || true)"
	assert_equals "" "$offenders" || return 1

	guarded="$(git -C "$APPS_ROOT" grep -lF -e 'call install_binary' -- \
		Makefile ':(glob)**/Makefile' 2>/dev/null | wc -l)"
	[ "$guarded" -ge 12 ] || {
		printf 'expected at least 12 guarded installs, found %s\n' "$guarded" >&2
		return 1
	}
}

main() {
	trap cleanup_test_env EXIT
	run_all_tests_and_summarize_failures
}

if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
	main "$@"
fi
