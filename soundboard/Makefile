CXX ?= g++
CMAKE ?= cmake

include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

# Built in the shared superbuild tree (see make/superbuild.mk): common-qt is
# compiled once for all apps instead of once per app tree, and this app links
# the library instead of recompiling the style, theme and JSON sources it uses.
BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := midi-soundboard midi-soundboard-router
APP := $(BUILD_DIR)/midi-soundboard

.PHONY: all app clean run test install

all: app

# Both programs the install ships. The shared tree is configured with test
# targets off, so nothing here compiles or links a test executable; `make test`
# reconfigures the same tree with them on.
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
	$(call install_binary,$(BUILD_DIR)/midi-soundboard,$(HOME)/.local/bin/midi-soundboard,midi-soundboard midi-soundboard-router)
	$(call install_binary,$(BUILD_DIR)/midi-soundboard-router,$(HOME)/.local/bin/midi-soundboard-router,midi-soundboard-router)
	$(call install_symlink,midi-soundboard.desktop,$(HOME)/.local/share/applications/midi-soundboard.desktop)
	$(call install_symlink,midi-soundboard.svg,$(HOME)/.local/share/icons/hicolor/scalable/apps/midi-soundboard.svg)
	$(call refresh_desktop_database)

clean:
	$(superbuild_clean)
