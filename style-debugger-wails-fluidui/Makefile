APP_NAME := style-debugger-wails-fluidui
BIN := bin/$(APP_NAME)
INSTALLDIR ?= $(HOME)/.local/bin
WAILS3 ?= wails3
GO ?= go
WAILS_VERSION ?= v3.2.0
PYTHON ?= python3
DEV_ENABLED := $(filter 1 true yes on,$(DEV))
GO_BUILD_TAGS := $(if $(DEV_ENABLED),,-tags production)
GO_PUREGO_TAGS := $(if $(DEV_ENABLED),purego,purego,production)

.PHONY: all app tokens dev constructor build build-purego run test test-headless vet lint install-wails-cli doctor clean install uninstall

all: app

app: build

WAILS_ENV := WAILS_EXP_USE_WAKE=1

tokens:
	@$(MAKE) -C ../libs/design-tokens all

install-wails-cli:
	$(GO) install github.com/wailsapp/wails/v3/cmd/wails3@$(WAILS_VERSION)

doctor:
	$(WAILS3) doctor

dev: tokens
	$(WAILS_ENV) $(WAILS3) dev

constructor: tokens
	$(WAILS_ENV) $(WAILS3) constructor .

build: tokens
	mkdir -p bin
	CGO_ENABLED=1 $(GO) build $(GO_BUILD_TAGS) -trimpath -buildvcs=false -ldflags="-w -s" -o $(BIN) .

build-purego: tokens
	mkdir -p bin
	CGO_ENABLED=0 $(GO) build -tags $(GO_PUREGO_TAGS) -trimpath -buildvcs=false -ldflags="-w -s" -o $(BIN)-purego .

run: build
	./$(BIN)

test: tokens
	CGO_ENABLED=1 $(GO) test -race ./...

test-headless: tokens
	CGO_ENABLED=0 $(GO) test -tags purego ./...

vet: tokens
	CGO_ENABLED=0 $(GO) vet -tags purego ./...

lint: vet

install: build
	install -Dm755 $(BIN) $(INSTALLDIR)/$(APP_NAME)
	install -Dm644 $(APP_NAME).desktop $(HOME)/.local/share/applications/$(APP_NAME).desktop
	install -Dm644 $(APP_NAME).svg $(HOME)/.local/share/icons/hicolor/scalable/apps/$(APP_NAME).svg
	@command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database $(HOME)/.local/share/applications || true

uninstall:
	rm -f $(INSTALLDIR)/$(APP_NAME) \
		$(HOME)/.local/share/applications/$(APP_NAME).desktop \
		$(HOME)/.local/share/icons/hicolor/scalable/apps/$(APP_NAME).svg
	@command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database $(HOME)/.local/share/applications || true

clean:
	rm -rf bin .wails
