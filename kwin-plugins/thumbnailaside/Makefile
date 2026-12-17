CMAKE ?= cmake

include ../../make/ram-build.mk

BUILD_DIR ?= $(call ram_build_dir,$(REPO_ROOT)/dotfiles-apps,kwin-plugins-thumbnailaside)
INSTALL_SCRIPT := $(REPO_ROOT)/install-scripts/system-setup.sh
DURATION_SECONDS ?= 60

.PHONY: all app build-release test test-layout test-picker lint install benchmark clean

all: app

app:
	$(call cmake_configure,$(BUILD_DIR),$(CURDIR),-DBUILD_TESTING=OFF)
	$(CMAKE) --build $(BUILD_DIR) --parallel $(BUILD_JOBS)

build-release: CMAKE_BUILD_TYPE := Release
build-release: app

test:
	$(call cmake_configure,$(BUILD_DIR),$(CURDIR),-DBUILD_TESTING=ON)
	$(CMAKE) --build $(BUILD_DIR) --parallel $(BUILD_JOBS)
	ctest --test-dir $(BUILD_DIR) --parallel $(BUILD_JOBS) --output-on-failure $(ARGS)

test-layout:
	$(MAKE) test ARGS="-R ^tst_thumbnaillayout$$"

test-picker:
	$(MAKE) test ARGS="-R ^tst_pickeroverlay$$"

lint:
	$(MAKE) -C $(REPO_ROOT) lint-cpp

install:
	sudo bash "$(INSTALL_SCRIPT)" --kwin-plugins-only

benchmark:
	bash benchmarks/benchmark.sh $(DURATION_SECONDS)

clean:
	@if [ -f "$(BUILD_DIR)/CMakeCache.txt" ]; then \
		$(CMAKE) --build "$(BUILD_DIR)" --target clean; \
	else \
		echo "No configured build at $(BUILD_DIR)"; \
	fi
