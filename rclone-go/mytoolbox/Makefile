.PHONY: setup-go setup-arch setup-debian build build-release test test-race test-verbose test-one clean lint fmt fmt-check vet run dev install watchlistd-api

WATCHLISTD_DIR := ../../watchlistd

DEV ?= 0
DEV_TAGS := $(if $(filter 1 true yes on,$(DEV)),-tags dev,)

BIN_NAME := mytoolbox
INSTALL_DIR := $(HOME)/.local/bin
BUILD_DIR := .
# Keep the embedded commit aligned with the shared module and local Go
# dependencies it is linked with.
GO_SCOPES := . ../../libs/go-common ../../watchlistd ../omnitray ../omnitray-plugin-api ../omnitray-rclone-plugin
GIT_COMMIT_BASE := $(shell git -C "$(CURDIR)" log -1 --format=%H -- $(GO_SCOPES) 2>/dev/null || echo "unknown")
GIT_DIRTY := $(shell { git -C "$(CURDIR)" diff --quiet HEAD -- $(GO_SCOPES) 2>/dev/null && test -z "$$(git -C "$(CURDIR)" ls-files --others --exclude-standard -- $(GO_SCOPES))"; } || printf -- '-dirty')
GIT_COMMIT := $(GIT_COMMIT_BASE)$(GIT_DIRTY)
GIT_BRANCH := $(shell git -C "$(CURDIR)" rev-parse --abbrev-ref HEAD 2>/dev/null || echo "unknown")
ifeq ($(GIT_BRANCH),HEAD)
GIT_BRANCH := $(or $(GITHUB_REF_NAME),HEAD)
endif
VERSION_PKG := github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/version
RELEASE_MANIFEST := $(abspath ../../release-components.json)
COMPONENT_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
# The startup check compares installed and published release versions rather
# than source commits, so unreleased main commits do not disable a release.
APP_VERSION := $(shell python3 "$(COMPONENT_DIR)/../../scripts/manifest-version.py" --manifest "$(RELEASE_MANIFEST)" --app mytoolbox 2>/dev/null)
APP_BUILD_CHANNEL ?= development
export COMMONUI_BUILD_INFO_COMMIT := $(GIT_COMMIT)
export COMMONUI_BUILD_INFO_BRANCH := $(GIT_BRANCH)
export COMMONUI_BUILD_INFO_CHANNEL := $(APP_BUILD_CHANNEL)
VERSION_LDFLAGS := -X $(VERSION_PKG).GitCommit=$(GIT_COMMIT) \
	-X $(VERSION_PKG).GitBranch=$(GIT_BRANCH) \
	-X $(VERSION_PKG).Version=$(APP_VERSION) \
	-X $(VERSION_PKG).BuildChannel=$(APP_BUILD_CHANNEL)

all: build

setup-go:
	@if ! command -v go >/dev/null 2>&1; then \
		echo "Go not found. Install from https://go.dev/dl/ or via your package manager."; \
		exit 1; \
	else \
		echo "Go already installed: $$(go version)"; \
	fi

setup-arch:
	sudo pacman -S --needed --noconfirm go pkgconf dbus glib2

setup-debian:
	sudo apt-get install -y golang-go pkg-config libdbus-1-dev libglib2.0-dev

watchlistd-api:
	@test -s "$(WATCHLISTD_DIR)/api/gen.go" || { echo "missing watchlistd generated API sources" >&2; exit 1; }

build: watchlistd-api
	go build $(DEV_TAGS) -ldflags="$(VERSION_LDFLAGS)" -o $(BUILD_DIR)/$(BIN_NAME) .
	@echo "Built debug binary: $(BUILD_DIR)/$(BIN_NAME)"

build-release: watchlistd-api
	go build $(DEV_TAGS) -ldflags="-s -w $(VERSION_LDFLAGS)" -o $(BUILD_DIR)/$(BIN_NAME) .
	@echo "Built release binary: $(BUILD_DIR)/$(BIN_NAME)"

install:
	@INSTALL_DIR="$(INSTALL_DIR)" DEV="$(DEV)" bash ./install.sh

release: install

test: watchlistd-api
	go test -count=1 -timeout 120s ./...

test-race: watchlistd-api
	go test -race -count=1 -timeout 180s ./...

test-verbose: watchlistd-api
	go test -count=1 -timeout 120s -v ./...

test-one: watchlistd-api
	@test -n "$(TEST)" || (echo "Usage: make test-one TEST=TestName" && exit 1)
	go test -count=1 -timeout 120s -run $(TEST) -v ./...

vet: watchlistd-api
	go vet ./...

lint: watchlistd-api
	@if command -v golangci-lint >/dev/null 2>&1; then \
		golangci-lint run ./...; \
	else \
		echo "golangci-lint not found; running go vet instead"; \
		go vet ./...; \
	fi

fmt:
	gofmt -w .

fmt-check:
	@diff=$$(gofmt -l .); \
	if [ -n "$$diff" ]; then \
		echo "Unformatted files:"; echo "$$diff"; exit 1; \
	fi

run: build
	python3 ../../scripts/dotfiles_sync_gate.py --app mytoolbox -- ./$(BIN_NAME)

dev: build
	SLOG_LEVEL=debug python3 ../../scripts/dotfiles_sync_gate.py --app mytoolbox -- ./$(BIN_NAME) --debug

clean:
	go clean ./...
	rm -f $(BIN_NAME)

size: build-release
	@ls -lh $(BUILD_DIR)/$(BIN_NAME)
