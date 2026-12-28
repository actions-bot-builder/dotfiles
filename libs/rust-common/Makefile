LOCK_FLAG := $(if $(wildcard Cargo.lock),--locked,)
.DEFAULT_GOAL := test

.PHONY: test check fmt fmt-check

test:
	cargo test $(LOCK_FLAG) -- --test-threads=1

check:
	cargo check $(LOCK_FLAG) --all-targets

fmt:
	cargo fmt

fmt-check:
	cargo fmt -- --check
