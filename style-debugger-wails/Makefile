APP_NAME := style-debugger-wails
BIN := bin/$(APP_NAME)
INSTALLDIR ?= $(HOME)/.local/bin
WAILS3 ?= wails3
PNPM ?= pnpm
GO ?= go
WAILS_VERSION ?= v3.1.0
PYTHON ?= python3

.PHONY: all app dev run build build-purego test test-go test-lib test-frontend test-e2e test-snapshots lint \
	check bindings bench install install-deps install-wails-cli doctor uninstall clean update-snapshots

all: app

app: build

install-deps:
	sudo pacman -S --needed go nodejs pnpm base-devel pkgconf gtk4 webkitgtk-6.0
	@command -v $(WAILS3) >/dev/null 2>&1 || $(MAKE) install-wails-cli

install-wails-cli:
	$(GO) install github.com/wailsapp/wails/v3/cmd/wails3@$(WAILS_VERSION)

doctor:
	$(WAILS3) doctor

bindings:
	$(WAILS3) generate bindings -clean=true -ts -names -i

dev:
	@$(MAKE) -C ../libs/design-tokens all
	($(PNPM) install --frozen-lockfile || $(PNPM) install)
	$(WAILS3) dev -config ./build/config.yml

build:
	@$(MAKE) -C ../libs/design-tokens all
	($(PNPM) install --frozen-lockfile || $(PNPM) install)
	$(PNPM) --filter style-debugger-wails-frontend run build
	CGO_ENABLED=1 $(GO) build -tags production -trimpath -buildvcs=false -ldflags="-w -s" -o $(BIN) .

build-purego:
	@$(MAKE) -C ../libs/design-tokens all
	($(PNPM) install --frozen-lockfile || $(PNPM) install)
	$(PNPM) --filter style-debugger-wails-frontend run build
	CGO_ENABLED=0 $(GO) build -tags purego,production -trimpath -buildvcs=false -ldflags="-w -s" -o $(BIN)-purego .

run: build
	./$(BIN)

test: test-go test-lib test-frontend

test-go:
	@if pkg-config --exists webkitgtk-6.0 gtk4; then \
		$(GO) test -v ./...; \
	else \
		echo "Notice: gtk4 / webkitgtk-6.0 not installed; running pure-Go tests (./internal/...). Run 'make install-deps' for full Wails build."; \
		$(GO) test -v ./internal/...; \
	fi

test-lib:
	@$(MAKE) -C ../libs/design-tokens all
	($(PNPM) install --frozen-lockfile || $(PNPM) install)
	$(PNPM) --filter commonui-svelte run check
	$(PNPM) --filter commonui-svelte run test

test-frontend:
	@$(MAKE) -C ../libs/design-tokens all
	($(PNPM) install --frozen-lockfile || $(PNPM) install)
	$(PNPM) --filter style-debugger-wails-frontend run check
	$(PNPM) --filter style-debugger-wails-frontend run test

test-e2e:
	@$(MAKE) -C ../libs/design-tokens all
	($(PNPM) install --frozen-lockfile || $(PNPM) install)
	$(PNPM) --filter style-debugger-wails-frontend run test:e2e

# Parity with the C++ style: one control per canvas against the sizes in
# apps/tests/snapshots/style-debugger/items/items.txt, and each gallery tab page
# against the same 1200x1000 references the PySide6 gallery uses. There is
# deliberately no update target: those references belong to the C++ suite, and
# rewriting them from this port would erase the baseline it is measured against.
#
# playwright-core launches the machine's Chrome, so no browser download is
# needed. Set CHROME_PATH to pin another executable.
test-snapshots:
	@$(MAKE) -C ../libs/design-tokens all
	@($(PNPM) install --frozen-lockfile || $(PNPM) install)
	@status=0; \
	for test in item_snapshot_test gallery_snapshot_test wails_snapshot_test delegate_parity_test; do \
		$(PYTHON) -s tests/$$test.py || status=1; \
	done; exit $$status

# Rewrite the Wails-only baselines (gallery shell, Component Matrix, dialogs,
# toasts and the popup layer). The baselines are this renderer's own output, so
# review the image before accepting a rewrite.
update-snapshots:
	@$(MAKE) -C ../libs/design-tokens all
	@($(PNPM) install --frozen-lockfile || $(PNPM) install)
	@WAILS_UPDATE_SNAPSHOTS=1 $(PYTHON) -s tests/wails_snapshot_test.py

lint:
	$(GO) vet ./internal/...
	$(PNPM) --filter commonui-svelte run check
	$(PNPM) --filter style-debugger-wails-frontend run check

check: test

bench: build
	@echo "Launching $(BIN) inside user scope commonui-wails-bench..."
	@systemd-run --user --scope --unit=commonui-wails-bench ./$(BIN) & \
	pid=$$!; \
	sleep 3; \
	bash ./benchmarks/memory.sh commonui-wails-bench.scope || true; \
	kill $$pid 2>/dev/null || true; \
	wait $$pid 2>/dev/null || true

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
	rm -rf bin frontend/dist

