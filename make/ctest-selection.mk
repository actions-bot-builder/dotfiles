# Selective CTest targets shared by every native app Makefile.
#
# Include after make/superbuild.mk (it supplies SUPERBUILD_*, ctest_run and the
# case listing); the including Makefile supplies BUILD_DIR, its own directory
# inside the shared tree, so a listing returns exactly that app's cases.
#
#   make test ARGS="-R pin"            ctest's own flags, forwarded
#   make test-failed                   only the cases ctest recorded as failing
#   make test-matching R="pin|short"   every case whose name matches
#   make test-<case>                   exactly one case, built alone
#
# Why these are not direct binary runs: a test case carries its ENVIRONMENT,
# TIMEOUT and LABELS in CMake. Running $(BUILD_DIR)/... by hand loses the
# offscreen platform, the mock-binary PATH and the sanitizer options, so a suite
# that passes under ctest would appear to fail. Every target below therefore
# runs through ctest and only selects with -R / --rerun-failed.
#
# Why they can build just one executable: cmake/Testing.cmake registers a
# `<case>-test-build` alias for every case, so the Makefiles can turn a CTest
# name into a CMake build target without knowing the executable's name. A
# selective run never compiles the app's other suites.
#
# Explicit `test-*` rules defined in an app Makefile win over the `test-%`
# pattern below and keep their own semantics.

# These rules are included before the app's own targets in some Makefiles, so
# without this the first one would silently become the default goal of a bare
# `make -C <app>` (every app defines `all`).
.DEFAULT_GOAL := all

.PHONY: test-failed test-matching

# ctest records failures in <test-dir>/Testing/Temporary/LastTestsFailed.log.
# Rebuild the recorded cases first: --rerun-failed happily runs a stale binary,
# which would report the old result for code that has since changed.
test-failed:
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	@log=$(BUILD_DIR)/Testing/Temporary/LastTestsFailed.log; \
	if [ ! -s "$$log" ]; then \
		echo "No failed tests recorded in $(BUILD_DIR): run 'make test' first." >&2; \
		exit 1; \
	fi; \
	set -e; \
	for name in $$(sed 's/^[0-9]*://' "$$log"); do \
		$(CMAKE) --build $(SUPERBUILD_DIR) --parallel $(BUILD_JOBS) \
			--target "$$name-test-build"; \
	done
	$(call ctest_run,--rerun-failed)

test-matching:
	@test -n "$(R)" || \
		{ echo 'Usage: make test-matching R=<regex>  (e.g. R="pin|shortcuts")' >&2; exit 1; }
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	@set -e; \
	names=$$($(call ctest_case_names,$(BUILD_DIR),-R "$(R)")); \
	[ -n "$$names" ] || \
		{ echo "No test in $(BUILD_DIR) matches '$(R)'" >&2; exit 1; }; \
	for name in $$names; do \
		echo "=== building $$name"; \
		$(CMAKE) --build $(SUPERBUILD_DIR) --parallel $(BUILD_JOBS) \
			--target "$$name-test-build"; \
	done
	$(call ctest_run,-R "$(R)")

# Anchored so `make test-pin` never also matches `cliphist-gui-pin` or a case
# whose name merely contains it. The listing probe turns a typo into "no test
# named ..." instead of Ninja's "unknown target".
test-%:
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	@test -n "$$($(call ctest_case_names,$(BUILD_DIR),-R "^$*$$"))" || \
		{ echo "No test named '$*' in $(BUILD_DIR)" >&2; \
		  echo "List them with: ctest --test-dir $(BUILD_DIR) -N" >&2; exit 1; }
	$(call superbuild_build,$*-test-build)
	$(call ctest_run,-R "^$*$$")
