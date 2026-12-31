PYTHON ?= python3
EVENTCALENDAR_PYTHON ?= $(PYTHON)
APP ?=
comma := ,
# Accept space- or comma-separated component lists for build/test/release-*.
APP_LIST = $(subst $(comma), ,$(strip $(APP)))
APP_FLAGS = $(foreach app,$(APP_LIST),--app "$(app)")
# Local builds default to the portable x86-64 profile. CPU tunes the output
# ISA, not build parallelism.
CPU ?= native
# Release planning compares the checked-out commit (BASE) with the working
# tree (HEAD=WORKTREE), including uncommitted changes unless overridden.
BASE ?= HEAD
HEAD ?= WORKTREE
PLAN_FORMAT ?= text
SKIP_GEN ?= 0
APP_TOOL := scripts/app_build.py
APP_MAKE := make
RUN_CWD ?= $(CURDIR)
APP_RELEASE_TOOL := scripts/app_release.py
RELEASE_REPO ?= actions-bot-builder/dotfiles
RELEASE_MANIFEST ?= release-components.json
RELEASE_DOWNLOADS_DIR ?= .build/downloads
INSTALL_DIR ?= $(HOME)/.local/bin
DATA_DIR ?= $(or $(XDG_DATA_HOME),$(HOME)/.local/share)
EVENTCALENDAR_NATIVE_BUILD_ROOT ?= $(or $(APPS_BUILD_ROOT),$(if $(filter environment command line,$(origin RAM_BUILD_ROOT)),$(RAM_BUILD_ROOT),$(if $(CI),$(RUNNER_TEMP)/dotfiles-apps-build,$(if $(filter 0 false no,$(RAM_BUILD)),$(CURDIR)/dotfiles-apps/app-builds,$(RAM_BUILD_ROOT)))))
EVENTCALENDAR_NATIVE_BUILD_DIR ?= $(EVENTCALENDAR_NATIVE_BUILD_ROOT)/native/common-qt-qml

include make/ram-build.mk
include make/native-cpp-apps.mk

.DEFAULT_GOAL := help
.PHONY: help list build run test test-userscripts version version-auto release-plan release-build release-test install-release download-release generate-tokens generate-repo-map check-repo-map what-to-release \
	generate-cmake-sources check-cmake-sources generate-cpp-json-fields check-cpp-json-fields \
	generate-release-automation check-release-automation generate-dependency-graph check-dependency-graph \
	generate-contract-revision check-contract-revision generate-commonui-docs generate-commonui-parity generate-watchlistd \
		generate-youtube-tracker-lib check-youtube-tracker-lib \
	generate-pre-version generate-post-version generate-all check-generated \
	run-commonui-installer install-commonui-installer install-commonui-sdk \
	install-plasmoids install-dev-plasmoid-libs clean-dev \
	install-symlinks setup-ram-build-mounts clean-ram \
	install-design-tokens check-design-tokens test-eventcalendar test-eventcalendar-qml test-plasmoids lint-qml print-commonui-style-dir \
	test-ram-build-dirs test-ram-build-budget test-ram-build-reaper test-ram-build-units \
	test-ctest-selection test-clean-ram \
	test-contract-revision test-git-tree-id test-desktop-contracts test-version-stamp-prefix \
	test-install-binary test-install-idempotency test-desktop-database test-app-update \
	test-build-api test-pii-pre-push test-python-contracts test-app-integration test-api-sanity

help:
	@printf '%s\n' \
		'$(APP_MAKE) list' \
		'$(APP_MAKE) build APP=<component>[,...] [CPU=native|intel13|intel11|amd5700u] [DEV=1]' \
		'$(APP_MAKE) run APP=<executable-app> [CPU=...] [DEV=1] [ARGS="--help"]' \
		'$(APP_MAKE) test [APP=<component>[,...]] [CPU=...]' \
		'$(APP_MAKE) test-userscripts  # userscript, tracker, Watchers browser, and updater regressions' \
		'./dev_run --list  # list components runnable as development builds' \
		'./dev_run <target> [ARGS]  # run a DEV=1 build without installing' \
		'./install-dev --list  # list selective development install targets' \
		'./install-dev <target>...  # install selected DEV=1 artifacts' \
		'$(APP_MAKE) build APP=<component> DEV=1  # opt-in development build markers' \
		'$(APP_MAKE) install-dev-plasmoid-libs  # opt-in development CommonUi QML runtime' \
		'$(APP_MAKE) clean-dev  # remove opt-in development installs and build trees' \
		'$(APP_MAKE) version APP=<component-or-owned-artifact> [SKIP_GEN=1]  # run codegen, auto-increment v0.0.N, refresh metadata' \
		'$(APP_MAKE) version-auto [SKIP_GEN=1]  # run codegen and bump everything what-to-release suggests' \
		'$(APP_MAKE) version            # list available components' \
		'$(APP_MAKE) release-plan [BASE=<git-ref>] [HEAD=<git-ref>] [PLAN_FORMAT=json]' \
		'$(APP_MAKE) release-build [BASE=<git-ref>] [APP=<component>[,...]] CPU=<matrix-target>' \
		'$(APP_MAKE) release-test [BASE=<git-ref>] [APP=<component>[,...]] CPU=<matrix-target>' \
		'$(APP_MAKE) install-release APP=<component> CPU=<matrix-target> [RELEASE_REPO=owner/repo]' \
		'$(APP_MAKE) run-commonui-installer [ARGS="daemon|status|sync all|refresh"]' \
		'$(APP_MAKE) install-commonui-installer' \
		'$(APP_MAKE) install-commonui-sdk' \
		'$(APP_MAKE) install-plasmoids' \
		'$(APP_MAKE) test-plasmoids' \
		'$(APP_MAKE) lint-qml' \
		'$(APP_MAKE) generate-all' \
		'$(APP_MAKE) generate-tokens' \
		'$(APP_MAKE) generate-dependency-graph  # update the generated README dependency map' \
		'$(APP_MAKE) check-dependency-graph     # check the README map without writing' \
		'$(APP_MAKE) install-design-tokens' \
		'$(APP_MAKE) check-design-tokens' \
		'$(APP_MAKE) test-eventcalendar [EVENTCALENDAR_PYTHON=<python>]' \
		'$(APP_MAKE) test-eventcalendar-qml' \
		'$(APP_MAKE) install-symlinks' \
		'$(APP_MAKE) setup-ram-build-mounts' \
		'$(APP_MAKE) clean-ram'

what-to-release:
	@$(PYTHON) scripts/what_to_release.py

run-commonui-installer:
	@cargo run --release --manifest-path installer-rs/Cargo.toml $(if $(wildcard installer-rs/Cargo.lock),--locked) -- $(ARGS)

# Install app-owned runtime links from this checkout. The setup script plans
# every link before changing anything and refuses to overwrite non-symlinks;
# --plasmoids limits it to Plasma widgets and their common-ui links.
install-symlinks:
	@$(PYTHON) scripts/setup_symlinks.py $(SETUP_SYMLINKS_ARGS)

install-plasmoids:
	@$(PYTHON) scripts/setup_symlinks.py --plasmoids $(SETUP_SYMLINKS_ARGS)
	@$(call restart_active_user_unit,plasma-plasmashell.service)

# Opt-in development builds. Every indicator is compiled only when DEV=1 and
# the default is OFF so CI, commonui-sdk, release binaries, and snapshot
# baselines stay untouched.
install-dev-plasmoid-libs:
	@$(MAKE) -C libs/common-qt-qml install-native-dev

# Removes only development installs recorded in the dev manifest, plus the dev
# QML runtime and build trees. commonui-sdk and release installs stay intact.
clean-dev:
	@$(MAKE) -C libs/common-qt-qml uninstall-native
	@rm -rf "/tmp/commonui-watchers-native-$(shell id -u)" \
		"/tmp/commonui-watchers-native-dev-$(shell id -u)" \
		"/tmp/commonui-rust-native-$(shell id -u)" \
		"$(APP_ROOT)/.build/dev-artifacts" "$(APP_ROOT)/.build/dev-run" \
		"$(REPO_ROOT)/dotfiles-apps/app-builds/dev"
	@$(MAKE) clean-ram
	@$(PYTHON) "$(APP_ROOT)/scripts/dev_builds.py" restore-qml-env
	@$(PYTHON) "$(APP_ROOT)/scripts/dev_manifest.py" --manifest "$(DEV_MANIFEST)" clean
	@systemctl --user daemon-reload >/dev/null 2>&1 || true
	@printf '%s\n' 'Development installs removed. Restart affected desktop services:'
	@printf '  %s %s\n' 'systemctl --user' 'restart plasma-plasmashell.service'
	@printf '  %s %s\n' 'systemctl --user' 'restart watchlistd.service mytoolbox.service watchers.service'

install-commonui-sdk:
	@set -eu; \
	repo_root="$$(pwd)"; \
	if [ -n "$$(git status --porcelain -- commonui-sdk libs/common-qt libs/common-qt-qml)" ]; then \
		echo 'Commit or stash CommonUI SDK source changes before make install-commonui-sdk; the package builds a pushed Git revision.' >&2; exit 1; \
	fi; \
	if ! command -v makepkg >/dev/null 2>&1 || ! command -v gcc >/dev/null 2>&1 || ! command -v make >/dev/null 2>&1; then \
		if command -v pacman >/dev/null 2>&1 && command -v pkexec >/dev/null 2>&1; then \
			pkexec pacman -S --needed --noconfirm base-devel; \
		else \
			echo 'base-devel (makepkg) and pkexec/pacman are required to build the CommonUI SDK package on Arch Linux.' >&2; exit 1; \
		fi; \
	fi; \
	cache_dir="$${XDG_CACHE_HOME:-$${HOME}/.cache}/commonui-sdk"; \
	mkdir -p "$$cache_dir"; \
	install -m644 "$$repo_root/commonui-sdk/PKGBUILD" "$$cache_dir/PKGBUILD"; \
	sdk_revision="$$(git -C "$$repo_root" rev-parse HEAD)"; \
	cd "$$cache_dir"; \
	COMMONUI_SDK_REVISION="$$sdk_revision" PKGDEST="$$cache_dir" makepkg -Cfsi; \
	sdk_version="$$(tr -d '[:space:]' < "$$repo_root/commonui-sdk/VERSION")"; \
	python3 "$$repo_root/scripts/check_commonui_sdk.py" "$$sdk_version"

install-commonui-installer:
	@$(MAKE) --no-print-directory -C installer-rs install-service

list:
	@$(PYTHON) $(APP_TOOL) list

build:
	@test -n "$(strip $(APP_LIST))" || { echo 'Set APP=<component>; see $(APP_MAKE) list' >&2; exit 2; }
	@$(PYTHON) $(APP_TOOL) build $(APP_FLAGS) --cpu "$(CPU)" $(if $(DEV_ENABLED),--dev)

run:
	@test -n "$(APP)" || { echo 'Set APP=<component>; see $(APP_MAKE) list' >&2; exit 2; }
	@$(PYTHON) $(APP_TOOL) run --app "$(APP)" --cpu "$(CPU)" $(if $(DEV_ENABLED),--dev) --cwd "$(RUN_CWD)" -- $(ARGS)

test:
	@if [ -n "$(strip $(APP_LIST))" ]; then \
		$(PYTHON) $(APP_TOOL) test $(APP_FLAGS) --cpu "$(CPU)"; \
	else \
		$(PYTHON) $(APP_TOOL) test-all --cpu "$(CPU)"; \
	fi

test-userscripts:
	@$(MAKE) --no-print-directory test APP=userscripts
	@$(MAKE) --no-print-directory check-youtube-tracker-lib
	@$(MAKE) --no-print-directory -C watchers test-extension
	@$(MAKE) --no-print-directory -C watchers test-userscripts
	@$(PYTHON) tests/python/test_bundle_userscripts.py
	@$(PYTHON) -m pytest -q tests/python/test_userscripts_release_workflow.py

version:
	@set -eu; \
	if [ -n "$(APP)" ]; then \
		if [ "$(origin VERSION)" = "command line" ]; then \
			echo 'VERSION cannot be set; make version always increments v0.0.N' >&2; exit 2; \
		fi; \
		if [ "$(SKIP_GEN)" != "1" ]; then \
			$(MAKE) --no-print-directory APP= generate-pre-version; \
		fi; \
		$(PYTHON) $(APP_TOOL) set-version --app "$(APP)"; \
		if [ "$(SKIP_GEN)" != "1" ]; then \
			$(MAKE) --no-print-directory APP= generate-post-version; \
			$(PYTHON) libs/common-qt-qml/tests/snapshot_inventory.py; \
		fi; \
		$(PYTHON) scripts/what_to_release.py; \
	else \
		echo 'Set APP=<component>. Available components:' >&2; \
		$(PYTHON) $(APP_TOOL) list --all; \
		exit 2; \
	fi

version-auto:
	@set -eu; \
	if [ "$(SKIP_GEN)" != "1" ]; then \
		$(MAKE) --no-print-directory APP= generate-pre-version; \
	fi; \
	apps="$$($(PYTHON) scripts/what_to_release.py | sed -n 's/^make version APP=//p')"; \
	if [ -n "$$apps" ]; then \
		for app in $$apps; do \
			echo "=== Bumping $$app ==="; \
			$(PYTHON) $(APP_TOOL) set-version --app "$$app"; \
		done; \
	else \
		echo 'Nothing to release.'; \
	fi; \
	if [ "$(SKIP_GEN)" != "1" ]; then \
		$(MAKE) --no-print-directory APP= generate-post-version; \
		$(PYTHON) libs/common-qt-qml/tests/snapshot_inventory.py; \
	fi

release-plan:
	@$(PYTHON) $(APP_TOOL) plan --base "$(or $(BASE),HEAD)" --head "$(or $(HEAD),WORKTREE)" --format "$(PLAN_FORMAT)"

release-build:
	@$(PYTHON) $(APP_TOOL) build-selected --base "$(or $(BASE),HEAD)" --head "$(or $(HEAD),WORKTREE)" --cpu "$(CPU)" --keep-going $(APP_FLAGS) $(if $(COMPONENTS_JSON),--components-json '$(COMPONENTS_JSON)')

release-test:
	@$(PYTHON) $(APP_TOOL) test-selected --base "$(or $(BASE),HEAD)" --head "$(or $(HEAD),WORKTREE)" --cpu "$(CPU)" $(APP_FLAGS)

# Live third-party API checks run on a schedule and on demand. OMDb is skipped
# when the optional repository secret is not configured.
test-api-sanity:
	@OMDB_API_KEY="$(OMDB_API_KEY)" $(PYTHON) -s mymedia/tests/api_sanity_checks.py

# Install a published binary without invoking the component compiler. Runtime
# dependencies and data assets are installed from the same manifest as CI.
download-release:
	@test -n "$(APP)" || { echo 'Set APP=<component>; see $(APP_MAKE) list' >&2; exit 2; }
	@$(PYTHON) $(APP_RELEASE_TOOL) --manifest "$(RELEASE_MANIFEST)" --repo "$(RELEASE_REPO)" \
		--downloads-root "$(RELEASE_DOWNLOADS_DIR)" download --app "$(APP)" --cpu "$(CPU)"

install-release:
	@test -n "$(APP)" || { echo 'Set APP=<component>; see $(APP_MAKE) list' >&2; exit 2; }
	@$(PYTHON) $(APP_RELEASE_TOOL) --manifest "$(RELEASE_MANIFEST)" --repo "$(RELEASE_REPO)" \
		--downloads-root "$(RELEASE_DOWNLOADS_DIR)" install --app "$(APP)" --cpu "$(CPU)" \
		--install-dir "$(INSTALL_DIR)" --data-dir "$(DATA_DIR)"

generate-tokens:
	@$(MAKE) -C libs/design-tokens all

# Install the generated Zed theme by link and the generated Winc theme as a
# regular copy (Winc ignores symlinked themes). Customized themes are untouched.
install-design-tokens: generate-tokens
	@$(PYTHON) scripts/setup_symlinks.py --themes $(SETUP_SYMLINKS_ARGS)

check-design-tokens:
	@./scripts/gen-design-tokens.sh --check

.PHONY: test-commonui-sdk-smoke test-commonui-parity
test-commonui-parity: check-commonui-generated
	@$(MAKE) -C libs/common-qt test-all
	@$(MAKE) -C libs/common-qt-qml test

test-commonui-sdk-smoke:
	bash commonui-sdk/test-smoke.sh

test-eventcalendar:
	@bash scripts/ensure-eventcalendar-test-deps.sh "$(EVENTCALENDAR_PYTHON)"
	@node --test plasmoids/org.kde.plasma.eventcalendarfork/tests/*.test.js
	@$(EVENTCALENDAR_PYTHON) -m unittest discover -s plasmoids/org.kde.plasma.eventcalendarfork/tests -p '*_test.py' -v

test-eventcalendar-qml:
	@$(APP_MAKE) -C libs/common-qt-qml build-native NATIVE_BUILD_DIR="$(EVENTCALENDAR_NATIVE_BUILD_DIR)" NATIVE_BUILD_TESTING=OFF
	@set -eu; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -import "$(EVENTCALENDAR_NATIVE_BUILD_DIR)" -input plasmoids/org.kde.plasma.eventcalendarfork/tests -o -,txt

# Import the CommonUi QML module from this checkout for local widget tests.
test-plasmoids:
	@set -eu; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/com.user.devices-bottlenecks-alerts/tests -o -,txt; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/com.weather-widget/tests -o -,txt; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/org.commonui.diskusage/tests -o -,txt; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/com.user.mytoolbox-widget/tests -o -,txt; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/org.commonui.media/tests -o -,txt; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/org.commonui.psssnapshot/tests -o -,txt; \
	if command -v plasmoidviewer >/dev/null 2>&1 && command -v xvfb-run >/dev/null 2>&1; then \
		$(PYTHON) plasmoids/com.user.mytoolbox-widget/tests/rss_card_screenshot.py; \
		$(PYTHON) plasmoids/com.user.mytoolbox-widget/tests/twitch_row_regression.py; \
	else \
		echo "Skipping live MyToolbox regression tests (needs plasmoidviewer and xvfb-run)"; \
	fi

# Lint the shared CommonUi QML module and in-tree plasmoids, including the
# clickable-element cursor check, before qmllint.
lint-qml:
	@bash scripts/lint-qml.sh

# Print the shared superbuild's style plugin directory for
# scripts/check-commonui-style.sh instead of guessing the RAM-build layout.
print-commonui-style-dir:
	@printf '%s\n' '$(abspath $(if $(filter 0,$(RAM_BUILD)),$(REPO_ROOT)/dotfiles-apps/apps-build,$(call ram_build_dir,dotfiles-apps,apps-build)))/plugins/styles'

generate-repo-map:
	@$(PYTHON) scripts/gen-repo-map.py

check-repo-map:
	@$(PYTHON) scripts/gen-repo-map.py --check

generate-cmake-sources:
	@$(PYTHON) scripts/gen-cmake-sources.py

check-cmake-sources:
	@$(PYTHON) scripts/gen-cmake-sources.py --check

generate-cpp-json-fields:
	@$(PYTHON) scripts/gen-cpp-json-fields.py

check-cpp-json-fields:
	@$(PYTHON) scripts/gen-cpp-json-fields.py --check

generate-release-automation:
	@$(PYTHON) scripts/gen-release-automation.py

check-release-automation:
	@$(PYTHON) scripts/gen-release-automation.py --check

generate-dependency-graph:
	@$(PYTHON) scripts/gen-dependency-graph.py

check-dependency-graph:
	@$(PYTHON) scripts/gen-dependency-graph.py --check

# Every generated source, API contract, document and release-workflow block.
# Run this after changing a generator input; CI runs it before any build.
.PHONY: generate-commonui-qml generate-commonui-bindings generate-commonui check-commonui-generated
generate-commonui: generate-tokens generate-commonui-bindings generate-commonui-qml

generate-commonui-bindings:
	@$(PYTHON) libs/common-qt/scripts/gen_style_contract.py

generate-commonui-qml:
	@$(PYTHON) libs/common-qt-qml/scripts/gen_exports.py

check-commonui-generated:
	@$(PYTHON) libs/common-qt-qml/tests/snapshot_inventory.py
	@$(PYTHON) libs/common-qt/scripts/gen_style_contract.py --check
	@$(PYTHON) libs/common-qt-qml/scripts/gen_exports.py --check

generate-contract-revision:
	@bash scripts/contract-revision.sh --write

check-contract-revision:
	@bash scripts/contract-revision.sh --check

generate-commonui-docs:
	@$(MAKE) -C libs/common-qt docs PYTHON="$(PYTHON)"

generate-commonui-parity:
	@$(MAKE) -C libs/common-qt-qml generate-parity-matrix PYTHON="$(PYTHON)"

generate-watchlistd:
	@cd watchlistd && go generate ./...
	@$(MAKE) -C watchlistd generate-watchlist-userscript-api

generate-youtube-tracker-lib:
	@$(MAKE) -C watchers youtube-tracker-lib

check-youtube-tracker-lib:
	@cmp -s userscripts/libs/youtube-tracker.js watchers/chrome-media-extension/youtube_tracker_lib.js || { \
		echo "Chrome YouTube tracker library is stale; run: make generate-youtube-tracker-lib" >&2; exit 1; }

# Run in deterministic order (safe under make -j) before set-version/planning.
generate-pre-version:
	@$(MAKE) --no-print-directory generate-tokens
	@$(MAKE) --no-print-directory generate-commonui-bindings
	@$(MAKE) --no-print-directory generate-commonui-qml
	@$(MAKE) --no-print-directory generate-commonui-docs
	@$(MAKE) --no-print-directory generate-commonui-parity
	@$(MAKE) --no-print-directory generate-watchlistd
	@$(MAKE) --no-print-directory generate-youtube-tracker-lib
	@$(MAKE) --no-print-directory generate-cpp-json-fields
	@$(MAKE) --no-print-directory generate-contract-revision
	@$(MAKE) --no-print-directory generate-cmake-sources

# Manifest- and tree-derived outputs must run after set-version.
generate-post-version:
	@$(MAKE) --no-print-directory generate-release-automation
	@$(MAKE) --no-print-directory generate-dependency-graph
	@$(MAKE) --no-print-directory generate-repo-map

generate-all:
	@$(MAKE) --no-print-directory generate-pre-version
	@$(MAKE) --no-print-directory generate-post-version
	@$(PYTHON) libs/common-qt-qml/tests/snapshot_inventory.py

check-generated: check-commonui-generated check-cmake-sources check-cpp-json-fields check-release-automation check-design-tokens
	@$(MAKE) -C libs/common-qt check-docs
	@$(MAKE) -C libs/common-qt-qml check-parity-matrix
	@$(MAKE) -C watchlistd verify-codegen
	@$(MAKE) --no-print-directory check-youtube-tracker-lib

test-ram-build-dirs:
	@bash tests/shell/test-ram-build-dirs.sh

test-ram-build-budget:
	@bash tests/shell/test-ram-build-budget.sh

test-ctest-selection:
	@bash tests/shell/test-ctest-selection.sh

test-ram-build-reaper:
	@bash tests/shell/test-ram-build-reaper.sh

test-ram-build-units:
	@bash tests/shell/test-ram-build-units.sh

test-clean-ram:
	@bash tests/shell/test-clean-ram.sh

setup-ram-build-mounts:
	@sudo bash "$(APP_ROOT)/scripts/setup-ram-build-mounts.sh"

clean-ram:
	@if [ "$(RAM_BUILD)" = "0" ]; then \
		echo "RAM_BUILD=0: build trees live on disk, nothing to remove here"; \
	else \
		echo "=== Removing RAM build trees under $(RAM_BUILD_ROOT) ==="; \
		RAM_BUILD_ROOT="$(RAM_BUILD_ROOT)" REPO_ROOT="$(REPO_ROOT)" \
			bash "$(APP_ROOT)/scripts/clean-ram.sh"; \
	fi

test-contract-revision:
	@bash tests/shell/test-contract-revision.sh

test-git-tree-id:
	@bash tests/shell/test-git-tree-id.sh

test-desktop-contracts:
	@bash tests/shell/test-desktop-contracts.sh

test-install-binary:
	@bash tests/shell/test-install-binary.sh

test-install-idempotency:
	@bash tests/shell/test-install-idempotency.sh

test-desktop-database:
	@bash tests/shell/test-desktop-database.sh

test-app-update:
	@bash tests/shell/test-app-update.sh

test-build-api:
	@bash tests/shell/test-build-api.sh

test-pii-pre-push:
	@bash tests/shell/test-pii-pre-push.sh

test-version-stamp-prefix:
	@cmake -P tests/cmake/test_version_stamp_prefix.cmake

# All Python contract tests live under tests/python/ and pytest discovers them
# recursively (test_*.py / *_test.py). No hand-maintained file list.
PYTHON_TESTS_DIR := tests/python

.PHONY: test-python-contracts
test-python-contracts:
	@$(PYTHON) -s -m pytest -q $(PYTHON_TESTS_DIR)

test-app-integration: test-ram-build-dirs test-ram-build-budget test-ram-build-reaper \
	test-ram-build-units test-ctest-selection test-clean-ram test-contract-revision \
	test-git-tree-id test-desktop-contracts \
	test-install-binary test-install-idempotency test-desktop-database test-app-update \
	test-build-api test-pii-pre-push test-version-stamp-prefix test-python-contracts check-generated test-plasmoids test-eventcalendar test-eventcalendar-qml
