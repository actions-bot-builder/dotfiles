.PHONY: all test clean check validate

all:
	go run ./cmd/designtokens

test:
	go test -v ./...

check:
	go run ./cmd/designtokens --check

validate:
	go run ./cmd/designtokens --validate-only
	go test ./...

clean:
	rm -f generated/rust/tokens.rs generated/design-tokens.bundle.json
