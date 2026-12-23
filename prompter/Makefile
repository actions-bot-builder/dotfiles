CXX ?= clang++
CMAKE ?= cmake

include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := prompter
APP := $(BUILD_DIR)/prompter

.PHONY: all app clean run test install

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

install: app
	$(call install_binary,$(APP),$(HOME)/.local/bin/prompter,prompter)
	$(call install_symlink,llm-prompter.desktop,$(HOME)/.local/share/applications/llm-prompter.desktop)
	$(call install_symlink,ai.svg,$(HOME)/.local/share/icons/hicolor/scalable/apps/ai.svg)
	$(call install_symlink,aistudio_schema.json,$(HOME)/.local/share/prompter/aistudio_schema.json)
	$(call refresh_desktop_database)

clean:
	$(superbuild_clean)
