CMAKE ?= cmake

include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

# Built in the shared superbuild tree (see make/superbuild.mk): common-qt is
# compiled once for all apps instead of once per app tree.
BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := osd-overlay
APP := $(BUILD_DIR)/osd-overlay

.PHONY: all app build test install clean

all: build

# The app binary alone, for `make install`. The shared tree is configured with
# test targets off, so nothing here compiles or links a test executable;
# `make test` reconfigures the same tree with them on.
app:
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_APP_TARGET))

build: app
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))

test:
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))
	$(call ctest_run)

install: app
	@test -x $(APP) || { \
		echo "$(APP) was not built: LayerShellQt is missing (package 'layer-shell-qt' on Arch, 'liblayershellqtinterface-dev' on Debian/Ubuntu)" >&2; \
		exit 1; \
	}
	$(call install_binary,$(APP),$(HOME)/.local/bin/osd-overlay,osd-overlay)

clean:
	$(superbuild_clean)
