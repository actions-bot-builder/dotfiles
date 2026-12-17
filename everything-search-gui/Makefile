CXX ?= g++
CMAKE ?= cmake

include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

# Built in the shared superbuild tree (see make/superbuild.mk): common-qt is
# compiled once for all apps instead of once per app tree.
BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := everything-search
APP := $(BUILD_DIR)/everything-search
RUST_ROOT := $(CURDIR)/../everything-search
INSTALLDIR ?= $(HOME)/.local/bin
DESKTOPDIR ?= $(HOME)/.local/share/applications
SYSTEMDUSERDIR ?= $(HOME)/.config/systemd/user

# The Rust core is a dependency of the app in CMake, which runs cargo through
# the CARGO_TARGET_DIR this tree exports, so exactly one owner drives cargo.
# The location below is read only for the progress message.
RUST_TARGET_DIR := $(or $(CARGO_TARGET_DIR),$(RUST_ROOT)/target)

.PHONY: all app clean run test install rust-core

all: app

# The app binary alone, for `make install` and `make run`. The shared tree is
# configured with test targets off, so nothing here compiles or links a test
# executable; `make test` reconfigures the same tree with them on. Cargo is
# invoked by the app's own build rule, only when the crate changed.
app:
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_APP_TARGET))

# The crate alone: everything_search_core is an imported library with a build
# rule, so this rebuilds the Rust archive and none of the C++ side.
rust-core:
	@echo "=== Building Rust search core: $(RUST_TARGET_DIR)/x86_64-unknown-linux-gnu/release/libeverything_search_core.a ==="
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG))
	$(call superbuild_build,cargo-build-rust-core)

run: all
	$(APP)

test:
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))
	$(call ctest_run)

install: app
	$(call install_binary,$(APP),$(INSTALLDIR)/everything-search,everything-search)
	$(call install_symlink,everything-search.desktop,$(DESKTOPDIR)/everything-search.desktop)
	$(call install_symlink,everything-search.png,$(HOME)/.local/share/icons/hicolor/scalable/apps/everything-search.png)
	$(call install_symlink,$(RUST_ROOT)/everything-search-hdd-indexer.service,$(SYSTEMDUSERDIR)/everything-search-hdd-indexer.service)
	$(call install_symlink,$(RUST_ROOT)/everything-search-hdd-indexer.timer,$(SYSTEMDUSERDIR)/everything-search-hdd-indexer.timer)
	$(call reconcile_user_unit,everything-search-hdd-indexer.timer,everything-search-hdd-indexer.service)
	$(call refresh_desktop_database,$(DESKTOPDIR))

clean:
	@if [ -n "$(CARGO_TARGET_DIR)" ]; then rm -rf "$(CARGO_TARGET_DIR)"; fi
	$(superbuild_clean)
