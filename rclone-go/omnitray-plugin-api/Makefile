.PHONY: build test test-race test-verbose test-one clean lint fmt fmt-check vet check publish

all: build

build:
	go build ./...

check:
	go build ./...

test:
	go test -shuffle=on -count=1 -timeout 180s ./...

test-race:
	go test -race -shuffle=on -count=1 -timeout 300s ./...

publish:
	@test -n "$(VERSION)" || (echo "Usage: make publish VERSION=v0.1.0" && exit 1)
	@echo "Push tag $(VERSION) on github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api to release the module."

test-verbose:
	go test -shuffle=on -count=1 -timeout 180s -v ./...

test-one:
	@test -n "$(TEST)" || (echo "Usage: make test-one TEST=TestName" && exit 1)
	go test -count=1 -timeout 60s -run $(TEST) -v ./...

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
