// Atomic writes for the small JSON sidecar files.

package core

import (
	"encoding/json/v2"
	"io/fs"
	"os"
	"path/filepath"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

// writeJSONSidecar replaces path with v encoded as indented JSON plus a trailing
// newline, creating the parent directory. Sidecars are the small files beside
// the journal (playlists, caches, ratings, snapshots); one helper keeps every
// writer atomic and every file readable in a diff.
//
// The encoding is deterministic: json/v2 iterates a map in random order, so an
// unchanged save would otherwise rewrite the file with a different byte order.
// The two files whose bytes the revision hashes (watch_orders.json and
// library_state.json) encode outside this helper and pass the option themselves.
func WriteJSONSidecar(path string, v any, opts ...json.Options) error {
	data, err := MarshalIndent(v, append([]json.Options{json.Deterministic(true)}, opts...)...)
	if err != nil {
		return err
	}
	return WriteFileAtomicInDir(path, append(data, '\n'), 0o755, 0o644)
}

func WriteFileAtomicInDir(path string, data []byte, dirPerm, filePerm fs.FileMode) error {
	if err := os.MkdirAll(filepath.Dir(path), dirPerm); err != nil {
		return err
	}
	return omnitray.WriteFileAtomic(path, data, filePerm)
}
