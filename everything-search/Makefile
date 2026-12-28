.PHONY: all setup setup-arch setup-debian setup-rust build build-release test test-verbose \
	clean index-hdd lint fmt fmt-check outdated audit doc bench \
	bench-baseline bench-compare bench-storage perf-audit perf-verify perf-setup

include ../make/ram-build.mk

CARGO_TARGET_DIR := $(call ram_cargo_target_dir,everything-search)
ifneq ($(CARGO_TARGET_DIR),)
export CARGO_TARGET_DIR
endif

TARGET_DIR := $(if $(CARGO_TARGET_DIR),$(CARGO_TARGET_DIR),target)$(if $(CARGO_BUILD_TARGET),/$(CARGO_BUILD_TARGET))
BINDIR := $(TARGET_DIR)/release
DEBUGDIR := $(TARGET_DIR)/debug
BINNAME := everything-search
INSTALLDIR := $(HOME)/.local/bin

PERF_TARGET ?=
PERF_SIZE_MIB ?= 128
PERF_SECONDS ?= 5
PERF_REGRESSION_LIMIT ?= 15

CRITERION_BENCHES := ctime_walker matching hdd_index
CRITERION_ARGS ?= --sample-size 10 --warm-up-time 1 --measurement-time 1

all: build
	@:

setup-arch:
	@echo "Installing Arch Linux build dependencies..."
	sudo pacman -S --needed --noconfirm \
		base-devel git cmake ninja extra-cmake-modules pkgconf rust fd \
		sqlite alsa-lib luajit mpv taglib rubberband libzip \
		qt6-base qt6-multimedia syntax-highlighting
	@echo "Installing optional text-indexing support (OCR, PDF text)..."
	-sudo pacman -S --needed --noconfirm tesseract tesseract-data-eng poppler
	@echo "Dependencies installed."

setup-debian:
	sudo apt-get update
	sudo apt-get install -y \
		build-essential git curl ca-certificates cmake ninja-build \
		extra-cmake-modules pkg-config fd-find libsqlite3-dev \
		libasound2-dev libluajit-5.1-dev libmpv-dev libtag1-dev \
		librubberband-dev libzip-dev qt6-base-dev qt6-multimedia-dev \
		libkf6syntaxhighlighting-dev
	@$(MAKE) --no-print-directory setup-rust
	@echo "Installing optional text-indexing support (OCR, PDF text)..."
	-sudo apt-get install -y tesseract-ocr tesseract-ocr-eng poppler-utils

setup-rust:
	@if ! command -v rustup >/dev/null 2>&1; then \
		curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y; \
		echo "Restart the shell or run: source $$HOME/.cargo/env"; \
	else \
		rustup update stable; \
	fi

setup: setup-rust setup-arch
	@echo "Setup complete. Run make -C everything-search-gui install from the repo root."

perf-setup:
	sudo pacman -S --needed --noconfirm fio ioping smartmontools util-linux python
	@echo "Performance tooling installed."

build:
	cargo build

RUSTFLAGS ?= -C target-cpu=native
build-release:
	RUSTFLAGS="$(RUSTFLAGS)" cargo build --release

index-hdd:
	@if [ -x "$(INSTALLDIR)/$(BINNAME)" ]; then \
		"$(INSTALLDIR)/$(BINNAME)" --index-hdd; \
	elif [ -x "$(BINDIR)/$(BINNAME)" ]; then \
		"$(BINDIR)/$(BINNAME)" --index-hdd; \
	elif [ -x "$(DEBUGDIR)/$(BINNAME)" ]; then \
		"$(DEBUGDIR)/$(BINNAME)" --index-hdd; \
	else \
		echo "Error: $(BINNAME) is not installed. Run make -C everything-search-gui install from the repo root."; \
		exit 1; \
	fi

test:
	$(MAKE) -C ../libs/rust-common test
	cargo test --workspace -- --test-threads=1

test-verbose:
	cargo test --workspace -- --test-threads=1 --nocapture

lint:
	cargo clippy --workspace --all-targets -- -D warnings

fmt:
	cargo fmt --all

fmt-check:
	cargo fmt --all -- --check

clean:
	cargo clean
	@rm -rf target

outdated:
	cargo install cargo-outdated 2>/dev/null || true
	cargo outdated

audit:
	cargo install cargo-audit 2>/dev/null || true
	cargo audit

doc:
	cargo doc --workspace --open

bench:
	@set -e; \
	for bench in $(CRITERION_BENCHES); do \
		echo "Running Criterion benchmark: $$bench"; \
		cargo bench -p everything-search-core --bench "$$bench" -- $(CRITERION_ARGS); \
	done

bench-baseline:
	@set -e; \
	for bench in $(CRITERION_BENCHES); do \
		echo "Saving Criterion baseline for: $$bench"; \
		cargo bench -p everything-search-core --bench "$$bench" -- \
			--save-baseline main $(CRITERION_ARGS); \
	done

bench-compare:
	@test -d $(TARGET_DIR)/criterion || { \
		echo "No Criterion output exists. Run 'make bench-baseline' from the everything-search directory"; \
		exit 1; \
	}
	@set -e; \
	for bench in $(CRITERION_BENCHES); do \
		echo "Comparing Criterion benchmark: $$bench"; \
		cargo bench -p everything-search-core --bench "$$bench" -- \
			--baseline main $(CRITERION_ARGS); \
	done
	python3 tools/check_criterion_regression.py \
		--criterion-dir $(TARGET_DIR)/criterion \
		--limit-percent "$(PERF_REGRESSION_LIMIT)"

bench-storage:
	@test -n "$(PERF_TARGET)" || { \
		echo "Usage: make bench-storage PERF_TARGET=/path/on/the/drive CONFIRM_WRITE=1"; \
		exit 2; \
	}
	@test "$(CONFIRM_WRITE)" = "1" || { \
		echo "Refusing to write benchmark data. Add CONFIRM_WRITE=1 after checking PERF_TARGET."; \
		exit 2; \
	}
	bash tools/benchmark-storage.sh \
		--target "$(PERF_TARGET)" \
		--size-mib "$(PERF_SIZE_MIB)" \
		--seconds "$(PERF_SECONDS)" \
		--confirm-write

perf-audit:
	bash tools/audit-storage.sh

perf-verify: fmt-check lint test bench-compare perf-audit
