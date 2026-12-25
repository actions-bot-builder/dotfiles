package services

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestGetReturnsDefaultsWhenTheFileIsMissing(t *testing.T) {
	settings := newSettingsServiceAt(filepath.Join(t.TempDir(), "session.json"))

	session, err := settings.Get()
	if err != nil {
		t.Fatalf("Get failed: %v", err)
	}
	if session != DefaultSession() {
		t.Fatalf("expected the defaults, got %+v", session)
	}
}

func TestSaveAndGetRoundTrip(t *testing.T) {
	path := filepath.Join(t.TempDir(), "nested", "session.json")
	settings := newSettingsServiceAt(path)

	want := Session{Page: "theme", Theme: "dark", Score: 8.5, Width: 1400, Height: 900}
	if err := settings.Save(want); err != nil {
		t.Fatalf("Save failed: %v", err)
	}
	if _, err := os.Stat(path); err != nil {
		t.Fatalf("expected the file to exist: %v", err)
	}

	got, err := settings.Get()
	if err != nil {
		t.Fatalf("Get failed: %v", err)
	}
	if got != want {
		t.Fatalf("round trip lost data: %+v vs %+v", got, want)
	}
}

func TestCorruptFileFallsBackToDefaults(t *testing.T) {
	path := filepath.Join(t.TempDir(), "session.json")
	if err := os.WriteFile(path, []byte("{not json"), 0o644); err != nil {
		t.Fatal(err)
	}

	session, err := newSettingsServiceAt(path).Get()
	if err == nil {
		t.Fatal("expected the parse failure to be reported")
	}
	if session != DefaultSession() {
		t.Fatalf("expected the defaults, got %+v", session)
	}
}

func TestSaveNormalisesOutOfRangeValues(t *testing.T) {
	settings := newSettingsServiceAt(filepath.Join(t.TempDir(), "session.json"))

	next := Session{Page: "nope", Theme: "solarized", Score: 42, Width: 10, Height: 100000}
	if err := settings.Save(next); err != nil {
		t.Fatalf("Save failed: %v", err)
	}

	got, err := settings.Get()
	if err != nil {
		t.Fatalf("Get failed: %v", err)
	}
	if got != DefaultSession() {
		t.Fatalf("expected every field to fall back, got %+v", got)
	}
}

func TestSaveLeavesNoTemporaryFiles(t *testing.T) {
	dir := t.TempDir()
	settings := newSettingsServiceAt(filepath.Join(dir, "session.json"))

	if err := settings.Save(DefaultSession()); err != nil {
		t.Fatalf("Save failed: %v", err)
	}

	entries, err := os.ReadDir(dir)
	if err != nil {
		t.Fatal(err)
	}
	for _, entry := range entries {
		if entry.Name() != "session.json" && entry.Name() != "session.json.lock" {
			t.Fatalf("unexpected leftover file: %s", entry.Name())
		}
	}
}

func TestSavePreservesAllGalleryPages(t *testing.T) {
	settings := newSettingsServiceAt(filepath.Join(t.TempDir(), "session.json"))
	for _, page := range []string{"standard", "views", "components", "matrix", "dialogs", "ratings", "theme", "editor"} {
		want := DefaultSession()
		want.Page = page
		if err := settings.Save(want); err != nil {
			t.Fatalf("Save(%q) failed: %v", page, err)
		}
		got, err := settings.Get()
		if err != nil {
			t.Fatalf("Get(%q) failed: %v", page, err)
		}
		if got.Page != page {
			t.Fatalf("page %q was not preserved: got %q", page, got.Page)
		}
	}
}

func TestSaveMigratesLegacySettingsAndPreservesUnknownFields(t *testing.T) {
	path := filepath.Join(t.TempDir(), "session.json")
	legacy := `{"page":"theme","future":{"nested":["keep",42]}}`
	if err := os.WriteFile(path, []byte(legacy), 0o600); err != nil {
		t.Fatal(err)
	}

	settings := newSettingsServiceAt(path)
	want := Session{Page: "editor", Theme: "light", Score: 8, Width: 1500, Height: 950}
	if err := settings.Save(want); err != nil {
		t.Fatalf("Save failed: %v", err)
	}
	got, err := settings.Get()
	if err != nil {
		t.Fatalf("Get failed: %v", err)
	}
	if got != want {
		t.Fatalf("legacy migration lost session data: %+v vs %+v", got, want)
	}

	var document map[string]json.RawMessage
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if err := json.Unmarshal(raw, &document); err != nil {
		t.Fatal(err)
	}
	if string(document["schema_version"]) != "1" {
		t.Fatalf("expected schema_version 1, got %s", document["schema_version"])
	}
	var future struct {
		Nested []any `json:"nested"`
	}
	if err := json.Unmarshal(document["future"], &future); err != nil {
		t.Fatal(err)
	}
	if len(future.Nested) != 2 || future.Nested[0] != "keep" || future.Nested[1] != float64(42) {
		t.Fatalf("unknown nested data was not preserved: %+v", future)
	}
}

func TestFutureOrInvalidRevisionCanBeReadButNeverOverwritten(t *testing.T) {
	for _, revision := range []string{"2", "true", "-1", "1.5", `"1"`} {
		t.Run(strings.ReplaceAll(revision, ".", "_"), func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "session.json")
			original := `{"schema_version":` + revision + `,"page":"theme","theme":"light","score":8,"width":1400,"height":900,"future":"keep"}`
			if err := os.WriteFile(path, []byte(original), 0o600); err != nil {
				t.Fatal(err)
			}

			settings := newSettingsServiceAt(path)
			got, err := settings.Get()
			if err != nil {
				t.Fatalf("Get should safely load known fields: %v", err)
			}
			if got.Page != "theme" || got.Theme != "light" {
				t.Fatalf("known fields were not loaded: %+v", got)
			}
			if err := settings.Save(DefaultSession()); err == nil {
				t.Fatal("Save should refuse an unsupported or invalid schema version")
			}
			raw, err := os.ReadFile(path)
			if err != nil {
				t.Fatal(err)
			}
			if string(raw) != original {
				t.Fatalf("unsupported settings were overwritten: %s", raw)
			}
		})
	}
}

func TestSavePreservesMalformedJSON(t *testing.T) {
	path := filepath.Join(t.TempDir(), "session.json")
	original := "{malformed"
	if err := os.WriteFile(path, []byte(original), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := newSettingsServiceAt(path).Save(DefaultSession()); err == nil {
		t.Fatal("Save should refuse malformed settings")
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if string(raw) != original {
		t.Fatalf("malformed settings were overwritten: %s", raw)
	}
}
