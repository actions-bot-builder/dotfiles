package main

import (
	"encoding/json"
	"testing"
)

func TestChromeThemeIsDeterministic(t *testing.T) {
	resolved := resolveRepositoryTokens(t)
	first, err := RenderChromeTheme(resolved)
	if err != nil {
		t.Fatal(err)
	}
	second, err := RenderChromeTheme(resolved)
	if err != nil {
		t.Fatal(err)
	}
	if first != second {
		t.Fatal("Chrome theme output is not deterministic")
	}
}

func TestChromeThemeManifest(t *testing.T) {
	resolved := resolveRepositoryTokens(t)
	content, err := RenderChromeTheme(resolved)
	if err != nil {
		t.Fatal(err)
	}

	var manifest struct {
		ManifestVersion int    `json:"manifest_version"`
		Name            string `json:"name"`
		Version         string `json:"version"`
		Theme           struct {
			Colors map[string][]int `json:"colors"`
		} `json:"theme"`
	}
	if err := json.Unmarshal([]byte(content), &manifest); err != nil {
		t.Fatal(err)
	}
	if manifest.ManifestVersion != 3 || manifest.Name != "CommonUI Kanagawa Wave" || manifest.Version != "1.0" {
		t.Fatalf("invalid Chrome theme metadata: %+v", manifest)
	}
	if len(manifest.Theme.Colors) != len(chromeColorTokens) {
		t.Fatal("Chrome theme is missing color roles")
	}
	for role, token := range chromeColorTokens {
		c, err := zedSemanticColor(resolved, token)
		if err != nil {
			t.Fatal(err)
		}
		want := [3]int{int(c.R), int(c.G), int(c.B)}
		got := manifest.Theme.Colors[role]
		if len(got) != 3 {
			t.Fatalf("%s: expected three RGB components, got %v", role, got)
		}
		for i, component := range got {
			if component < 0 || component > 255 || component != want[i] {
				t.Errorf("%s: got %v, want %v", role, got, want)
				break
			}
		}
	}
}

func TestChromeThemeRejectsMissingTokens(t *testing.T) {
	resolved := resolveRepositoryTokens(t)
	delete(resolved.Tokens, "semantic.color.text.primary")
	if _, err := RenderChromeTheme(resolved); err == nil {
		t.Fatal("expected an error for a missing Chrome theme color token")
	}
}

func TestChromeThemeRejectsNilDocument(t *testing.T) {
	if _, err := RenderChromeTheme(nil); err == nil {
		t.Fatal("expected an error for a nil resolved document")
	}
}
