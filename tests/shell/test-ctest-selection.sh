#!/usr/bin/env bash
#
# Tests for the selective CTest targets owned by the apps tree.
#
# The contract these tests pin:
#   * every app's `test` forwards ARGS/TEST_ARGS to ctest, so ctest's own
#     selection flags (-R, -L, -E, --rerun-failed, --repeat) work without new
#     Makefile syntax
#   * per-app `make test-failed` rebuilds then reruns only the cases ctest recorded in
#     LastTestsFailed.log (never a stale binary)
#   * `make test-matching R=<regex>` compiles and runs only matching cases
#   * `make test-<case>` builds exactly one executable through its
#     <case>-test-build alias and still runs through ctest, so ENVIRONMENT,
#     TIMEOUT and LABELS apply
#   * every registered CTest case has that alias, so a selective target cannot
#     fail at build time on a case that was added without one
#
# Everything except the last case runs through `make -n`, so no toolchain is
# needed. The last one configures a throwaway tree and is skipped (with a
# notice) when the Qt/KF6 development stack needed for a full configure is
# missing.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

source "$SCRIPT_DIR/test-helpers.sh"

WORK_DIR="$(mktemp -d)"
RAM_ROOT="$WORK_DIR/ram-root"

cleanup_test_env() {
  rm -rf "$WORK_DIR"
}

# cmake apps, read from the manifest so a new app is covered automatically.
printf 'include %s\n' "$APP_ROOT/make/native-cpp-apps.mk" >"$WORK_DIR/apps.mk"
printf '.PHONY: print_apps\nprint_apps:\n\t@printf "%%s\\n" $(NATIVE_CPP_APPS)\n' >>"$WORK_DIR/apps.mk"
CMAKE_APPS=()
while read -r app; do
  CMAKE_APPS+=("$app")
done < <(env -u MAKEFLAGS -u MFLAGS make --no-print-directory -f "$WORK_DIR/apps.mk" print_apps)

check_contains() {
  local haystack="$1" needle="$2" what="$3"
  if [[ "$haystack" != *"$needle"* ]]; then
    printf '  ✗ %s: expected to find <%s> in:\n%s\n' "$what" "$needle" "$haystack" >&2
    return 1
  fi
}

check_not_contains() {
  local haystack="$1" needle="$2" what="$3"
  if [[ "$haystack" == *"$needle"* ]]; then
    printf '  ✗ %s: expected no <%s> in:\n%s\n' "$what" "$needle" "$haystack" >&2
    return 1
  fi
}

app_dry_run() {
  local app="$1"
  shift
  env -u CI RAM_BUILD=1 RAM_BUILD_ROOT="$RAM_ROOT" \
    make -n -B -C "$APP_ROOT/$app" "$@" 2>&1 || true
}

test_app_test_forwards_ctest_arguments() {
  local app out
  for app in "${CMAKE_APPS[@]}"; do
    out="$(app_dry_run "$app" test ARGS="-R pin")"
    # pie_menu has no suites: its test target only builds.
    [[ "$out" == *"ctest --test-dir"* ]] || continue
    check_contains "$out" "-R pin" "$app test ARGS" || return 1
  done
}

test_test_failed_rebuilds_before_rerunning() {
  # --rerun-failed alone would run whatever binary happens to be on disk, so
  # the target has to build the recorded cases first.
  local out
  out="$(app_dry_run cliphist-gui test-failed)"
  check_contains "$out" "--rerun-failed" "app test-failed reruns failures" || return 1
  check_contains "$out" 'name-test-build' "app test-failed rebuilds the cases" || return 1

}

test_test_matching_requires_a_regex() {
  local out status
  out="$(env RAM_BUILD=1 RAM_BUILD_ROOT="$RAM_ROOT" \
    make -C "$APP_ROOT/cliphist-gui" test-matching 2>&1)" && status=0 || status=$?
  if [[ "$status" -eq 0 ]]; then
    printf '  ✗ test-matching without R must fail\n' >&2
    return 1
  fi
  check_contains "$out" "Usage: make test-matching R=" "usage message"
}

test_single_case_builds_only_that_target() {
  local out
  out="$(app_dry_run cliphist-gui test-cliphist-gui-pin)"
  check_contains "$out" "--target cliphist-gui-pin-test-build" \
    "single case builds its alias" || return 1
  check_contains "$out" '-R "^cliphist-gui-pin$"' \
    "single case runs anchored through ctest" || return 1
  # The whole test directory must not be in the build graph.
  check_not_contains "$out" "--target cliphist-gui/all" \
    "single case does not build every suite" || return 1

}

test_matching_lists_cases_from_the_json_registry() {
  # ctest's text listing hides a case whose binary does not exist yet, which is
  # exactly the state a selective build starts from; the helper must ask for
  # the JSON listing instead.
  local out
  out="$(cat "$APP_ROOT/make/superbuild.mk")"
  check_contains "$out" "--show-only=json-v1" "ctest case listing uses JSON"
}

test_every_registered_case_has_a_build_alias() {
  local cmake_bin ninja_bin tree
  cmake_bin="$(command -v cmake || true)"
  ninja_bin="$(command -v ninja || true)"
  if [[ -z "$cmake_bin" || -z "$ninja_bin" ]]; then
    printf '  - skipping (cmake/ninja not installed)\n'
    return 0
  fi

  tree="$WORK_DIR/alias-tree"
  if ! "$cmake_bin" -S "$APP_ROOT" -B "$tree" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DCOMMON_QT_BUILD_TESTS=ON \
    >"$WORK_DIR/configure.log" 2>&1; then
    printf '  - skipping (full Qt/KF6 configure unavailable; see configure.log)\n'
    return 0
  fi

  "$ninja_bin" -C "$tree" -t targets all 2>/dev/null |
    awk -F: '{print $1}' | sort -u >"$WORK_DIR/targets.txt"

  local names name missing=0
  names="$(cd "$tree" && ctest -N --show-only=json-v1 | python3 -c \
    'import json,sys; print("\n".join(t["name"] for t in json.load(sys.stdin).get("tests", [])))')"

  [[ -n "$names" ]] || {
    printf '  ✗ no CTest cases registered in the throwaway tree\n' >&2
    return 1
  }

  while read -r name; do
    [[ -n "$name" ]] || continue
    if ! grep -qx -- "$name-test-build" "$WORK_DIR/targets.txt"; then
      printf '  ✗ %s has no %s-test-build alias\n' "$name" "$name" >&2
      missing=1
    fi
  done <<<"$names"

  [[ "$missing" -eq 0 ]]
}

run_cases_and_summarize() {
  local name failed=0 passed=0
  for name in $(declare -F | awk '{print $3}' | grep '^test_'); do
    local start_time="${EPOCHREALTIME:-$(date +%s)}"
    if output=$("$name" 2>&1); then
      local end_time="${EPOCHREALTIME:-$(date +%s)}"
      local duration
      duration=$(format_duration "$start_time" "$end_time")
      passed=$((passed + 1))
      printf " ${GREEN}✓ PASS${NC}: %s ${GRAY}%s${NC}\n" "$name" "$duration"
    else
      local end_time="${EPOCHREALTIME:-$(date +%s)}"
      local duration
      duration=$(format_duration "$start_time" "$end_time")
      failed=$((failed + 1))
      printf "\n${YELLOW}--- Failed: %s (${duration}) ---${NC}\n%s\n" "$name" "$output"
    fi
  done

  if [[ "$failed" -gt 0 ]]; then
    printf "\n${RED}✗ %s/%s tests failed.${NC}\n" "$failed" "$((failed + passed))" >&2
    return 1
  fi

  printf "\n${GREEN}✓ All %s tests passed!${NC}\n" "$passed"
}

main() {
  trap cleanup_test_env EXIT
  run_cases_and_summarize
}

if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
  main "$@"
fi
