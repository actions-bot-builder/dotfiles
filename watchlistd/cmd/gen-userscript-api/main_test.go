package main

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"
	"time"
)

func TestRunWritesChangesOnly(t *testing.T) {
	spec, err := os.ReadFile("../../openapi.yaml")
	if err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	input := filepath.Join(dir, "openapi.yaml")
	output := filepath.Join(dir, "watchlist-api.js")
	if err := os.WriteFile(input, spec, 0o644); err != nil {
		t.Fatal(err)
	}
	if err := run(input, output); err != nil {
		t.Fatal(err)
	}
	stamp := time.Unix(1_000_000_000, 0)
	if err := os.Chtimes(output, stamp, stamp); err != nil {
		t.Fatal(err)
	}
	if err := run(input, output); err != nil {
		t.Fatal(err)
	}
	info, err := os.Stat(output)
	if err != nil {
		t.Fatal(err)
	}
	if !info.ModTime().Equal(stamp) {
		t.Fatal("identical regeneration replaced the output")
	}

	spec = bytes.Replace(spec, []byte("  /api/ping:"), []byte("  /api/probe:"), 1)
	if err := os.WriteFile(input, spec, 0o644); err != nil {
		t.Fatal(err)
	}
	if err := run(input, output); err != nil {
		t.Fatal(err)
	}
	generated, err := os.ReadFile(output)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Contains(generated, []byte(`return send("GET", "/api/probe");`)) ||
		bytes.Contains(generated, []byte(`"/api/ping"`)) {
		t.Fatal("generated route did not follow the revised spec")
	}
}
