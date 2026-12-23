CMAKE ?= cmake
APP := style-debugger-py
LIBDIR ?= $(HOME)/.local/lib/$(APP)
BINDIR ?= $(HOME)/.local/bin
DATADIR ?= $(HOME)/.local/share

include ../make/ram-build.mk
include ../make/superbuild.mk

PLUGIN_DIR ?= $(HOME)/.local/lib/qt6/plugins/styles
STYLE_ARGS := $(if $(wildcard $(PLUGIN_DIR)/qcommonuistyle.so),--plugin-dir $(PLUGIN_DIR),)

.PHONY: all run check test test-app-integration test-snapshots wheel-smoke install clean

all: prepare-commonqt-python-build-env
	$(call superbuild_configure_python_bindings)
	$(call superbuild_build,commonui_widgets commonui-style-plugin)

run: all
	QT_PLUGIN_PATH="$(SUPERBUILD_DIR)/plugins$${QT_PLUGIN_PATH:+:$$QT_PLUGIN_PATH}" \
		PYTHONPATH="$(SUPERBUILD_DIR)/libs/common-qt/bindings" \
		$(if $(DEV_ENABLED),DOTFILES_DEV_BUILD=1,) $(PYTHON) main.py

check:
	@PYTHONPATH="$(SUPERBUILD_DIR)/libs/common-qt/bindings$${PYTHONPATH:+:$${PYTHONPATH}}" \
		bash ../scripts/run-isolated-cpp-test.sh $(PYTHON) selftest.py $(STYLE_ARGS)

test:
	@$(MAKE) -C ../libs/common-qt test-python-bindings PYTHON=$(PYTHON)
	@$(MAKE) test-app-integration
	@$(MAKE) test-snapshots

test-app-integration: all
	@PYTHONPATH="$(SUPERBUILD_DIR)/libs/common-qt/bindings:$(CURDIR)$${PYTHONPATH:+:$$PYTHONPATH}" \
	  bash ../scripts/run-isolated-cpp-test.sh $(PYTHON) selftest.py \
	    --plugin-dir "$(SUPERBUILD_DIR)/plugins/styles"
	@QT_QPA_PLATFORM=offscreen \
	  DOTFILES_TEST_STYLE_DEBUGGER_PY=1 \
	  COMMON_QT_STYLE_PLUGIN_DIR="$(SUPERBUILD_DIR)/plugins/styles" \
	  QT_PLUGIN_PATH="$(SUPERBUILD_DIR)/plugins$${QT_PLUGIN_PATH:+:$$QT_PLUGIN_PATH}" \
	  PYTHONPATH="$(SUPERBUILD_DIR)/libs/common-qt/bindings:$(CURDIR)$${PYTHONPATH:+:$$PYTHONPATH}" \
	  $(PYTHON) -s -m pytest ../tests/python/test_style_debugger.py

test-snapshots: all
	@QT_QPA_PLATFORM=offscreen \
	  DOTFILES_TEST_STYLE_DEBUGGER_PY=1 \
	  QT_PLUGIN_PATH="$(SUPERBUILD_DIR)/plugins$${QT_PLUGIN_PATH:+:$$QT_PLUGIN_PATH}" \
	  PYTHONPATH="$(SUPERBUILD_DIR)/libs/common-qt/bindings:$(CURDIR)$${PYTHONPATH:+:$$PYTHONPATH}" \
	  $(PYTHON) -s -m pytest ../tests/python/test_style_debugger_snapshots.py

# Build the public wheel, install it into an isolated venv, then verify the
# wheel's own plugin and Shiboken module without importing this checkout.
wheel-smoke:
	@set -eu; \
	tmpdir=$$(mktemp -d); \
	trap 'rm -rf "$$tmpdir"' EXIT; \
	$(PYTHON) -m venv --system-site-packages "$$tmpdir/venv"; \
	"$$tmpdir/venv/bin/python" -m pip install scikit-build-core; \
	"$$tmpdir/venv/bin/python" -m pip wheel --no-build-isolation --no-deps \
		--config-settings=build-dir="$$tmpdir/build" \
		--wheel-dir "$$tmpdir/wheels" ../libs/common-qt; \
	"$$tmpdir/venv/bin/python" -m pip install --no-deps "$$tmpdir"/wheels/commonui-*.whl; \
	QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH= QT_QPA_PLATFORMTHEME= PYTHONPATH= \
		PYTHONDONTWRITEBYTECODE=1 \
		"$$tmpdir/venv/bin/python" package-smoke.py

install: all
ifneq ($(SUPERBUILD_PREBUILT),)
	# A batch install with SUPERBUILD_PREBUILT=1 installs the bindings first.
else
	@$(MAKE) -C $(APP_ROOT)/libs/common-qt install-python-bindings PYTHON="$(PYTHON)"
endif
	@install -d "$(LIBDIR)" "$(LIBDIR)/tabs" "$(BINDIR)"
	@set -eu; for file in main.py theme_editor.py widget_inspector.py; do \
		destination="$(LIBDIR)/$$file"; \
		if cmp -s "$$file" "$$destination"; then \
			echo "  $$file: unchanged, not reinstalled"; \
		else \
			install -Dm644 "$$file" "$$destination"; \
			echo "  $$file: installed"; \
		fi; \
	done
	@set -eu; for file in tabs/*.py; do \
		destination="$(LIBDIR)/tabs/$${file##*/}"; \
		if cmp -s "$$file" "$$destination"; then \
			echo "  tabs/$${file##*/}: unchanged, not reinstalled"; \
		else \
			install -Dm644 "$$file" "$$destination"; \
			echo "  tabs/$${file##*/}: installed"; \
		fi; \
	done
	@rm -f "$(LIBDIR)/commonui.py" "$(LIBDIR)/__pycache__/commonui."*
	@set -eu; launcher=$$(mktemp "$(BINDIR)/.$(APP).XXXXXX"); \
		trap 'rm -f "$$launcher"' EXIT; \
		printf '#!/bin/sh\nPYTHONDONTWRITEBYTECODE=1 exec "%s" "%s/main.py" "$$@"\n' "$(PYTHON)" "$(LIBDIR)" > "$$launcher"; \
		if ! test -x "$(BINDIR)/$(APP)" || ! cmp -s "$$launcher" "$(BINDIR)/$(APP)"; then \
			chmod 755 "$$launcher" && mv -fT "$$launcher" "$(BINDIR)/$(APP)"; \
		fi
	$(call install_symlink,$(APP).desktop,$(DATADIR)/applications/$(APP).desktop)
	$(call install_symlink,../style-debugger/style-debugger.svg,$(DATADIR)/icons/hicolor/scalable/apps/style-debugger.svg)
	@if [ -n "$(DEV_ENABLED)" ]; then \
		python3 "$(APP_ROOT)/scripts/dev_manifest.py" --manifest "$(DEV_MANIFEST)" record --dir "$(LIBDIR)"; \
		python3 "$(APP_ROOT)/scripts/dev_manifest.py" --manifest "$(DEV_MANIFEST)" record "$(BINDIR)/$(APP)"; \
	fi
	$(call refresh_desktop_database,$(DATADIR)/applications)

clean:
	@rm -rf __pycache__ tabs/__pycache__ .pytest_cache
