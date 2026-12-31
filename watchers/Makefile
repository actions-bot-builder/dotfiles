BIN ?= watchers
INSTALL_DIR ?= $(HOME)/.local/bin
SERVICE_DIR ?= $(HOME)/.config/systemd/user
IO_ACCOUNTING_SETUP := io-accounting-setup.sh
SPOTIFY_INSTALL := spotify/install.sh
SPOTIFY_MANAGE := spotify/manage.sh
SPOTIFY_LIBS := spotify/build-libs.sh

# watchers compiles in RAM locally via ram_cargo_target_dir; with RAM_BUILD=0 it
# builds on disk into target/.
include ../make/ram-build.mk

CARGO_TARGET_DIR := $(call ram_cargo_target_dir,watchers)
ifneq ($(CARGO_TARGET_DIR),)
export CARGO_TARGET_DIR
endif

# The startup update check compares installed and published release versions
# rather than source commits, so unreleased main commits do not disable a
# release. Local builds default to the development channel and skip GitHub.
RUST_VERSION_SCOPES := . ../libs/rust-common
GIT_COMMIT_BASE := $(shell git -C "$(CURDIR)" log -1 --format=%H -- $(RUST_VERSION_SCOPES) 2>/dev/null || echo "unknown")
GIT_DIRTY := $(shell { git -C "$(CURDIR)" diff --quiet HEAD -- $(RUST_VERSION_SCOPES) 2>/dev/null && test -z "$$(git -C "$(CURDIR)" ls-files --others --exclude-standard -- $(RUST_VERSION_SCOPES))"; } || printf -- '-dirty')
GIT_COMMIT := $(GIT_COMMIT_BASE)$(GIT_DIRTY)
GIT_BRANCH := $(shell git -C "$(CURDIR)" rev-parse --abbrev-ref HEAD 2>/dev/null || echo "unknown")
ifeq ($(GIT_BRANCH),HEAD)
GIT_BRANCH := $(or $(GITHUB_REF_NAME),HEAD)
endif
RELEASE_MANIFEST := $(abspath ../release-components.json)
COMPONENT_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
APP_VERSION := $(shell python3 "$(COMPONENT_DIR)/../scripts/manifest-version.py" --manifest "$(RELEASE_MANIFEST)" --app watchers 2>/dev/null)
APP_BUILD_CHANNEL ?= development
export COMMONUI_BUILD_INFO_VERSION := $(APP_VERSION)
export COMMONUI_BUILD_INFO_COMMIT := $(GIT_COMMIT)
export COMMONUI_BUILD_INFO_BRANCH := $(GIT_BRANCH)
export COMMONUI_BUILD_INFO_CHANNEL := $(APP_BUILD_CHANNEL)
RELEASE_DIR := $(if $(CARGO_TARGET_DIR),$(CARGO_TARGET_DIR),target)$(if $(CARGO_BUILD_TARGET),/$(CARGO_BUILD_TARGET))/release
NODE ?= node
APP_DATA_DIR ?= $(or $(XDG_DATA_HOME),$(HOME)/.local/share)
COMPLETION_DIR ?= $(APP_DATA_DIR)/bash-completion/completions
USERSCRIPTS_BUILD_DIR := $(RELEASE_DIR)/userscripts
USERSCRIPTS_ARCHIVE := $(RELEASE_DIR)/watchers-userscripts.zip
RUST_FEATURES := $(if $(filter 1 true yes on,$(DEV)),--features dev-build,)

.PHONY: all test test-extension test-userscripts build build-userscripts install install-completion link-spotify install-spotify spotify-libs youtube-tracker-lib spotify-setup spotify-apply spotify-doctor spotify-uninstall clean install-io-accounting

all: test build

test:
	$(MAKE) -C ../libs/rust-common test
	$(MAKE) test-extension
	cargo test

test-extension: youtube-tracker-lib
	@find chrome-media-extension spotify -type f -name '*.js' -exec node --check {} \;
	node --test --test-reporter=dot tests/*_test.cjs
	@node --test --test-reporter=dot ../userscripts/tests/*.test.mjs

test-userscripts:
	cargo test --locked --bins userscripts
	cargo test --locked --test userscripts_delivery

build: build-userscripts
	cargo build --release $(RUST_FEATURES) --bin $(BIN)
	@# cargo writes the binary only when it changed, but strip rewrites whatever
	@# it is given: stripping an already-stripped 5 MB binary on every install is
	@# pure disk churn. The stamp records the strip, so it runs once per new build.
	@set -eu; stamp="$(RELEASE_DIR)/$(BIN).stripped"; \
	if [ ! -f "$$stamp" ] || [ "$(RELEASE_DIR)/$(BIN)" -nt "$$stamp" ]; then \
		strip --strip-all "$(RELEASE_DIR)/$(BIN)" 2>/dev/null || true; \
		touch "$$stamp"; \
	fi
	@set -eu; tmp="$$(mktemp "$(RELEASE_DIR)/.$(BIN).bash.XXXXXX")"; \
	trap 'rm -f "$$tmp"' EXIT; \
	"$(RELEASE_DIR)/$(BIN)" completion bash > "$$tmp"; \
	if [ -f "$(RELEASE_DIR)/$(BIN).bash" ] && cmp -s "$$tmp" "$(RELEASE_DIR)/$(BIN).bash"; then :; \
	else chmod 644 "$$tmp"; mv -fT "$$tmp" "$(RELEASE_DIR)/$(BIN).bash"; fi
	@echo "Optimized binary ready at: $(RELEASE_DIR)/$(BIN)"
	@ls -lh $(RELEASE_DIR)/$(BIN)

build-userscripts:
	$(NODE) ../userscripts/build.mjs "$(USERSCRIPTS_BUILD_DIR)"
	python3 scripts/bundle_userscripts.py --source "$(USERSCRIPTS_BUILD_DIR)" --output "$(USERSCRIPTS_ARCHIVE)"

# Installing the daemon runs the suite first: a binary that fails its tests
# must not replace the one systemd is running.
install: test build install-completion
	$(call install_sync_gate)
	$(call install_binary,$(RELEASE_DIR)/$(BIN),$(INSTALL_DIR)/$(BIN),,$(call mark_user_unit_changed,$(BIN).service))
	$(call install_symlink,$(BIN).service,$(SERVICE_DIR)/$(BIN).service)
	$(call install_symlink,$(BIN).desktop,$(HOME)/.local/share/applications/$(BIN).desktop)
	$(call install_symlink,$(BIN).notifyrc,$(APP_DATA_DIR)/knotifications6/$(BIN).notifyrc)
	$(call install_symlink,water-bottle.svg,$(APP_DATA_DIR)/watchers/water-bottle.svg)
	@set -eu; \
		dest="$(APP_DATA_DIR)/watchers/userscripts"; \
		mkdir -p "$$dest"; \
		for bundle in "$(USERSCRIPTS_BUILD_DIR)"/*.user.js; do \
			[ -e "$$bundle" ] || continue; \
			install -Dm644 "$$bundle" "$$dest/$$(basename "$$bundle")"; \
		done; \
		for installed in "$$dest"/*.user.js; do \
			[ -e "$$installed" ] || [ -L "$$installed" ] || continue; \
			name="$$(basename "$$installed")"; \
			if [ ! -e "$(USERSCRIPTS_BUILD_DIR)/$$name" ]; then \
				rm -f -- "$$installed"; \
			fi; \
		done
	$(call reconcile_user_unit,$(BIN).service)
	$(call refresh_desktop_database)
	@echo "Installed $(BIN) to $(INSTALL_DIR)/$(BIN)"

# Install the bash completion script generated from the built binary.
install-completion: build
	@set -eu; \
	mkdir -p "$(COMPLETION_DIR)"; \
	tmp="$$(mktemp "$(COMPLETION_DIR)/.$(BIN).XXXXXX")"; \
	trap 'rm -f "$$tmp"' EXIT; \
	install -m 644 "$(RELEASE_DIR)/$(BIN).bash" "$$tmp"; \
	if [ -f "$(COMPLETION_DIR)/$(BIN)" ] && cmp -s "$$tmp" "$(COMPLETION_DIR)/$(BIN)"; then \
		echo "  $(BIN) completion: unchanged"; \
	else \
		mv -fT "$$tmp" "$(COMPLETION_DIR)/$(BIN)"; \
		echo "  $(BIN) completion: installed"; \
	fi

# Vendor the shared userscripts library into the custom app and the extension.
# watchers/tests/spotify_libs_test.cjs fails when the copies drift.
spotify-libs:
	@bash $(SPOTIFY_LIBS)

# Vendor the canonical userscripts tracker library into the extension.
youtube-tracker-lib:
	@set -eu; source="../userscripts/libs/youtube-tracker.js"; target="chrome-media-extension/youtube_tracker_lib.js"; \
	if cmp -s "$$source" "$$target"; then echo "YouTube tracker library: unchanged"; \
	else cp "$$source" "$$target"; echo "YouTube tracker library: updated"; fi

# Link the source files only. This target does not apply the patched Spotify
# client; use install-spotify when the client needs setup or recovery.
link-spotify: spotify-libs
	@bash $(SPOTIFY_INSTALL)

# Full idempotent setup: restore Spicetify, apply SpotX, take a fresh backup,
# enable/apply Watchers and verify. spotify-setup remains a compatibility alias.
install-spotify: spotify-libs
	@bash $(SPOTIFY_MANAGE) setup

spotify-setup: install-spotify

# Re-apply after editing the app or the extension: Spicetify copies both into
# /opt/spotify/Apps/xpui at apply time, so source edits alone change nothing.
spotify-apply: spotify-libs
	@bash $(SPOTIFY_MANAGE) apply

# Read-only health check: writability, backup, enabled entries, symlinks, bundle
# freshness and the local Watchers endpoint. Prints the fix for each failure.
spotify-doctor:
	@bash $(SPOTIFY_MANAGE) doctor

# Disable both entries, remove the symlinks and re-apply.
spotify-uninstall:
	@bash $(SPOTIFY_MANAGE) uninstall

# Enable IO accounting in the current user manager after the system defaults
# have been installed with `sudo bash io-accounting-setup.sh --system`.
install-io-accounting:
	@bash $(IO_ACCOUNTING_SETUP)

clean:
	cargo clean
	@rm -rf target
