PREFIX ?= $(HOME)/.local
BIN_DIR ?= $(PREFIX)/bin
DATA_HOME ?= $(or $(XDG_DATA_HOME),$(HOME)/.local/share)
PAYLOAD_DIR ?= $(DATA_HOME)/commonui-installer
COMPLETION_DIR ?= $(DATA_HOME)/bash-completion/completions
CONFIG_HOME ?= $(or $(XDG_CONFIG_HOME),$(HOME)/.config)
SYSTEMD_USER_DIR ?= $(CONFIG_HOME)/systemd/user
APP_ROOT := $(abspath ..)
BINARY := commonui-installer
TARGET_DIR := $(if $(CARGO_TARGET_DIR),$(CARGO_TARGET_DIR),target)
LOCK_FLAG := $(if $(wildcard Cargo.lock),--locked,)
.DEFAULT_GOAL := build

include ../make/ram-build.mk

.PHONY: build build-release test check install install-payload install-completion install-service uninstall

build:
	cargo build $(LOCK_FLAG)

build-release:
	cargo build --release $(LOCK_FLAG)

test:
	cargo test $(LOCK_FLAG)

check:
	cargo check $(LOCK_FLAG) --all-targets

install: build-release install-payload install-completion
	$(call install_binary,$(TARGET_DIR)/release/$(BINARY),$(BIN_DIR)/$(BINARY),,$(call mark_user_unit_changed,$(BINARY).service))

install-completion: build-release
	@set -eu; \
	mkdir -p "$(COMPLETION_DIR)"; \
	tmp="$$(mktemp "$(COMPLETION_DIR)/.$(BINARY).XXXXXX")"; \
	trap 'rm -f "$$tmp"' EXIT; \
	"$(TARGET_DIR)/release/$(BINARY)" completion bash > "$$tmp"; \
	if [ -f "$(COMPLETION_DIR)/$(BINARY)" ] && cmp -s "$$tmp" "$(COMPLETION_DIR)/$(BINARY)"; then \
		echo "  $(BINARY) completion: unchanged"; \
	else \
		chmod 644 "$$tmp"; \
		mv -fT "$$tmp" "$(COMPLETION_DIR)/$(BINARY)"; \
		echo "  $(BINARY) completion: installed"; \
	fi

install-payload:
	@set -eu; \
	mkdir -p "$(PAYLOAD_DIR)/scripts"; \
	install -m644 "$(APP_ROOT)/release-components.json" "$(PAYLOAD_DIR)/release-components.json"; \
	install -m755 "$(APP_ROOT)/scripts/app_release.py" "$(PAYLOAD_DIR)/scripts/app_release.py"; \
	install -m644 "$(APP_ROOT)/scripts/app_build.py" "$(PAYLOAD_DIR)/scripts/app_build.py"; \
	install -m755 "$(APP_ROOT)/scripts/dotfiles_sync_gate.py" "$(PAYLOAD_DIR)/scripts/dotfiles_sync_gate.py"; \
	install -m755 "$(APP_ROOT)/scripts/setup_symlinks.py" "$(PAYLOAD_DIR)/scripts/setup_symlinks.py"; \
	install -m644 "$(APP_ROOT)/scripts/check_commonui_sdk.py" "$(PAYLOAD_DIR)/scripts/check_commonui_sdk.py"; \
	install -m644 "$(APP_ROOT)/commonui-sdk/VERSION" "$(PAYLOAD_DIR)/commonui-sdk.required"; \
	python3 install_payload.py "$(APP_ROOT)" "$(PAYLOAD_DIR)"

install-service: install
	@set -eu; \
	dest="$(SYSTEMD_USER_DIR)/$(BINARY).service"; \
	if [ -f "$$dest" ] && cmp -s "systemd/$(BINARY).service" "$$dest"; then \
		echo "  $(BINARY).service: unchanged"; \
	else \
		install -Dm644 "systemd/$(BINARY).service" "$$dest"; \
		$(call mark_user_unit_changed,$(BINARY).service); \
		echo "  $(BINARY).service: installed"; \
	fi
	$(call reconcile_user_unit,$(BINARY).service)

uninstall:
	-systemctl --user disable --now $(BINARY).service
	rm -f $(SYSTEMD_USER_DIR)/$(BINARY).service
	rm -f $(COMPLETION_DIR)/$(BINARY)
	rm -f $(BIN_DIR)/$(BINARY)
	rm -rf $(PAYLOAD_DIR)
