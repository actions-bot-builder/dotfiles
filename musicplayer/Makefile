CXX ?= clang++
CMAKE ?= cmake
QML_NATIVE_IMPORT_DIR ?=
QML_NATIVE_IMPORT_ARG = $(if $(QML_NATIVE_IMPORT_DIR),-import "$(QML_NATIVE_IMPORT_DIR)")

ifneq ($(wildcard ../make/superbuild.mk),)
include ../make/musicplayer.mk
else
BUILD_DIR ?= build
PREFIX ?= $(HOME)/.local

.DEFAULT_GOAL := all
.PHONY: all configure run test install clean generate-sources check-sources test-plasmoids

configure:
	$(CMAKE) -S . -B "$(BUILD_DIR)" -DCMAKE_CXX_COMPILER="$(CXX)" $(CMAKE_ARGS)

all: configure
	$(CMAKE) --build "$(BUILD_DIR)" --target musicplayer

run: all
	"$(BUILD_DIR)/musicplayer"

test: CMAKE_ARGS += -DBUILD_TESTING=ON
test: configure
	$(CMAKE) --build "$(BUILD_DIR)"
	ctest --test-dir "$(BUILD_DIR)" --output-on-failure --no-tests=error
	$(MAKE) -C $(CURDIR) test-plasmoids

test-plasmoids:
	bash ../scripts/run-isolated-cpp-test.sh env QT_QPA_PLATFORM=offscreen qmltestrunner $(QML_NATIVE_IMPORT_ARG) -input tests/qml -o -,txt
	python3 tests/check_plasmoids.py

test-%: CMAKE_ARGS += -DBUILD_TESTING=ON
test-%: configure
	$(CMAKE) --build "$(BUILD_DIR)" --target "$*-test-build"
	ctest --test-dir "$(BUILD_DIR)" --output-on-failure --no-tests=error -R '^$*$$'

install: all
	$(CMAKE) --install "$(BUILD_DIR)" --prefix "$(PREFIX)"

clean:
	$(CMAKE) --build "$(BUILD_DIR)" --target clean
endif

generate-sources:
	python3 scripts/gen_sources.py

check-sources:
	python3 scripts/gen_sources.py --check
