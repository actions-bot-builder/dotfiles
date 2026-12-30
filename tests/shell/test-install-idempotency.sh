#!/usr/bin/env bash
# App-owned install idempotency, systemd reconciliation, and superbuild checks.
# These exercise make/ram-build.mk and make/superbuild.mk without
# touching the developer's running services or Python environment.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APPS_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
source "$SCRIPT_DIR/test-helpers.sh"
WORK_ROOT="/tmp/dotfiles-test-app-install-idempotency-$$"

cleanup_test_env() {
	rm -rf "$WORK_ROOT"
}

# ---------------------------------------------------------------------------
# reconcile_user_unit
# ---------------------------------------------------------------------------

# Records every call, and answers the four questions the helper asks from the
# FAKE_UNIT_* variables a case exports. State-changing verbs are no-ops unless a
# case asks one to fail (FAKE_ENABLE_STATUS).
install_fake_systemctl() {
	cat >"$WORK_ROOT/bin/systemctl" <<'EOF'
#!/bin/sh
printf '%s\n' "$*" >>"$FAKE_SYSTEMCTL_LOG"
case "$*" in
	*"is-enabled --quiet"*) exit "${FAKE_UNIT_ENABLED:-0}" ;;
	*"is-active --quiet"*) exit "${FAKE_UNIT_ACTIVE:-0}" ;;
	*"show -p NeedDaemonReload --value "*)
		# POSIX last argument; ${*##* } is not portable across sh dialects.
		for unit do :; done
		case " ${FAKE_UNIT_RELOAD:-} " in
			*" $unit "*) echo yes ;;
			*) echo no ;;
		esac
		;;
	*"enable "*)
		exit "${FAKE_ENABLE_STATUS:-0}"
		;;
	*"restart "*)
		exit "${FAKE_RESTART_STATUS:-0}"
		;;
esac
exit 0
EOF
	chmod +x "$WORK_ROOT/bin/systemctl"
}

# One probe target per case, with the unit (and optionally the extra unit the
# timer watches) baked into the $(call), exactly as the app Makefiles spell it.
setup_unit_probe() {
	local unit="$1" watched="${2:-}"
	rm -rf "$WORK_ROOT"
	mkdir -p "$WORK_ROOT/bin"
	install_fake_systemctl
	local extra=""
	[ -n "$watched" ] && extra=",$watched"
	printf 'include %s\n\n.PHONY: install\ninstall:\n\t$(call reconcile_user_unit,%s%s)\n' \
		"$APPS_ROOT/make/ram-build.mk" "$unit" "$extra" >"$WORK_ROOT/probe.mk"
}

# Extra VAR=value pairs are the fake systemd's answers for this case.
run_unit_install() {
	env PATH="$WORK_ROOT/bin:$PATH" \
		XDG_STATE_HOME="$WORK_ROOT/state" FAKE_SYSTEMCTL_LOG="$WORK_ROOT/systemctl.log" "$@" \
		make --no-print-directory -f "$WORK_ROOT/probe.mk" install 2>&1
}

# Only the calls that change state, anchored on the verb so `is-enabled` does
# not read as `enable`. Their exact text and order are the assertion.
mutating_calls() {
	grep -E '^--user (enable|start|restart|daemon-reload)' \
		"$WORK_ROOT/systemctl.log" 2>/dev/null || true
}

test_healthy_unit_is_left_alone() {
	setup_unit_probe probe.service

	local out
	out="$(run_unit_install)"

	assert_contains "$out" "systemd probe.service: unchanged" || return 1
	# The regression: every install used to reload, enable and restart this unit.
	assert_equals "" "$(mutating_calls)"
}

test_changed_unit_is_reloaded_then_restarted() {
	setup_unit_probe probe.service

	local out
	out="$(run_unit_install FAKE_UNIT_RELOAD=probe.service)"

	assert_contains "$out" "systemd probe.service: reloaded restarted" || return 1
	# Exact order: a restart that precedes the reload starts the old definition.
	assert_equals "--user daemon-reload
--user restart probe.service" "$(mutating_calls)"
}

test_disabled_unit_is_enabled() {
	setup_unit_probe probe.service

	local out
	out="$(run_unit_install FAKE_UNIT_ENABLED=1)"

	assert_contains "$out" "systemd probe.service: enabled" || return 1
	assert_equals "--user enable probe.service" "$(mutating_calls)"
}

test_stopped_unit_is_started_not_restarted() {
	setup_unit_probe probe.service

	local out
	out="$(run_unit_install FAKE_UNIT_ACTIVE=1)"

	assert_contains "$out" "systemd probe.service: started" || return 1
	assert_equals "--user start probe.service" "$(mutating_calls)"
}

test_timer_watches_the_service_it_triggers() {
	# The timer's own file did not change; the service it starts did. Without
	# looking at both, the reload is skipped and the timer keeps the old
	# definition of a job it triggers.
	setup_unit_probe everything-search-hdd-indexer.timer \
		everything-search-hdd-indexer.service

	local out
	out="$(run_unit_install FAKE_UNIT_RELOAD=everything-search-hdd-indexer.service)"

	assert_contains "$out" "systemd everything-search-hdd-indexer.timer: reloaded restarted" || return 1
	assert_equals "--user daemon-reload
--user restart everything-search-hdd-indexer.timer" "$(mutating_calls)"
}

test_timer_checks_its_own_definition() {
	setup_unit_probe probe.timer probe.service
	run_unit_install FAKE_UNIT_RELOAD=probe.timer >/dev/null || return 1
	assert_equals "--user daemon-reload
--user restart probe.timer" "$(mutating_calls)"
}

test_changed_binary_and_unit_restart_once_and_retry_on_failure() {
	setup_unit_probe probe.service
	mkdir -p "$WORK_ROOT/state/dotfiles/unit-restarts"
	touch "$WORK_ROOT/state/dotfiles/unit-restarts/probe.service"

	if run_unit_install FAKE_UNIT_RELOAD=probe.service FAKE_RESTART_STATUS=1 >/dev/null; then
		printf 'restart failure was ignored\n' >&2
		return 1
	fi
	assert_equals "--user daemon-reload
--user restart probe.service" "$(mutating_calls)" || return 1
	: >"$WORK_ROOT/systemctl.log"

	run_unit_install >/dev/null || return 1
	assert_equals "--user restart probe.service" "$(mutating_calls)" || return 1
	: >"$WORK_ROOT/systemctl.log"

	run_unit_install >/dev/null || return 1
	assert_equals "" "$(mutating_calls)"
}

test_failed_enable_fails_the_install() {
	# A unit that cannot be enabled has to fail the install: suppressing it left
	# a daemon that was installed and never running.
	setup_unit_probe probe.service

	local status=0
	run_unit_install FAKE_UNIT_ENABLED=1 FAKE_ENABLE_STATUS=1 >/dev/null 2>&1 || status=$?

	[ "$status" -ne 0 ] || {
		printf '  ✗ install succeeded although systemctl enable failed\n' >&2
		return 1
	}
	assert_equals "--user enable probe.service" "$(mutating_calls)"
}

# ---------------------------------------------------------------------------
# Python bindings stack key
# ---------------------------------------------------------------------------

# Counts its invocations, so "computed once" is a number and not a guess.
install_fake_python() {
	cat >"$WORK_ROOT/python" <<'EOF'
#!/bin/sh
printf 'call\n' >>"$FAKE_PYTHON_LOG"
printf 'fake-stack-key\n'
EOF
	chmod +x "$WORK_ROOT/python"
}

setup_bindings_probe() {
	rm -rf "$WORK_ROOT"
	mkdir -p "$WORK_ROOT/bin"
	install_fake_python
	# Four expansions, the number of places (env dir, interpreter, configure
	# flags, stamp) that read the key in a real install.
	printf 'include %s\ninclude %s\n\n' \
		"$APPS_ROOT/make/ram-build.mk" \
		"$APPS_ROOT/make/superbuild.mk" >"$WORK_ROOT/probe.mk"
	# Quoted heredoc: an unquoted one would run $(SUPERBUILD_BINDINGS_STACK_KEY)
	# as a shell command substitution before make could expand it.
	cat >>"$WORK_ROOT/probe.mk" <<'EOF'
.PHONY: key
key:
	@printf '%s\n' '$(SUPERBUILD_BINDINGS_STACK_KEY)' '$(SUPERBUILD_BINDINGS_STACK_KEY)' \
		'$(SUPERBUILD_BINDINGS_STACK_KEY)' '$(SUPERBUILD_BINDINGS_STACK_KEY)'
EOF
}

run_bindings_probe() {
	env -u CI PATH="$WORK_ROOT/bin:$PATH" \
		FAKE_PYTHON_LOG="$WORK_ROOT/python.log" \
		RAM_BUILD=1 RAM_BUILD_ROOT="$WORK_ROOT/ram" \
		PYTHON="$WORK_ROOT/python" \
		make --no-print-directory -f "$WORK_ROOT/probe.mk" key 2>&1
}

test_bindings_stack_key_is_computed_once_per_invocation() {
	setup_bindings_probe

	local out calls
	out="$(run_bindings_probe)"
	calls="$(wc -l <"$WORK_ROOT/python.log" | tr -d ' ')"

	# Four reads, one interpreter startup: the expensive part (importing
	# PySide6/Shiboken to name the stack) happens once per make run.
	assert_equals "1" "$calls" || return 1
	assert_equals "fake-stack-key
fake-stack-key
fake-stack-key
fake-stack-key" "$out" || return 1

	# And it is not written to a file: a PySide6 upgrade has to be noticed by
	# the next invocation, not hidden behind a stale on-disk key.
	run_bindings_probe >/dev/null
	assert_equals "2" "$(wc -l <"$WORK_ROOT/python.log" | tr -d ' ')"
}

# ---------------------------------------------------------------------------
# The recipes themselves
# ---------------------------------------------------------------------------

test_install_recipes_never_restart_units_unconditionally() {
	# A new app that restarts its unit in the install recipe reintroduces the
	# restarts this suite exists to prevent. Only the shared helpers may name the
	# verb, and every unit install has to reconcile through it.
	local offenders
	offenders="$(git -C "$APPS_ROOT" grep -n -e 'systemctl --user restart' -- \
		Makefile ':(glob)**/Makefile' ':(glob)**/*.mk' 2>/dev/null \
		| grep -vF 'make/ram-build.mk:' || true)"
	assert_equals "" "$offenders" || return 1

	assert_contains "$(cat "$APPS_ROOT/make/ram-build.mk")" \
		'define restart_active_user_unit' "active-unit restart helper exists" || return 1

	local reconciled
	reconciled="$(git -C "$APPS_ROOT" grep -l -e 'reconcile_user_unit' -- \
		Makefile ':(glob)**/Makefile' 2>/dev/null | wc -l | tr -d ' ')"
	[ "$reconciled" -ge 3 ] || {
		printf '  ✗ expected at least 3 reconciled units, found %s\n' "$reconciled" >&2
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
