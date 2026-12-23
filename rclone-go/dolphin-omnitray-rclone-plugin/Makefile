.PHONY: all build build-plugin configure install install-user install-user-if-registered install-system install-root uninstall uninstall-user uninstall-system reinstall debug debug-dolphin debug-logs clean test

LOG       := /tmp/dolphin-omnitray-rclone-debug.log
# System prefix requires sudo; user prefix does not.
SYSTEM_PREFIX := /usr
USER_PREFIX := $(HOME)/.local

include ../../make/ram-build.mk

# Same RAM policy as every other native app. A cache that exists is still
# reconfigured on every target: this tree records absolute sonames of Qt/KF6, so
# a system upgrade leaves it linking library versions that no longer exist unless
# cmake runs again. Configuring is a fraction of a second and finds nothing to
# do when the toolchain is unchanged.
ifeq ($(RAM_BUILD),0)
  # An on-disk tree belongs beside the app, not under a relative path the app's
  # own cwd would nest ("./dolphin-omnitray-rclone-plugin/build").
  BUILD_DIR := $(CURDIR)/build
else
  BUILD_DIR := $(call ram_build_dir,dolphin-omnitray-rclone-plugin,build)
endif

# The session can register the user plugin directory through environment.d.
PLUGIN_NAME := overlayiconomnitrayrcloneplugin
LINK_PLUGIN_NAME := rclonelinkactionplugin
SYSTEM_PLUGIN_DIR := $(SYSTEM_PREFIX)/lib/qt6/plugins/kf6/overlayicon
SYSTEM_LINK_PLUGIN_DIR := $(SYSTEM_PREFIX)/lib/qt6/plugins/kf6/kfileitemaction
USER_QT_PLUGIN_DIR := $(USER_PREFIX)/lib/qt6/plugins
USER_PLUGIN_DIR := $(USER_QT_PLUGIN_DIR)/kf6/overlayicon
USER_LINK_PLUGIN_DIR := $(USER_QT_PLUGIN_DIR)/kf6/kfileitemaction
USER_QT_PLUGIN_REGISTERED := $(filter $(USER_QT_PLUGIN_DIR),$(patsubst %/,%,$(subst :, ,$(QT_PLUGIN_PATH))))
USER_ICON_DIR := $(USER_PREFIX)/share/icons/hicolor/scalable/emblems
EMBLEMS := $(sort $(wildcard emblems/*.svg))

all: build

configure:
	$(call cmake_configure,$(BUILD_DIR),$(CURDIR),-DBUILD_TESTING=ON)

test: configure
	@echo "Running unit tests..."
	cmake --build "$(BUILD_DIR)" --parallel $(BUILD_JOBS)
	ctest --test-dir "$(BUILD_DIR)" --output-on-failure $(TEST_ARGS) $(ARGS)

# The default build compiles the two plugins, never the test executables: the
# tree is shared by install and test, and installing should not pay for tests.
build: build-plugin

build-plugin: configure
	cmake --build "$(BUILD_DIR)" --parallel $(BUILD_JOBS) --target $(PLUGIN_NAME) $(LINK_PLUGIN_NAME)

# Install the already-built plugin into /usr without elevating. The caller must
# build as the checkout owner first, then invoke this target as root.
install-root:
	cmake --install $(BUILD_DIR) --prefix $(SYSTEM_PREFIX)
	gtk-update-icon-cache "$(DESTDIR)$(SYSTEM_PREFIX)/share/icons/hicolor" 2>/dev/null || true

# Explicit system-wide installation (requires sudo).
install-system: build-plugin
	sudo cmake --install $(BUILD_DIR) --prefix $(SYSTEM_PREFIX)
	sudo gtk-update-icon-cache /usr/share/icons/hicolor 2>/dev/null || true
	@# Guard: warn about other overlayicon*.so files in the system dir that are not
	@# this plugin — they may be stale copies from a rename/refactor that Dolphin
	@# will keep loading alongside the current one, causing confusing behaviour.
	@stale=$$(ls $(SYSTEM_PLUGIN_DIR)/overlayicon*.so 2>/dev/null \
		| grep -v '$(PLUGIN_NAME)\.so$$'); \
	 if [ -n "$$stale" ]; then \
	   echo ""; \
	   echo "WARNING: unexpected plugin(s) found in $(SYSTEM_PLUGIN_DIR):"; \
	   echo "$$stale"; \
	   echo "These may be stale copies. Remove with:"; \
	   echo "  sudo rm -f $$stale"; \
	 fi
	@stale=$$(ls $(SYSTEM_LINK_PLUGIN_DIR)/rclonelinkactionplugin*.so 2>/dev/null \
		| grep -v '$(LINK_PLUGIN_NAME)\.so$$'); \
	 if [ -n "$$stale" ]; then \
	   echo "WARNING: unexpected Dolphin link-action plugin(s) found in $(SYSTEM_LINK_PLUGIN_DIR):"; \
	   echo "$$stale"; \
	 fi
	@echo ""
	@if [ -n "$(USER_QT_PLUGIN_REGISTERED)" ]; then \
	  echo "Qt also searches $(USER_QT_PLUGIN_DIR). Use 'make install' to update the plugin for this session."; \
	fi
	@echo "Installed system-wide. Restart Dolphin:"
	@echo "  kquitapp6 dolphin; dolphin &"

# Copy the module atomically, since Dolphin can still have the old inode mapped.
# User installs never need to open a system install's CMake manifest.
install-user: build-plugin
	$(call install_binary,$(BUILD_DIR)/bin/$(PLUGIN_NAME).so,$(DESTDIR)$(USER_PLUGIN_DIR)/$(PLUGIN_NAME).so)
	$(call install_binary,$(BUILD_DIR)/bin/$(LINK_PLUGIN_NAME).so,$(DESTDIR)$(USER_LINK_PLUGIN_DIR)/$(LINK_PLUGIN_NAME).so)
	@mkdir -p "$(DESTDIR)$(USER_ICON_DIR)"
	@for emblem in $(EMBLEMS); do \
	  source="$(CURDIR)/$$emblem"; \
	  target="$(DESTDIR)$(USER_ICON_DIR)/$${emblem##*/}"; \
	  if [ "$$(readlink "$$target")" != "$$source" ]; then ln -sfnT "$$source" "$$target" || exit; fi; \
	  if [ "$(DEV_ENABLED)" = 1 ]; then \
	    python3 "$(APP_ROOT)/scripts/dev_manifest.py" --manifest "$(DEV_MANIFEST)" record "$$target"; \
	  fi; \
	done
	gtk-update-icon-cache "$(DESTDIR)$(USER_PREFIX)/share/icons/hicolor" 2>/dev/null || true
	@if [ -z "$(USER_QT_PLUGIN_REGISTERED)" ]; then \
	  echo "Register $(USER_QT_PLUGIN_DIR) in QT_PLUGIN_PATH for Dolphin to load the user installation."; \
	fi

install: $(if $(USER_QT_PLUGIN_REGISTERED),install-user,install-system)

# User setup can update the active copy without falling back to sudo.
install-user-if-registered: $(if $(USER_QT_PLUGIN_REGISTERED),install-user)

uninstall: uninstall-user

# Run Dolphin with plugin debug output to verify the plugin loads and works.
# Restart + install first, then pipe output to LOG and filter on stdout.
debug-dolphin: install
	@kquitapp6 dolphin 2>/dev/null || pkill dolphin 2>/dev/null || true; sleep 1
	@echo "Logging to $(LOG) — showing omnitray/overlayicon/plugin.loader lines"
	QT_DEBUG_PLUGINS=1 \
	  QT_LOGGING_RULES="kf.coreaddons.debug=true;qt.core.plugin.loader.debug=true" \
	  dolphin 2>&1 | tee $(LOG) | grep --line-buffered -i "omnitray\|overlayicon\|plugin.loader"

# Tail the debug log written by a previous debug-dolphin run.
debug-logs:
	tail -f $(LOG)

# Alias kept for muscle memory.
debug: debug-dolphin

# Rebuild, install for the session, and restart Dolphin in one step.
reinstall: install
	@kquitapp6 dolphin 2>/dev/null || pkill dolphin 2>/dev/null || true
	@sleep 1
	@dolphin &
	@echo "Dolphin restarted."

clean:
	rm -rf $(BUILD_DIR)
	rm -f $(LOG)
