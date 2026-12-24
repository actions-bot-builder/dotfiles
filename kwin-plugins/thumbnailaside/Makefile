CMAKE ?= cmake

include ../../make/ram-build.mk

ifeq ($(RAM_BUILD),0)
  BUILD_DIR ?= $(REPO_ROOT)/dotfiles-apps/kwin-plugins-thumbnailaside
else
  BUILD_DIR ?= $(call ram_build_dir,dotfiles-apps,kwin-plugins-thumbnailaside)
endif
DURATION_SECONDS ?= 60

.PHONY: all app build-release test test-layout test-picker install benchmark clean

all: app

app:
	$(call cmake_configure,$(BUILD_DIR),$(CURDIR),-DBUILD_TESTING=OFF -DCMAKE_INSTALL_PREFIX=/usr -DKDE_INSTALL_LIBDIR=lib)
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

install: app
	THUMBNAILASIDE_BUILD_DIR="$(BUILD_DIR)" THUMBNAILASIDE_USE_EXISTING_BUILD=1 bash "$(CURDIR)/install.sh"

benchmark:
	bash benchmarks/benchmark.sh $(DURATION_SECONDS)

clean:
	@if [ -f "$(BUILD_DIR)/CMakeCache.txt" ]; then \
		$(CMAKE) --build "$(BUILD_DIR)" --target clean; \
	else \
		echo "No configured build at $(BUILD_DIR)"; \
	fi
