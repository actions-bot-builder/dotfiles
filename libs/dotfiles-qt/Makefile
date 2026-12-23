CXX ?= clang++
CMAKE ?= cmake

include ../../make/ram-build.mk
include ../../make/superbuild.mk
include ../../make/ctest-selection.mk

BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := dotfiles-qt

.PHONY: all clean test

all:
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_APP_TARGET))

test:
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,dotfiles-qt-tests)
	$(call ctest_run,--no-tests=error)

clean:
	$(superbuild_clean)
