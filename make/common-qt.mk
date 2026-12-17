include ../../make/ram-build.mk
include ../../make/superbuild.mk

# The library and its suites build in the shared superbuild tree (see
# make/superbuild.mk): those are the same `common-qt-*` targets every app links
# and the same cases `make test-cpp` runs, so a tree of this directory's own
# compiled every common-qt source a second time -- and did it on the SSD even on
# the machines whose C++ trees belong in RAM.
#
# Only the Shiboken targets need a tree of their own: they are configured with
# the Python bindings on, which the shared tree carries only for an install.
ifeq ($(RAM_BUILD),0)
  PYTHON_BUILD_DIR ?= $(CURDIR)/build/python
else
  PYTHON_BUILD_DIR ?= $(RAM_BUILD_ROOT)/common-qt/python
endif

PYTHON_BINDING_DIR ?= $(shell $(PYTHON) -m site --user-site)
# The Python consumers load the style through the standalone plugin, so a
# bindings install without it fails at launch with StyleUnavailable.
PYTHON_PLUGIN_DIR ?= $(HOME)/.local/lib/qt6/plugins/styles
PYTHON_BINDING_SUFFIX = $(shell $(PYTHON) -c 'import sysconfig; print(sysconfig.get_config_var("EXT_SUFFIX"))')
PYTHON_BINDING_NAME = commonui_widgets$(PYTHON_BINDING_SUFFIX)

.PHONY: test-fuzz
test-fuzz:
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG) -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCOMMON_QT_BUILD_FUZZERS=ON -DCOMMON_QT_BUILD_SNAPSHOT_TESTS=OFF)
	$(call superbuild_build,common-qt-fuzzers)
	FUZZ_SECONDS="$${FUZZ_SECONDS:-1}" bash $(APP_ROOT)/libs/common-qt/scripts/run_fuzz_smoke.sh "$(SUPERBUILD_DIR)/libs/common-qt/fuzz"

.PHONY: install-python-bindings
install-python-bindings: python-bindings
	$(CMAKE) -S . -B "$(PYTHON_BUILD_DIR)" -DCMAKE_CXX_COMPILER="$(CXX)" \
		-DPython_EXECUTABLE="$(PYTHON)" \
		-DBUILD_TESTING=OFF -DCOMMON_QT_BUILD_PYTHON_BINDINGS=ON \
		-DCOMMON_QT_BUILD_STYLE_PLUGIN=ON
	$(CMAKE) --build "$(PYTHON_BUILD_DIR)" --target commonui-style-plugin
	$(call install_binary,"$(PYTHON_BUILD_DIR)/plugins/styles/qcommonuistyle.so","$(PYTHON_PLUGIN_DIR)/qcommonuistyle.so")
	@bash $(APP_ROOT)/scripts/install-commonqt-python-bindings.sh \
		"$(PYTHON_BUILD_DIR)/bindings" "bindings" "$(PYTHON)"

