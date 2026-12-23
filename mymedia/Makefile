CXX ?= clang++
CMAKE ?= cmake

include ../make/ram-build.mk
include ../make/superbuild.mk
include ../make/ctest-selection.mk

# Use the shared superbuild so common-qt is compiled once for all apps.
BUILD_DIR := $(SUPERBUILD_APP_DIR)
SUPERBUILD_APP_TARGET := mymedia
APP := $(BUILD_DIR)/mymedia
DESKTOP_FILES := mymedia.desktop watchlist-viewer.desktop mpv-browser.desktop bookmark-viewer.desktop
MPV_NEXT_EPISODE_SCRIPT := scripts/mpv/mymedia_next_episode.lua
MPV_MEDIA_LOGIC_SCRIPT := scripts/mpv/mymedia_media_logic.lua

GENERATE_API_DIR := ../watchlistd
GENERATE_JSON_FIELDS_SCRIPT := ../scripts/gen-cpp-json-fields.py
OPENAPI_SPEC := ../watchlistd/openapi.yaml
GEN_CLIENT_H := src/gen/watchlistapiclient.h
GEN_JSON_FIELDS_H := src/gen/apimodelfields.h

.DEFAULT_GOAL := all
.PHONY: all app clean run test test-cpp test-watchlist test-core test-asan test-tsan test-fuzz _run-fuzz tidy install install-mpv-script generate-api generate-cpp-json-fields check-cpp-json-fields check-api

$(GEN_CLIENT_H): $(OPENAPI_SPEC) $(wildcard ../watchlistd/cmd/gen-userscript-api/*.go)
	@test -s "$@" || { echo "missing generated Qt API; run make generate-api" >&2; exit 1; }

$(GEN_JSON_FIELDS_H): $(OPENAPI_SPEC) $(GENERATE_JSON_FIELDS_SCRIPT)
	@test -s "$@" || { echo "missing generated JSON fields; run make generate-api" >&2; exit 1; }

generate-api:
	@$(MAKE) -C $(GENERATE_API_DIR) generate-watchlist-userscript-api
	@python3 $(GENERATE_JSON_FIELDS_SCRIPT)

generate-cpp-json-fields:
	@python3 $(GENERATE_JSON_FIELDS_SCRIPT)

check-cpp-json-fields:
	@python3 $(GENERATE_JSON_FIELDS_SCRIPT) --check

check-api:
	@$(MAKE) -C $(GENERATE_API_DIR) verify-codegen
	@python3 $(GENERATE_JSON_FIELDS_SCRIPT) --check

all: app

# Build only the app for install/run; test targets reconfigure with tests enabled.
app: $(GEN_CLIENT_H) $(GEN_JSON_FIELDS_H)
	$(call superbuild_configure,$(SUPERBUILD_NO_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_APP_TARGET))

run: all
	python3 $(APP_ROOT)/scripts/dotfiles_sync_gate.py --app mymedia -- $(APP)

test-cpp:
	$(MAKE) test

test: $(GEN_CLIENT_H) $(GEN_JSON_FIELDS_H)
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))
	$(call ctest_run)

test-watchlist: $(GEN_CLIENT_H) $(GEN_JSON_FIELDS_H)
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))
	$(call ctest_run,-L watchlist)

test-core: $(GEN_CLIENT_H) $(GEN_JSON_FIELDS_H)
	$(call superbuild_configure,$(SUPERBUILD_TESTS_FLAG))
	$(call superbuild_build,$(SUPERBUILD_ALL_TARGET))
	$(call ctest_run,-L "general|media|bookmarks|rules")

test-asan: $(GEN_CLIENT_H) $(GEN_JSON_FIELDS_H)
	@ASAN_OPTIONS="detect_leaks=1" \
		LSAN_OPTIONS="suppressions=$(APP_ROOT)/.lsan.supp:print_suppressions=0" \
		UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
		$(MAKE) test SUPERBUILD_TREE_NAME=apps-build-asan \
			CMAKE_BUILD_TYPE=RelWithDebInfo \
			SUPERBUILD_CONFIGURE_FLAGS="-DCOMMON_QT_BUILD_TESTS=ON -DDOTFILES_ENABLE_SANITIZERS=ON"

test-tsan: $(GEN_CLIENT_H) $(GEN_JSON_FIELDS_H)
	@TSAN_OPTIONS="$${TSAN_OPTIONS:-halt_on_error=1:second_deadlock_stack=1:ignore_noninstrumented_modules=1}" \
		$(MAKE) test SUPERBUILD_TREE_NAME=apps-build-tsan \
			CMAKE_BUILD_TYPE=RelWithDebInfo DOTFILES_TSAN=1

test-fuzz: $(GEN_CLIENT_H) $(GEN_JSON_FIELDS_H)
	@$(MAKE) _run-fuzz SUPERBUILD_TREE_NAME=apps-build-fuzz CMAKE_BUILD_TYPE=RelWithDebInfo \
		SUPERBUILD_CONFIGURE_FLAGS="-DCOMMON_QT_BUILD_TESTS=ON -DDOTFILES_ENABLE_FUZZERS=ON -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++"

_run-fuzz: $(GEN_CLIENT_H) $(GEN_JSON_FIELDS_H)
	$(call superbuild_configure)
	$(call superbuild_build,mymedia-fuzzers)
	ASAN_OPTIONS="detect_leaks=0" UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
		$(call ctest_run,-L fuzz)

tidy: all
	@command -v clang-tidy >/dev/null 2>&1 || { echo "Error: clang-tidy is required."; exit 1; }
	@clang-tidy -p $(SUPERBUILD_DIR) $$(git ls-files 'src/**/*.cpp' ':!:src/gen/**')

install: app install-mpv-script
	$(call install_sync_gate)
	$(call install_binary,$(APP),$(HOME)/.local/bin/mymedia,mymedia)
	$(call install_symlink,mymedia.desktop,$(HOME)/.local/share/applications/mymedia.desktop)
	$(call install_symlink,watchlist-viewer.desktop,$(HOME)/.local/share/applications/watchlist-viewer.desktop)
	$(call install_symlink,mpv-browser.desktop,$(HOME)/.local/share/applications/mpv-browser.desktop)
	$(call install_symlink,bookmark-viewer.desktop,$(HOME)/.local/share/applications/bookmark-viewer.desktop)
	$(call install_symlink,television.svg,$(HOME)/.local/share/icons/hicolor/scalable/apps/television.svg)
	$(call refresh_desktop_database)

install-mpv-script:
	@set -eu; \
	script_dir="$(HOME)/.config/mpv/scripts"; \
	for source in "$(abspath $(MPV_NEXT_EPISODE_SCRIPT))" "$(abspath $(MPV_MEDIA_LOGIC_SCRIPT))"; do \
		name="$$(basename "$$source")"; \
		link="$$script_dir/$$name"; \
		if [ -e "$$link" ] || [ -L "$$link" ]; then \
			if [ "$$(readlink -f "$$link")" = "$$(readlink -f "$$source")" ]; then \
				echo "  $$name: unchanged"; \
			else \
				echo "  $$name: existing file preserved"; \
			fi; \
		else \
			mkdir -p "$$script_dir"; \
			ln -s "$$source" "$$link"; \
			echo "  $$name: linked"; \
		fi; \
	done

clean:
	$(superbuild_clean)
