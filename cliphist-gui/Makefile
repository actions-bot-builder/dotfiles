CXX ?= clang++
CMAKE ?= cmake

include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

# Built in the shared superbuild tree (see make/superbuild.mk): common-qt is
# compiled once for all apps instead of once per app tree.
BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := cliphist-gui
APP := $(BUILD_DIR)/cliphist-gui

.PHONY: all app clean run test install

all: app

# The app binary alone, for `make install` and `make run`. The shared tree is
# configured with test targets off, so nothing here compiles or links a test
# executable; `make test` reconfigures the same tree with them on.
app:
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_APP_TARGET))

run: all
	$(APP)

test:
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))
	$(call ctest_run)

install: app
	$(call install_binary,$(APP),$(HOME)/.local/bin/cliphist-gui,cliphist-gui)
	$(call install_symlink,cliphist-gui.desktop,$(HOME)/.local/share/applications/cliphist-gui.desktop)
	$(call install_symlink,cliphist-gui.svg,$(HOME)/.local/share/icons/hicolor/scalable/apps/cliphist-gui.svg)
	$(call refresh_desktop_database)

clean:
	$(superbuild_clean)
