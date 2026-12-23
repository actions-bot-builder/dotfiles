CXX ?= g++
CMAKE ?= cmake

include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

# Built in the shared superbuild tree (see make/superbuild.mk): common-qt is
# compiled once for all apps instead of once per app tree.
BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := pie_menu
APP := $(BUILD_DIR)/pie_menu

.PHONY: all app clean run test build install generate-ringtone

all: build

# The app binary alone, for `make install` and `make run`. The shared tree is
# configured with test targets off, so nothing here compiles a test executable.
app:
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_APP_TARGET))

build: app
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))

run: build
	PIE_MENU_RINGTONE="$(abspath assets/ringtone.wav)" $(APP)

generate-ringtone:
	python3 scripts/generate_ringtone.py

# Build and run this app's configuration and media menu tests.
test:
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))
	$(call ctest_run,-R "^pie_menu-(media-)?tests$$")

install: app
	$(call install_binary,$(APP),$(HOME)/.local/bin/pie_menu,pie_menu)
	$(call install_symlink,assets/ringtone.wav,$(HOME)/.local/share/pie_menu/ringtone.wav)
	$(call install_symlink,pie-menu.desktop,$(HOME)/.local/share/applications/pie-menu.desktop)
	$(call install_symlink,pie-menu.png,$(HOME)/.local/share/icons/hicolor/scalable/apps/pie-menu.png)
	$(call refresh_desktop_database)

clean:
	$(superbuild_clean)
