SHELL := /bin/bash

MODULES := mytoolbox omnitray omnitray-plugin-api omnitray-rclone-plugin
GOFILES := $(shell find $(MODULES) -type f -name '*.go' | sort)
GOLANGCI_LINT := go tool golangci-lint

.PHONY: help list-modules build test test-race test-verbose bench vet lint fmt fmt-check ci test-one

help:
	@printf '%s\n' \
		'Available targets:' \
		'  build       Build all workspace modules' \
		'  test        Run unit tests in all workspace modules' \
		'  test-race   Run race-enabled tests in all workspace modules' \
		'  test-verbose Run verbose tests in all workspace modules' \
		'  bench       Run benchmarks in all workspace modules' \
		'  vet         Run go vet in all workspace modules' \
		'  lint        Run golangci-lint across all workspace modules' \
		'  fmt         Format all Go files in the workspace' \
		'  fmt-check   Fail if any Go file is not gofmt-formatted' \
		'  ci          Run formatting, vet, build, test, and lint' \
		'  test-one    Run one test in a single module: make test-one MODULE=mytoolbox TEST=TestName'

list-modules:
	@printf '%s\n' $(MODULES)

define RUN_MODULE_TARGET
	@for dir in $(MODULES); do \
		echo "==> $$dir ($(1))"; \
		$(MAKE) -C "$$dir" $(1) || exit $$?; \
	done
endef

build:
	$(call RUN_MODULE_TARGET,build)

test:
	$(call RUN_MODULE_TARGET,test)

test-race:
	$(call RUN_MODULE_TARGET,test-race)

test-verbose:
	@for dir in $(MODULES); do \
		echo "==> $$dir (test-verbose)"; \
		(cd "$$dir" && go test -shuffle=on -count=1 -timeout 300s -v ./...) || exit $$?; \
	done

bench:
	@for dir in $(MODULES); do \
		echo "==> $$dir (bench)"; \
		(cd "$$dir" && go test -run=^$$ -bench=. -benchmem ./...) || exit $$?; \
	done

vet:
	$(call RUN_MODULE_TARGET,vet)

lint:
	@for dir in $(MODULES); do \
		echo "==> $$dir (lint)"; \
		(cd "$$dir" && $(GOLANGCI_LINT) run --config ../.golangci.yml ./...) || exit $$?; \
	done

fmt:
	@gofmt -w $(GOFILES)

fmt-check:
	@diff="$$(gofmt -l $(GOFILES))"; \
	if [ -n "$$diff" ]; then \
		echo "Unformatted files:"; \
		echo "$$diff"; \
		exit 1; \
	fi

test-one:
	@test -n "$(MODULE)" || (echo "Usage: make test-one MODULE=mytoolbox TEST=TestName" && exit 1)
	@test -n "$(TEST)" || (echo "Usage: make test-one MODULE=mytoolbox TEST=TestName" && exit 1)
	$(MAKE) -C "$(MODULE)" test-one TEST="$(TEST)"

ci: fmt-check vet build test lint
