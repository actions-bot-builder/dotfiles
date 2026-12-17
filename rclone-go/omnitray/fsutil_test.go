package omnitray

import (
	"os"
	"path/filepath"
	"testing"
)

// A second allocation at the same timestamp must pick a suffixed name.
func TestUniquePathAvoidsOverwritingExistingFiles(t *testing.T) {
	dir := t.TempDir()
	stamp := "20261019T120000.000000000"

	first, err := UniquePath(dir, stamp, ".jsonl")
	if err != nil {
		t.Fatalf("unique path: %v", err)
	}
	if want := filepath.Join(dir, stamp+".jsonl"); first != want {
		t.Fatalf("first = %q, want %q", first, want)
	}
	if err := os.WriteFile(first, []byte("first"), 0o644); err != nil {
		t.Fatalf("write first: %v", err)
	}

	second, err := UniquePath(dir, stamp, ".jsonl")
	if err != nil {
		t.Fatalf("second unique path: %v", err)
	}
	if want := filepath.Join(dir, stamp+"-1.jsonl"); second != want {
		t.Fatalf("second = %q, want %q", second, want)
	}
	if err := os.WriteFile(second, []byte("second"), 0o644); err != nil {
		t.Fatalf("write second: %v", err)
	}

	third, err := UniquePath(dir, stamp, ".jsonl")
	if err != nil {
		t.Fatalf("third unique path: %v", err)
	}
	if want := filepath.Join(dir, stamp+"-2.jsonl"); third != want {
		t.Fatalf("third = %q, want %q", third, want)
	}
}

func TestWriteFileAtomicCreatesParentsAndReplaces(t *testing.T) {
	path := filepath.Join(t.TempDir(), "nested", "state.json")
	if err := WriteFileAtomic(path, []byte("one"), 0o644); err != nil {
		t.Fatalf("initial write: %v", err)
	}
	if err := WriteFileAtomic(path, []byte("two"), 0o600); err != nil {
		t.Fatalf("rewrite: %v", err)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf("read: %v", err)
	}
	if string(data) != "two" {
		t.Fatalf("content = %q, want %q", data, "two")
	}
}

func TestQuarantineFileRenamesIntoRecoveryDir(t *testing.T) {
	root := t.TempDir()
	src := filepath.Join(root, "snapshot.json")
	if err := os.WriteFile(src, []byte("corrupt"), 0o644); err != nil {
		t.Fatalf("write source: %v", err)
	}
	dest, err := QuarantineFile(src, filepath.Join(root, "recovery"), "snapshot", ".json")
	if err != nil {
		t.Fatalf("quarantine: %v", err)
	}
	if filepath.Dir(dest) != filepath.Join(root, "recovery") {
		t.Fatalf("quarantine landed outside recovery dir: %q", dest)
	}
	data, err := os.ReadFile(dest)
	if err != nil {
		t.Fatalf("read quarantined file: %v", err)
	}
	if string(data) != "corrupt" {
		t.Fatalf("quarantined content = %q, want %q", data, "corrupt")
	}
	if _, err := os.Stat(src); !os.IsNotExist(err) {
		t.Fatalf("source still exists after quarantine")
	}
}
