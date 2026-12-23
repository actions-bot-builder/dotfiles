// Tracks Dolphin pending sync state per root.

package watcher

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"os"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

type dolphinPendingRoot struct {
	Path    string   `json:"path"`
	Pending []string `json:"pending,omitempty"`
}

type dolphinPendingState struct {
	Roots []dolphinPendingRoot `json:"roots"`
}

func loadDolphinPendingState(path string) map[string][]string {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil
	}

	var state dolphinPendingState
	if err := json.Unmarshal(data, &state); err != nil {
		backupPath, preserveErr := preserveCorruptPendingState(path, data)
		if preserveErr != nil {
			slog.Error("Failed to preserve corrupt dolphin pending-state cache", "path", path, "error", preserveErr)
		} else {
			slog.Warn("Corrupt dolphin pending-state cache preserved", "path", path, "backup", backupPath, "error", err)
		}
		return nil
	}

	pending := make(map[string][]string)
	for _, root := range state.Roots {
		if root.Path == "" || len(root.Pending) == 0 {
			continue
		}
		pending[root.Path] = append([]string(nil), root.Pending...)
	}
	if len(pending) == 0 {
		return nil
	}
	return pending
}

// preserveCorruptPendingState copies the unreadable cache next to itself as
// path.corrupt (then .corrupt.1, ...) and removes the original.
func preserveCorruptPendingState(path string, data []byte) (string, error) {
	for index := 0; ; index++ {
		backupPath := path + ".corrupt"
		if index > 0 {
			backupPath = fmt.Sprintf("%s.corrupt.%d", path, index)
		}
		err := omnitray.WriteFileExclusive(backupPath, data, 0o600)
		if errors.Is(err, os.ErrExist) {
			continue
		}
		if err != nil {
			return "", fmt.Errorf("write backup %s: %w", backupPath, err)
		}
		if err := os.Remove(path); err != nil {
			return backupPath, fmt.Errorf("remove corrupt source %s after backup: %w", path, err)
		}
		return backupPath, nil
	}
}

func preserveCorruptPendingStateFile(path string) error {
	data, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("read pending-state file %s: %w", path, err)
	}
	var state dolphinPendingState
	if json.Unmarshal(data, &state) == nil {
		return nil
	}
	backupPath, err := preserveCorruptPendingState(path, data)
	if err != nil {
		return err
	}
	slog.Warn("Corrupt dolphin pending-state cache preserved", "path", path, "backup", backupPath)
	return nil
}

func (w *Watcher) exportDolphinPendingState() error {
	if w.Cfg.StatusDir == "" {
		return nil // no status dir configured (e.g. unit tests that don't need disk I/O)
	}
	state := dolphinPendingState{}

	w.mu.RLock()
	for localPath, rs := range w.state.remotes {
		pending := sortedPendingPaths(rs.PendingPaths)
		if len(pending) == 0 {
			continue
		}
		state.Roots = append(state.Roots, dolphinPendingRoot{
			Path:    localPath,
			Pending: pending,
		})
	}
	w.mu.RUnlock()

	path := config.DolphinPendingStatePath(w.Cfg.StatusDir)
	if err := preserveCorruptPendingStateFile(path); err != nil {
		return fmt.Errorf("preserve corrupt pending-state file %s: %w", path, err)
	}
	if len(state.Roots) == 0 {
		if err := os.Remove(path); err != nil && !os.IsNotExist(err) {
			return fmt.Errorf("remove pending-state file %s: %w", path, err)
		}
		return nil
	}

	data, err := json.MarshalIndent(state, "", "  ")
	if err != nil {
		return fmt.Errorf("serialize pending-state file %s: %w", path, err)
	}
	if existing, err := os.ReadFile(path); err == nil && bytes.Equal(existing, data) {
		return nil
	}
	if err := omnitray.WriteFileAtomic(path, data, 0o644); err != nil {
		return fmt.Errorf("write pending-state file %s: %w", path, err)
	}
	return nil
}
