package services

import (
	"os"
	"path/filepath"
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

// A corrupt file must not stop the gallery from opening.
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

// The write is a temp file plus a rename, so a crash cannot leave a truncated
// session behind and the directory keeps no stray temporaries.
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
		if entry.Name() != "session.json" {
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
