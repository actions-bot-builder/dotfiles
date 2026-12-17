// Reads and writes the contract revision marker shared with clients.

package watchlist

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/version"
)

// contractMarkerName must stay in the cache directory: the config directory is
// synced between machines, and a stale one would overwrite the revision the
// up-to-date machine's client compares against.
const contractMarkerName = "contract.json"

// Only revision is compared; the other fields are for debugging a mismatch.
type contractMarker struct {
	Revision    string `json:"revision"`
	BuildCommit string `json:"build_commit"`
	WrittenAt   string `json:"written_at"`
}

// ContractMarkerPath is where RecordContractRevision writes and mymedia reads.
func ContractMarkerPath() (string, error) {
	cacheDir, err := os.UserCacheDir()
	if err != nil {
		return "", fmt.Errorf("resolve cache directory: %w", err)
	}
	return filepath.Join(cacheDir, mymediaDirName, contractMarkerName), nil
}

// RecordContractRevision publishes the build's contract so incompatible clients
// can refuse shared-file writes. Unstamped builds leave the marker untouched.
func RecordContractRevision() error {
	revision := strings.TrimSpace(version.ContractRevision)
	if !version.IsStampedRevision(revision) {
		return nil
	}

	path, err := ContractMarkerPath()
	if err != nil {
		return err
	}
	directory := filepath.Dir(path)
	if err := os.MkdirAll(directory, 0o750); err != nil {
		return fmt.Errorf("create %s: %w", directory, err)
	}

	payload, err := json.MarshalIndent(contractMarker{
		Revision:    revision,
		BuildCommit: version.GitCommit,
		WrittenAt:   time.Now().UTC().Format(time.RFC3339),
	}, "", "  ")
	if err != nil {
		return fmt.Errorf("encode contract marker: %w", err)
	}
	payload = append(payload, '\n')

	// Written beside the target and renamed, so a reader never sees half a marker.
	temporary, err := os.CreateTemp(directory, ".contract-*.json")
	if err != nil {
		return fmt.Errorf("create temporary marker: %w", err)
	}
	temporaryPath := temporary.Name()
	defer func() { _ = os.Remove(temporaryPath) }()

	if _, err := temporary.Write(payload); err != nil {
		_ = temporary.Close()
		return fmt.Errorf("write marker: %w", err)
	}
	if err := temporary.Close(); err != nil {
		return fmt.Errorf("close marker: %w", err)
	}
	// Deliberately group- and world-readable: the marker is published so that
	// other tools on the machine can read the revision this build stamps.
	if err := os.Chmod(temporaryPath, 0o644); err != nil { // #nosec G302 -- published contract marker
		return fmt.Errorf("chmod marker: %w", err)
	}
	if err := os.Rename(temporaryPath, path); err != nil {
		return fmt.Errorf("publish marker: %w", err)
	}
	return nil
}
