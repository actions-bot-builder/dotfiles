include ../make/ram-build.mk

BINARY := $(CURDIR)/build/watchlistd
PROTECTCTL := $(CURDIR)/build/omnitray-protectctl
USERSCRIPT_API_GENERATOR := $(CURDIR)/build/gen-userscript-api
USERSCRIPT_API_SOURCES := $(filter-out %_test.go,$(wildcard cmd/gen-userscript-api/*.go))
USERSCRIPT_API_OUTPUT ?= ../userscripts/libs/watchlist-api.js
USERSCRIPT_API_CLIENT_OUTPUT ?= ../userscripts/libs/api-client.js
CPP_API_OUTPUT ?= ../mymedia/src/gen/watchlistapiclient.h
INSTALLDIR := $(HOME)/.local/bin
UNIT := watchlistd.service
UNIT_DEST := $(HOME)/.config/systemd/user/$(UNIT)

GIT_COMMIT := $(shell git log -1 --format=%H -- . ../libs/go-common 2>/dev/null || echo unknown)
# Untracked sources count: a contract file that is not committed yet still
# makes this build newer than origin, not out of date with it.
GIT_DIRTY := $(shell { git diff --quiet HEAD -- . ../libs/go-common 2>/dev/null && \
	test -z "$$(git ls-files --others --exclude-standard -- . ../libs/go-common)"; } || \
	printf -- '-dirty')
GIT_BRANCH := $(shell git rev-parse --abbrev-ref HEAD 2>/dev/null || echo unknown)
ifeq ($(GIT_BRANCH),HEAD)
GIT_BRANCH := $(or $(GITHUB_REF_NAME),HEAD)
endif
VERSION_PKG := github.com/actions-bot-builder/dotfiles/watchlistd/internal/version
RELEASE_MANIFEST := $(abspath ../release-components.json)
COMPONENT_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
# The startup check compares installed and published release versions rather
# than source commits, so unreleased main commits do not disable a release.
APP_VERSION := $(shell python3 "$(COMPONENT_DIR)/../scripts/manifest-version.py" --manifest "$(RELEASE_MANIFEST)" --app watchlistd 2>/dev/null)
APP_BUILD_CHANNEL ?= development
export COMMONUI_BUILD_INFO_COMMIT := $(GIT_COMMIT)$(GIT_DIRTY)
export COMMONUI_BUILD_INFO_BRANCH := $(GIT_BRANCH)
export COMMONUI_BUILD_INFO_CHANNEL := $(APP_BUILD_CHANNEL)
CHECKOUT_ROOT := $(shell git rev-parse --show-toplevel 2>/dev/null || echo $(abspath ../..))
GIT_PREFIX := $(shell git rev-parse --show-prefix 2>/dev/null)
OASDIFF_SPEC_PATH := $(GIT_PREFIX)openapi.yaml
# The contract revision is computed in the build line, after --write has
# published it: make expands VERSION_LDFLAGS before the recipe runs.
VERSION_LDFLAGS = -X $(VERSION_PKG).GitCommit=$(GIT_COMMIT)$(GIT_DIRTY) \
	-X $(VERSION_PKG).GitBranch=$(GIT_BRANCH) \
	-X $(VERSION_PKG).Version=$(APP_VERSION) \
	-X $(VERSION_PKG).BuildChannel=$(APP_BUILD_CHANNEL) \
	-X '$(VERSION_PKG).CheckoutDir=$(CHECKOUT_ROOT)'

.PHONY: build build-protectctl install test test-race test-race-stress test-deadlock test-fuzz test-fuzz-smoke \
	lint vulncheck precheck precheck-advisory precheck-nil test-verbose fmt \
	check-test-time-sleep deadcode oasdiff-breaking verify-codegen \
	generate-watchlist-api generate-watchlist-userscript-api
DEV_TAGS := $(if $(filter 1 true yes on,$(DEV)),-tags dev,)

build: api/gen.go build-protectctl
	@mkdir -p "$(dir $(BINARY))"
	@set -eu; \
	revision="$$(bash ../scripts/contract-revision.sh)"; \
	test -n "$$revision"; \
	CGO_ENABLED=0 go build $(DEV_TAGS) -trimpath -ldflags="-s -w $(VERSION_LDFLAGS) \
		-X $(VERSION_PKG).ContractRevision=$$revision" \
		-o "$(BINARY)" ./cmd/watchlistd

build-protectctl:
	@mkdir -p "$(dir $(PROTECTCTL))"
	CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o "$(PROTECTCTL)" ./cmd/omnitray-protectctl

install: build
	$(call install_sync_gate)
	$(call install_binary,$(BINARY),$(INSTALLDIR)/watchlistd,,$(call mark_user_unit_changed,$(UNIT)))
	$(call install_binary,$(PROTECTCTL),$(INSTALLDIR)/omnitray-protectctl)
	$(call install_symlink,$(UNIT),$(UNIT_DEST))
	python3 ../scripts/write_build_info.py --app-id watchlistd --install-dir "$(INSTALLDIR)"
	$(call reconcile_user_unit,$(UNIT))

# -shuffle=on runs the cases in a random order, so a test that only passes
# because a previous one left package-level state behind fails here instead of
# on a morning when the ordering happened to differ. The timeouts bound a hung
# suite, not a slow machine: a concurrent C++ superbuild or a sanitizer run can
# double a suite's wall clock without anything being wrong.
test:
	go test -shuffle=on -count=1 -timeout 300s ./...

test-race:
	go test -race -shuffle=on -cpu=1,4 -count=1 -timeout 600s ./...

test-race-stress:
	go test -race -cpu=1,4 -count=3 -timeout 600s \
		-run 'Test.*(Concurrent|Race|Parallel|Broadcast|Subscribe|Shutdown|Trash|Lock|MemoryPiece|SerializesAddReap)' .

test-deadlock:
	go test -tags deadlock -shuffle=on -count=1 -timeout 600s \
		-run 'Test.*(Concurrent|Race|Parallel|Broadcast|Subscribe|Shutdown|Trash|Lock|MemoryPiece|SerializesAddReap)' ./...

FUZZ_TARGETS := FuzzParseSeasonNumber FuzzBuildWatchOrderSeasons FuzzParseMpvHistoryLine \
	FuzzParseTorrentStreamURL FuzzDecodeEvent FuzzReplayEvents FuzzDecodeEventAndApply \
	FuzzSafeJoin FuzzSafeJoinAndPathWithin FuzzEscapeHref FuzzParseJackett FuzzParseNyaa \
	FuzzParsePirateBay FuzzParseRutor FuzzCleanHTMLSummary FuzzApplyWatchOrderPatch FuzzMergeItemPayload

test-fuzz:
	@set -eu; for target in $(FUZZ_TARGETS); do \
		echo "=== Fuzzing $$target (10s) ==="; \
		go test -run='^$$' -fuzz="^$$target$$" -fuzztime=10s -parallel=1 .; \
	done

test-fuzz-smoke: test-fuzz

GOLANGCI_LINT ?= golangci-lint
GOVULNCHECK ?= govulncheck
GOSEC ?= gosec
NILAWAY ?= nilaway
GOSEC_EXCLUDE ?= G304,G204,G115,G702,G703

lint: check-test-time-sleep
	go vet ./...
	$(GOLANGCI_LINT) run ./...

vulncheck:
	$(GOVULNCHECK) ./...

precheck: lint vulncheck precheck-nil
	$(GOSEC) -quiet -fmt=text -exclude=$(GOSEC_EXCLUDE) ./...

# These broad reports include generated-code warnings and public APIs consumed
# by other executables, so keep them visible without blocking every change.
precheck-advisory:
	$(SHADOW) ./...
	$(DEADCODE) -test ./...

# NilAway is clean across hand-written production code, so keep it in the gate.
precheck-nil:
	$(NILAWAY) -include-pkgs=github.com/actions-bot-builder/dotfiles/watchlistd -exclude-test-files \
		-exclude-errors-in-files="$(CURDIR)/api/gen.go,$(CURDIR)/anilist/generated.go" ./...

SHADOW ?= shadow
DEADCODE ?= deadcode
OASDIFF ?= oasdiff

# The virtual-time suite is the only intentional test-side time.Sleep use.
check-test-time-sleep:
	@if rg -n 'time\.Sleep\(' --glob '*_test.go' --glob '!synctest_concurrency_test.go' .; then \
		echo "time.Sleep is only allowed in synctest_concurrency_test.go" >&2; exit 1; \
	fi

deadcode:
	$(DEADCODE) ./...

# OASDIFF_BASE is a Git ref, for example origin/main. The ignore file records
# the intentional request hardening and nullable provider response corrections;
# other breaking contract changes remain errors.
oasdiff-breaking:
	@test -n "$(OASDIFF_BASE)" || { echo "OASDIFF_BASE must name the comparison ref" >&2; exit 2; }
	$(OASDIFF) breaking "$(OASDIFF_BASE):$(OASDIFF_SPEC_PATH)" openapi.yaml \
		--err-ignore .oasdiff-ignore --fail-on ERR

test-verbose:
	go test -shuffle=on -count=1 -timeout 300s -v ./...

fmt:
	gofmt -w .

generate-watchlist-api:
	go generate

# Checked-in generated API sources are consumed by builds as-is. Regenerate
# deliberately with `make generate-watchlist-api`; checkout mtimes must not
# trigger a networked generator in a release build.
api/gen.go:
	@test -s "$@" || { echo "missing generated API; run make generate-watchlist-api" >&2; exit 1; }

$(USERSCRIPT_API_GENERATOR): $(USERSCRIPT_API_SOURCES) go.mod go.sum
	@mkdir -p "$(dir $@)"
	go build -o "$@" ./cmd/gen-userscript-api

generate-watchlist-userscript-api: $(USERSCRIPT_API_GENERATOR)
	"$<" -spec openapi.yaml -out "$(USERSCRIPT_API_OUTPUT)" \
		-api-client-out "$(USERSCRIPT_API_CLIENT_OUTPUT)" -cpp-out "$(CPP_API_OUTPUT)"

# Regenerate in a temporary copy so verification can leave the checkout untouched. The public userscript API client is always checked from its
# app-owned source path, independent of the private bundle output directory.
verify-codegen:
	@set -eu; \
	tmp=$$(mktemp -d); \
	trap 'rm -rf "$$tmp"' EXIT; \
	mkdir "$$tmp/watchlistd"; \
	tar --exclude=./build --exclude=./.git -cf - . | tar -xf - -C "$$tmp/watchlistd"; \
	ln -s "$(abspath ../libs)" "$(abspath ../rclone-go)" "$$tmp/"; \
	(cd "$$tmp/watchlistd" && go generate ./...); \
	for file in api/gen.go anilist/generated.go; do diff -u "$$file" "$$tmp/watchlistd/$$file"; done; \
	$(MAKE) generate-watchlist-userscript-api USERSCRIPT_API_OUTPUT="$$tmp/watchlist-api.js" USERSCRIPT_API_CLIENT_OUTPUT="$$tmp/api-client.js" CPP_API_OUTPUT="$$tmp/watchlistapiclient.h"; \
	for pair in "$(USERSCRIPT_API_OUTPUT):$$tmp/watchlist-api.js" "$(USERSCRIPT_API_CLIENT_OUTPUT):$$tmp/api-client.js" "$(CPP_API_OUTPUT):$$tmp/watchlistapiclient.h"; do \
		output=$${pair%%:*}; generated=$${pair#*:}; \
		test -s "$$output" || { echo "missing generated API output: $$output" >&2; exit 1; }; \
		cmp -s "$$generated" "$$output" || { diff -u "$$output" "$$generated"; exit 1; }; \
	done; \
	bash ../scripts/contract-revision.sh --check
