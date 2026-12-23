package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestThemeAliasesGenerateSharedCppAndQmlMaps(t *testing.T) {
	path := filepath.Join(t.TempDir(), "aliases.json")
	if err := os.WriteFile(path, []byte(`{"aliases":[{"alias":"@old","target":"@current"}]}`), 0o600); err != nil {
		t.Fatal(err)
	}
	aliases, err := LoadThemeAliases(path)
	if err != nil {
		t.Fatal(err)
	}
	cpp := RenderThemeAliasesCpp(aliases)
	qml := RenderThemeAliasesQml(aliases)
	for _, output := range []string{cpp, qml} {
		if !strings.Contains(output, "@old") || !strings.Contains(output, "@current") {
			t.Fatalf("generated alias output does not contain mapping: %s", output)
		}
	}
}

func TestThemeAliasesRejectCycles(t *testing.T) {
	path := filepath.Join(t.TempDir(), "aliases.json")
	if err := os.WriteFile(path, []byte(`{"aliases":[{"alias":"@a","target":"@b"},{"alias":"@b","target":"@a"}]}`), 0o600); err != nil {
		t.Fatal(err)
	}
	if _, err := LoadThemeAliases(path); err == nil {
		t.Fatal("expected alias cycle to fail validation")
	}
}
