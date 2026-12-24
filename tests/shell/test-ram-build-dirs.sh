#!/usr/bin/env bash
#
# Tests for the RAM build trees wired up by make/ram-build.mk.
#
# The contract these tests pin:
#   * every native app builds in the one shared superbuild tree,
#     <root>/dotfiles-apps/apps-build, through its <app>/all directory target, so
#     libs/common-qt is compiled once instead of once per app
#   * Cargo keeps <root>/<app>/target
#   * the built-in root is the per-user tmpfs tree /tmp/ram-build/<user>-dotfiles
#     (never the root filesystem, never a dedicated zram block device), and
#     RAM_BUILD_ROOT=<dir> moves the whole root
#   * RAM_BUILD=0 puts a tree on disk, and CI always builds on disk: the
#     workflows set RAM_BUILD=0 and ram-build.mk forces it whenever CI is set,
#     because a runner's memory is the job's memory
#   * Rust apps compile in RAM
#     without writing build outputs or target/ artifacts to disk
#   * per-app test builds (`make test`, as run by the root `make test`) also
#     land in the RAM tree
# #
# The app list is read from make/native-cpp-apps.mk, so an app is covered here
# from the moment it joins the inventory.
#
# Everything runs through `make -n`, so no cmake/cargo/Qt toolchain is needed.
# Cases are skipped (with a notice) where a Makefile needs a toolchain at parse
# time that is not installed.
#
# The cases assert through check_* helpers and `|| return 1` rather than the
# shared assert_* helpers from test-helpers.sh: the runner captures a case's
# output in a command substitution, so anything the shared helpers record in
# their counters is lost with that subshell and a failure would go unnoticed.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
REPO_ROOT="$(git -C "$APP_ROOT" rev-parse --show-toplevel)"

source "$SCRIPT_DIR/test-helpers.sh"

WORK_DIR="$(mktemp -d)"

# Probes and app dry runs all resolve through this root, so no assertion depends
# on where the machine's own tmpfs happens to be.
RAM_ROOT="$WORK_DIR/ram-root"

# cmake apps, read from the inventory. `make test` builds and runs the tests in
# the app's own RAM build tree (there are no separate `<app>/cmake-tests` trees
# any more), so the cases below pin that tree rather than a dedicated test one.
printf 'include %s\n' "$APP_ROOT/make/native-cpp-apps.mk" >"$WORK_DIR/apps.mk"
printf '.PHONY: print_apps\nprint_apps:\n\t@printf "%%s\\n" $(NATIVE_CPP_APPS)\n' >>"$WORK_DIR/apps.mk"
CMAKE_APPS=()
while read -r app; do
  CMAKE_APPS+=("$app")
done < <(env -u MAKEFLAGS -u MFLAGS make --no-print-directory -f "$WORK_DIR/apps.mk" print_apps) # dont leak its directory transitions

# Rust apps: app directory -> release binary name.
# pie_menu used to live here; it is a C++/cmake app now (see CMAKE_APPS).
declare -A RUST_APPS=([watchers]=watchers)

cleanup_test_env() {
  rm -rf "$WORK_DIR"
}

# A throwaway makefile that prints how ram-build.mk resolves a build dir, and
# the root it falls back to when RAM_BUILD_ROOT is not set.
cat >"$WORK_DIR/probe.mk" <<EOF
include $APP_ROOT/make/ram-build.mk

.PHONY: probe
probe:
	@printf 'with_fallback=%s\n' '\$(call ram_build_dir,probe-app,build)'
	@printf 'without_fallback=%s\n' '\$(call ram_build_dir,probe-app)'
	@printf 'cargo_target=%s\n' '\$(call ram_cargo_target_dir,probe-app)'
	@printf 'default_root=%s\n' '\$(RAM_BUILD_ROOT)'
EOF

check_equals() {
  local expected="$1" actual="$2" what="$3"
  if [[ "$expected" != "$actual" ]]; then
    printf '  ✗ %s: expected <%s>, got <%s>\n' "$what" "$expected" "$actual" >&2
    return 1
  fi
}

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

# Resolve one probe value under a given environment.
probe_value() {
  local key="$1"
  shift
  env "$@" make -f "$WORK_DIR/probe.mk" probe 2>/dev/null | sed -n "s/^${key}=//p"
}

app_dry_run() {
  local app="$1"
  shift
  # -B forces make to treat every target as out of date, so -n prints every
  # recipe line. Without it, a tree already built earlier in this session (e.g.
  # by a previous run of the test suite) makes make print only "Nothing to be
  # done for 'all'" and the recipe paths the assertions look for never appear.
  env -u CI RAM_BUILD=1 RAM_BUILD_ROOT="$RAM_ROOT" make -n -B -C "$APP_ROOT/$app" "$@" 2>&1 || true
}

# The same dry run the way a CI runner sees it: CI is set and RAM_BUILD is left
# at its default. No -B: these cases only look at where paths resolve, and a
# full recipe dump of every app is not what they assert.
ci_dry_run() {
  local app="$1"
  shift
  env -u RAM_BUILD CI=true RAM_BUILD_ROOT="$RAM_ROOT" make -n -C "$APP_ROOT/$app" "$@" 2>&1 || true
}

# Independent app make probes are slow in a loop and do not depend on one
# another. Run them together, capture each output, then keep the assertions
# sequential so failures still name the exact app and contract.
parallel_app_probes() {
  local mode="$1" prefix="$2"
  shift 2
  local -a targets=() apps=() pids=()
  while (($#)) && [[ "$1" != "--" ]]; do
    targets+=("$1")
    shift
  done
  if (($#)); then shift; fi
  apps=("$@")

  local app pid
  for app in "${apps[@]}"; do
    (
      case "$mode" in
        app) app_dry_run "$app" "${targets[@]}" ;;
        ci) ci_dry_run "$app" "${targets[@]}" ;;
        ram-zero)
          env RAM_BUILD=0 RAM_BUILD_ROOT="$RAM_ROOT" \
            make -n -B -C "$APP_ROOT/$app" "${targets[@]}" 2>&1 || true
          ;;
        *) return 2 ;;
      esac
    ) >"$WORK_DIR/$prefix-$app.out" 2>&1 &
    pids+=("$!")
  done

  for pid in "${pids[@]}"; do
    wait "$pid" || return 1
  done
}

is_missing_toolchain() {
  [[ "$1" == *"was not found"* || "$1" == *"No such file or directory"* ]]
}

skip_notice() {
  printf '  - skipping %s (toolchain not installed)\n' "$1"
}

test_default_build_dirs_are_under_the_ram_root() {
  # RAM_BUILD is unset here too, so this pins the default instead of an ambient
  # value a shell or a workflow might export.
  local out
  out="$(probe_value with_fallback -u CI -u RAM_BUILD RAM_BUILD_ROOT="$RAM_ROOT")"
  check_equals "$RAM_ROOT/probe-app/build" "$out" "default build dir" || return 1

  out="$(probe_value without_fallback -u CI -u RAM_BUILD RAM_BUILD_ROOT="$RAM_ROOT")"
  # Called without an on-disk fallback: the trailing slash is that empty part.
  check_equals "$RAM_ROOT/probe-app/" "$out" "default dir with no fallback argument" || return 1

  out="$(probe_value cargo_target -u CI -u RAM_BUILD RAM_BUILD_ROOT="$RAM_ROOT")"
  check_equals "$RAM_ROOT/probe-app/target" "$out" "default Cargo target dir" || return 1
}

test_documented_default_root_is_the_per_user_tree() {
  check_equals "/tmp/ram-build/$(id -un)-dotfiles" \
    "$(probe_value default_root -u CI -u RAM_BUILD -u RAM_BUILD_ROOT)" \
    "documented RAM_BUILD_ROOT default" || return 1
}

test_custom_ram_build_root_is_honoured() {
  check_equals "/tmp/custom-build-root/probe-app/build" \
    "$(probe_value with_fallback RAM_BUILD=1 RAM_BUILD_ROOT=/tmp/custom-build-root)" \
    "overridden RAM_BUILD_ROOT" || return 1
}

test_ram_build_zero_falls_back_to_disk() {
  # Cargo apps pass no fallback: an empty CARGO_TARGET_DIR means ./target.
  check_equals "probe-app/build" \
    "$(probe_value with_fallback RAM_BUILD=0 RAM_BUILD_ROOT="$RAM_ROOT")" \
    "on-disk build dir with RAM_BUILD=0" || return 1
  check_equals "" \
    "$(probe_value cargo_target RAM_BUILD=0 RAM_BUILD_ROOT="$RAM_ROOT")" \
    "Cargo target dir with RAM_BUILD=0" || return 1
}

test_ci_never_builds_in_ram() {
  # A runner's memory is the job's memory: nothing is thrown away with it, and a
  # 15-job Qt build can OOM it. CI therefore always builds on disk, even when a
  # workflow, a cached export or a copied command line asks for RAM_BUILD=1.
  check_equals "probe-app/build" \
    "$(probe_value with_fallback CI=true RAM_BUILD=1 RAM_BUILD_ROOT="$RAM_ROOT")" \
    "build dir with CI=true and RAM_BUILD=1" || return 1
  check_equals "probe-app/build" \
    "$(probe_value with_fallback -u RAM_BUILD CI=true RAM_BUILD_ROOT="$RAM_ROOT")" \
    "build dir with CI=true and no RAM_BUILD" || return 1
  check_equals "" \
    "$(probe_value cargo_target CI=true RAM_BUILD=1 RAM_BUILD_ROOT="$RAM_ROOT")" \
    "Cargo target dir with CI=true" || return 1

  local app out
  local -a apps=("${CMAKE_APPS[@]}" watchers)
  parallel_app_probes ci ci -- "${apps[@]}"
  for app in "${CMAKE_APPS[@]}"; do
    out="$(<"$WORK_DIR/ci-$app.out")"
    if is_missing_toolchain "$out"; then
      skip_notice "$app in CI"
      continue
    fi
    check_contains "$out" "$REPO_ROOT/dotfiles-apps/apps-build" \
      "$app builds on disk with CI=true" || return 1
    check_not_contains "$out" "$RAM_ROOT" \
      "$app writes nothing to RAM with CI=true" || return 1
  done

  out="$(<"$WORK_DIR/ci-watchers.out")"
  check_not_contains "$out" "$RAM_ROOT" "watchers Cargo tree with CI=true" || return 1
}

test_ram_build_zero_wins_in_ci() {
  check_equals "probe-app/build" \
    "$(probe_value with_fallback CI=true RAM_BUILD=0 RAM_BUILD_ROOT="$RAM_ROOT")" \
    "RAM_BUILD=0 on a CI runner" || return 1
}

test_cpp_apps_build_in_ram() {
  local app out
  parallel_app_probes app cpp-app -- "${CMAKE_APPS[@]}"
  for app in "${CMAKE_APPS[@]}"; do
    out="$(<"$WORK_DIR/cpp-app-$app.out")"
    if is_missing_toolchain "$out"; then
      skip_notice "$app"
      continue
    fi
    check_contains "$out" "$RAM_ROOT/dotfiles-apps/apps-build" "$app shared build tree" || return 1
    # A plain build is the app binary: the tree is configured with test targets
    # off, so no test executable can be compiled by it.
    check_contains "$out" "-DBUILD_TESTING=OFF" "$app default build has no tests" || return 1
  done
}

test_app_test_builds_land_in_the_ram_tree() {
  # The root `make test` runs this per app; it has to reuse the shared tree
  # instead of a second directory that recompiles everything.
  local app out
  parallel_app_probes app app-test test -- "${CMAKE_APPS[@]}"
  for app in "${CMAKE_APPS[@]}"; do
    out="$(<"$WORK_DIR/app-test-$app.out")"
    if is_missing_toolchain "$out" || [[ "$out" == *"No rule to make target"* ]]; then
      continue
    fi
    # pie_menu and style-debugger have no suites: their test target only builds.
    [[ "$out" == *"ctest --test-dir"* ]] || continue
    check_contains "$out" "-DBUILD_TESTING=ON" "$app test build enables tests" || return 1
    # gitgui names its suites instead of using the directory-wide `all`; either
    # form has to build the app itself, not just its tests and a ctest run.
    if ! grep -Eq -- "--target ($app/all|$app)([[:space:]]|$)" <<<"$out"; then
      printf '  ✗ %s test builds the app from the shared tree: no <%s> target in:\n%s\n' \
        "$app" "$app" "$out" >&2
      return 1
    fi
    check_contains "$out" "ctest --test-dir $RAM_ROOT/dotfiles-apps/apps-build/$app" \
      "$app test tree" || return 1
  done
}

test_install_paths_configure_without_tests() {
  # `make install` must never pull a test executable into the build graph: the
  # shared tree is configured with BUILD_TESTING=OFF and COMMON_QT_BUILD_TESTS=OFF
  # for the install path, and `make test` turns both back on.
  local app out
  parallel_app_probes app install-path install -- "${CMAKE_APPS[@]}"
  for app in "${CMAKE_APPS[@]}"; do
    out="$(<"$WORK_DIR/install-path-$app.out")"
    if is_missing_toolchain "$out"; then
      skip_notice "$app install"
      continue
    fi
    check_contains "$out" "-DBUILD_TESTING=OFF" "$app install configures without tests" || return 1
    check_contains "$out" "-DCOMMON_QT_BUILD_TESTS=OFF" "$app install skips common-qt suites" || return 1
  done
}

test_ram_build_zero_uses_the_shared_on_disk_tree() {
  # A disk build is still one shared tree, resolved against the repository root
  # rather than the app directory make was started from.
  local repo_root out
  repo_root="$REPO_ROOT"
  out="$(env RAM_BUILD=0 make -n -B -C "$APP_ROOT/gitgui" 2>&1 || true)"
  if is_missing_toolchain "$out"; then
    skip_notice "gitgui with RAM_BUILD=0"
    return 0
  fi
  check_contains "$out" "$repo_root/dotfiles-apps/apps-build" "shared on-disk tree" || return 1
  check_not_contains "$out" "$APP_ROOT/gitgui/build" "no per-app on-disk tree" || return 1
}

test_kwin_plugin_build_dir_stays_under_the_build_root() {
  local out repo_root="$REPO_ROOT"
  out="$(env -u CI RAM_BUILD=1 RAM_BUILD_ROOT="$RAM_ROOT" \
    make -n -B -C "$APP_ROOT/kwin-plugins/thumbnailaside" app 2>&1 || true)"
  if is_missing_toolchain "$out"; then
    skip_notice "kwin thumbnailaside"
    return 0
  fi
  check_contains "$out" "$RAM_ROOT/dotfiles-apps/kwin-plugins-thumbnailaside" \
    "KWin RAM build tree" || return 1
  check_not_contains "$out" "$RAM_ROOT/$repo_root" \
    "KWin RAM build tree does not nest an absolute repo path" || return 1

  out="$(env -u CI RAM_BUILD=0 RAM_BUILD_ROOT="$RAM_ROOT" \
    make -n -B -C "$APP_ROOT/kwin-plugins/thumbnailaside" app 2>&1 || true)"
  if is_missing_toolchain "$out"; then
    skip_notice "kwin thumbnailaside with RAM_BUILD=0"
    return 0
  fi
  check_contains "$out" "$repo_root/dotfiles-apps/kwin-plugins-thumbnailaside" \
    "KWin on-disk build tree" || return 1
  check_not_contains "$out" "$RAM_ROOT" "KWin on-disk build tree with RAM_BUILD=0" || return 1
}

test_rust_apps_compile_into_ram() {
  local app out
  for app in "${!RUST_APPS[@]}"; do
    out="$(app_dry_run "$app" build)"
    check_contains "$out" "$RAM_ROOT/$app/target/release/${RUST_APPS[$app]}" "$app release binary" || return 1
  done
}

test_everything_search_gui_compiles_its_core_in_ram() {
  # The C++ GUI is the only owner of the cargo build, and it has to resolve the
  # crate's output into the RAM root.
  local out
  out="$(app_dry_run everything-search-gui rust-core)"

  check_contains "$out" "$RAM_ROOT/everything-search/target/x86_64-unknown-linux-gnu/release/libeverything_search_core.a" \
    "Rust core build tree" || return 1
  check_contains "$(<"$APP_ROOT/everything-search-gui/CMakeLists.txt")" \
    '--target "${CARGO_TARGET_TRIPLE}"' "Cargo build scripts stay host-native" || return 1
}

test_rust_apps_write_nothing_to_repo_target_in_ram() {
  local app out
  for app in "${!RUST_APPS[@]}"; do
    out="$(app_dry_run "$app" build)"
    check_not_contains "$out" "\"target/release/${RUST_APPS[$app]}\"" "$app does not copy to repo target/" || return 1
  done

  out="$(app_dry_run everything-search build-release)"
  check_not_contains "$out" '"target/release/libeverything_search_core.a"' \
    "everything-search does not copy to repo target/" || return 1

  out="$(app_dry_run everything-search-gui rust-core)"
  check_not_contains "$out" "../everything-search/target/x86_64-unknown-linux-gnu/release/libeverything_search_core.a" \
    "everything-search-gui does not copy to repo target/" || return 1
  check_not_contains "$(<"$APP_ROOT/everything-search-gui/CMakeLists.txt")" \
    "copy_if_different" "CMake does not copy Rust core into repo target/" || return 1
  check_not_contains "$(<"$APP_ROOT/everything-search-gui/CMakeLists.txt")" \
    "RUST_CORE_COPY_COMMANDS" "CMake has no repo target/ copy commands" || return 1
}

test_ram_build_zero_writes_nothing_to_ram() {
  local app out
  local -a apps=("${CMAKE_APPS[@]}" "${!RUST_APPS[@]}")
  parallel_app_probes ram-zero ram-zero -- "${apps[@]}"
  for app in "${apps[@]}"; do
    out="$(<"$WORK_DIR/ram-zero-$app.out")"
    if is_missing_toolchain "$out"; then
      continue
    fi
    check_not_contains "$out" "$RAM_ROOT" "$app with RAM_BUILD=0" || return 1
  done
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
