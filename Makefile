PYTHON ?= python3
EVENTCALENDAR_PYTHON ?= $(PYTHON)
APP ?=
CPU ?= native
BASE ?=
HEAD ?= WORKTREE
PLAN_FORMAT ?= text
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
.PHONY: help list build run test version release-plan release-build release-test install-release download-release generate-tokens generate-repo-map check-repo-map \
	run-commonui-installer install-commonui-installer install-commonui-sdk \
	install-plasmoids install-symlinks setup-ram-build-mounts clean-ram \
	install-design-tokens check-design-tokens test-eventcalendar test-eventcalendar-qml test-plasmoids \
	test-ram-build-dirs test-ram-build-budget test-ram-build-reaper test-ram-build-units \
	test-ctest-selection test-clean-ram \
	test-contract-revision test-git-tree-id test-desktop-contracts test-version-stamp-prefix \
	test-install-binary test-install-idempotency test-desktop-database test-app-update \
	test-build-api test-python-contracts test-app-integration test-api-sanity

help:
	@printf '%s\n' \
		'$(APP_MAKE) list' \
		'$(APP_MAKE) build APP=<component> [CPU=native|intel13|intel11|amd5700u]' \
		'$(APP_MAKE) run APP=<executable-app> [CPU=...] [ARGS="--help"]' \
		'$(APP_MAKE) test [APP=<component>] [CPU=...]' \
		'$(APP_MAKE) version APP=<component> [VERSION=v0.0.N]' \
		'$(APP_MAKE) release-plan BASE=<git-ref> [HEAD=<git-ref>] [PLAN_FORMAT=json]' \
		'$(APP_MAKE) release-build BASE=<git-ref> CPU=<matrix-target>' \
		'$(APP_MAKE) release-test BASE=<git-ref> CPU=<matrix-target>' \
		'$(APP_MAKE) install-release APP=<component> CPU=<matrix-target> [RELEASE_REPO=owner/repo]' \
		'$(APP_MAKE) run-commonui-installer' \
		'$(APP_MAKE) install-commonui-installer' \
		'$(APP_MAKE) install-commonui-sdk' \
		'$(APP_MAKE) install-plasmoids' \
		'$(APP_MAKE) test-plasmoids' \
		'$(APP_MAKE) generate-tokens' \
		'$(APP_MAKE) install-design-tokens' \
		'$(APP_MAKE) check-design-tokens' \
		'$(APP_MAKE) test-eventcalendar [EVENTCALENDAR_PYTHON=<python>]' \
		'$(APP_MAKE) test-eventcalendar-qml' \
		'$(APP_MAKE) install-symlinks' \
		'$(APP_MAKE) setup-ram-build-mounts' \
		'$(APP_MAKE) clean-ram'

run-commonui-installer:
	@PYTHONPATH=installer $(PYTHON) -m commonui_installer.main

# Install app-owned runtime links from this checkout. The setup script plans
# every link before changing anything and refuses to overwrite non-symlinks;
# --plasmoids limits it to Plasma widgets and their common-ui links.
install-symlinks:
	@$(PYTHON) scripts/setup_symlinks.py $(SETUP_SYMLINKS_ARGS)

install-plasmoids:
	@$(PYTHON) scripts/setup_symlinks.py --plasmoids $(SETUP_SYMLINKS_ARGS)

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
	@PYTHONPATH=installer $(PYTHON) -m commonui_installer.self_update --latest

list:
	@$(PYTHON) $(APP_TOOL) list

build:
	@test -n "$(APP)" || { echo 'Set APP=<component>; see $(APP_MAKE) list' >&2; exit 2; }
	@$(PYTHON) $(APP_TOOL) build --app "$(APP)" --cpu "$(CPU)"

run:
	@test -n "$(APP)" || { echo 'Set APP=<component>; see $(APP_MAKE) list' >&2; exit 2; }
	@$(PYTHON) $(APP_TOOL) run --app "$(APP)" --cpu "$(CPU)" --cwd "$(RUN_CWD)" -- $(ARGS)

test:
	@if [ -n "$(APP)" ]; then \
		$(PYTHON) $(APP_TOOL) test --app "$(APP)" --cpu "$(CPU)"; \
	else \
		$(PYTHON) $(APP_TOOL) test-all --cpu "$(CPU)"; \
	fi

version:
	@test -n "$(APP)" || { echo 'Set APP=<component>' >&2; exit 2; }
	@$(PYTHON) $(APP_TOOL) set-version --app "$(APP)" $(if $(VERSION),--version "$(VERSION)")

release-plan:
	@test -n "$(BASE)" || { echo 'Set BASE=<git-ref>' >&2; exit 2; }
	@$(PYTHON) $(APP_TOOL) plan --base "$(BASE)" --head "$(HEAD)" --format "$(PLAN_FORMAT)"

release-build:
	@test -n "$(BASE)" || { echo 'Set BASE=<git-ref>' >&2; exit 2; }
	@$(PYTHON) $(APP_TOOL) build-selected --base "$(BASE)" --head "$(HEAD)" --cpu "$(CPU)" $(if $(COMPONENTS_JSON),--components-json '$(COMPONENTS_JSON)')

release-test:
	@test -n "$(BASE)" || { echo 'Set BASE=<git-ref>' >&2; exit 2; }
	@$(PYTHON) $(APP_TOOL) test-selected --base "$(BASE)" --head "$(HEAD)" --cpu "$(CPU)"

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

# Install the generated Zed theme by link. Existing identical generated copies
# are upgraded safely; customized themes are left untouched.
install-design-tokens: generate-tokens
	@$(PYTHON) scripts/setup_symlinks.py --themes $(SETUP_SYMLINKS_ARGS)

check-design-tokens:
	@./scripts/gen-design-tokens.sh --check

test-eventcalendar:
	@node --test plasmoids/org.kde.plasma.eventcalendarfork/tests/*.test.js
	@$(EVENTCALENDAR_PYTHON) -m unittest discover -s plasmoids/org.kde.plasma.eventcalendarfork/tests -p '*_test.py' -v

test-eventcalendar-qml:
	@$(APP_MAKE) -C libs/common-qt-qml build-native NATIVE_BUILD_DIR="$(EVENTCALENDAR_NATIVE_BUILD_DIR)" NATIVE_BUILD_TESTING=OFF
	@set -eu; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -import "$(EVENTCALENDAR_NATIVE_BUILD_DIR)" -input plasmoids/org.kde.plasma.eventcalendarfork/tests -o -,txt

# Import the CommonUi QML module from this checkout for local widget tests.
test-plasmoids:
	@set -eu; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/com.user.bottleneck-widget/tests -o -,txt; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/org.commonui.diskusage/tests -o -,txt; \
	QT_QPA_PLATFORM=offscreen qmltestrunner -import libs/common-qt-qml -input plasmoids/com.user.mytoolbox-widget/tests -o -,txt

generate-repo-map:
	@$(PYTHON) scripts/gen-repo-map.py

check-repo-map:
	@$(PYTHON) scripts/gen-repo-map.py --check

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

test-version-stamp-prefix:
	@cmake -P tests/cmake/test_version_stamp_prefix.cmake

test-python-contracts:
	@$(PYTHON) -s -m pytest -q \
		tests/python/test_app_layout.py \
		tests/python/test_build_info.py \
		tests/python/test_app_release_install_api.py \
		tests/python/test_app_release_plan.py \
		tests/python/test_api_sanity_checks.py \
		tests/python/test_dotfiles_sync_gate.py \
		tests/python/test_license_notices_go.py \
		tests/python/test_license_notices_node.py \
		tests/python/test_license_notices_rust.py \
		tests/python/test_release_workflow.py \
		tests/python/test_gen_cpp_json_fields.py \
		tests/python/test_gen_repo_map.py \
		tests/python/test_mytoolbox_plasmoid_contract.py \
		tests/python/test_plasmoid_theme_contract.py \
		tests/python/test_openapi_postprocessor.py \
		tests/python/test_apps_plasma_metadata.py \
		tests/python/test_setup_symlinks.py \
		tests/python/test_watchlist_api_contract.py

test-app-integration: test-ram-build-dirs test-ram-build-budget test-ram-build-reaper \
	test-ram-build-units test-ctest-selection test-clean-ram test-contract-revision \
	test-git-tree-id test-desktop-contracts \
	test-install-binary test-install-idempotency test-desktop-database test-app-update \
	test-build-api test-version-stamp-prefix test-python-contracts test-plasmoids check-design-tokens test-eventcalendar test-eventcalendar-qml
