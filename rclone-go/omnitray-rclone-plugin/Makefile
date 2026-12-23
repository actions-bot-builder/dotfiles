.PHONY: setup-go setup-arch setup-debian build build-race test test-race test-verbose test-one clean lint fmt fmt-check vet publish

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

build:
	go build ./...

build-race:
	go build -race ./...

test:
	go test -shuffle=on -count=1 -timeout 300s ./...

test-race:
	go test -race -shuffle=on -count=1 -timeout 600s ./...

publish:
	@test -n "$(VERSION)" || (echo "Usage: make publish VERSION=v0.1.0" && exit 1)
	@echo "Push tag $(VERSION) on github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin to release the module."

test-verbose:
	go test -shuffle=on -count=1 -timeout 300s -v ./...

test-one:
	@test -n "$(TEST)" || (echo "Usage: make test-one TEST=TestName" && exit 1)
	go test -count=1 -timeout 120s -run $(TEST) -v ./...

vet:
	go vet ./...

lint:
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

clean:
	go clean ./...
