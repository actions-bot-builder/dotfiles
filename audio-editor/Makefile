CXX ?= clang++
CMAKE ?= cmake

include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := audioeditor
APP := $(BUILD_DIR)/audioeditor

.PHONY: all app clean run test test-ui test-timeline test-project install

all: app

app:
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_APP_TARGET))

run: all
	$(APP)

test:
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))
	$(call ctest_run)

test-ui:
	$(MAKE) test-matching R='^audioeditor-ui-test$$'

test-timeline:
	$(MAKE) test-matching R='^audioeditor-timeline-test$$'

test-project:
	$(MAKE) test-matching R='^audioeditor-project-test$$'

install: app
	$(call install_binary,$(APP),$(HOME)/.local/bin/audioeditor,audioeditor)
	$(call install_symlink,audioeditor.desktop,$(HOME)/.local/share/applications/audioeditor.desktop)
	$(call install_symlink,audioeditor.svg,$(HOME)/.local/share/icons/hicolor/scalable/apps/audioeditor.svg)
	$(call install_symlink,audioeditor-mue.xml,$(HOME)/.local/share/mime/packages/audioeditor-mue.xml)
	$(call refresh_desktop_database)

clean:
	$(superbuild_clean)

