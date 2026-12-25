include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

# Built in the shared superbuild tree (see make/superbuild.mk): common-qt is
# compiled once for all apps instead of once per app tree.
BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := musicplayer
APP := $(BUILD_DIR)/musicplayer
QML_NATIVE_IMPORT_DIR ?=
QML_MODULE_IMPORT_DIR ?= $(APP_ROOT)/libs/common-qt-qml
QML_NATIVE_IMPORT_ARG := $(if $(QML_NATIVE_IMPORT_DIR),-import "$(QML_NATIVE_IMPORT_DIR)")
QML_MODULE_IMPORT_ARG := -import "$(QML_MODULE_IMPORT_DIR)"

.PHONY: all app clean run test install test-plasmoids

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
	$(MAKE) -C $(CURDIR) test-plasmoids

# QML has no CTest registration here: the widgets import the desktop's Plasma
# modules, so their pure helpers and package contract are tested directly.
test-plasmoids:
	@set -eu; \
	link=../plasmoids/common-ui; created=0; \
	if [ ! -e "$$link" ] && [ ! -L "$$link" ]; then ln -s ../libs/common-qt-qml/CommonUi "$$link"; created=1; fi; \
	trap 'if [ "$$created" = 1 ]; then unlink "$$link"; fi' EXIT; \
	bash ../scripts/run-isolated-cpp-test.sh env QT_QPA_PLATFORM=offscreen qmltestrunner $(QML_MODULE_IMPORT_ARG) $(QML_NATIVE_IMPORT_ARG) -input tests/qml -o -,txt; \
	python3 tests/check_plasmoids.py

install: app
	$(call install_binary,$(APP),$(HOME)/.local/bin/musicplayer,musicplayer)
	$(call install_symlink,musicplayer.desktop,$(HOME)/.local/share/applications/musicplayer.desktop)
	$(call install_symlink,musicplayer.svg,$(HOME)/.local/share/icons/hicolor/scalable/apps/musicplayer.svg)
	$(call install_symlink,scripts/spotify_bridge.py,$(HOME)/.local/share/musicplayer/spotify_bridge.py)
	$(call refresh_desktop_database)

clean:
	$(superbuild_clean)
