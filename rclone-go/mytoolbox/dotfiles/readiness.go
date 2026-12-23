// Reads and validates the dotfiles-sync readiness marker.

package dotfiles

import (
	"bytes"
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	readinessStateDirectory = "commonui-apps-launcher"
	readinessMarkerFilename = "dotfiles-sync-ready.json"
	readinessSchemaVersion  = 1
)

var readinessRevisionPattern = regexp.MustCompile(`^[0-9a-f]{40}$`)

func readinessMarkerPath() string {
	raw := strings.TrimSpace(os.Getenv("XDG_STATE_HOME"))
	var base string
	if raw != "" {
		expanded := omnitray.ExpandPath(raw)
		if !filepath.IsAbs(expanded) {
			return ""
		}
		base = expanded
	} else {
		home, err := os.UserHomeDir()
		if err != nil || home == "" {
			return ""
		}
		base = filepath.Join(home, ".local", "state")
	}
	return filepath.Join(base, readinessStateDirectory, readinessMarkerFilename)
}

func readinessCanonicalRepo(repoPath string) string {
	expanded := omnitray.ExpandPath(strings.TrimSpace(repoPath))
	if expanded == "" {
		return ""
	}
	absolute, err := filepath.Abs(expanded)
	if err != nil {
		return ""
	}
	if resolved, resolveErr := filepath.EvalSymlinks(absolute); resolveErr == nil {
		return resolved
	}
	return absolute
}

func readinessBootID() string {
	value, err := os.ReadFile("/proc/sys/kernel/random/boot_id")
	if err == nil {
		if bootID := strings.TrimSpace(string(value)); bootID != "" {
			return bootID
		}
	}
	return strings.TrimSpace(os.Getenv("DOTFILES_SYNC_BOOT_ID"))
}

func readinessIntField(document map[string]any, key string) (int64, bool) {
	value, ok := document[key].(json.Number)
	if !ok {
		return 0, false
	}
	parsed, err := strconv.ParseInt(string(value), 10, 64)
	if err != nil || parsed < 0 {
		return 0, false
	}
	return parsed, true
}

func readinessStringField(document map[string]any, key string) (string, bool) {
	value, ok := document[key].(string)
	return value, ok
}

// readinessConfirmedForBoot reports whether the launch gate already completed
// a verified sync for this repository during the current boot. The gate
// validates the working tree locally before writing this marker, and later
// watcher sync activity is allowed to move HEAD or leave local edits without
// revoking boot readiness.
func readinessConfirmedForBoot(repoPath string) bool {
	markerPath := readinessMarkerPath()
	if markerPath == "" {
		return false
	}
	repo := readinessCanonicalRepo(repoPath)
	if repo == "" {
		return false
	}
	bootID := readinessBootID()
	if bootID == "" {
		return false
	}
	info, err := os.Lstat(markerPath)
	if err != nil || !info.Mode().IsRegular() {
		return false
	}
	data, err := os.ReadFile(markerPath)
	if err != nil {
		return false
	}
	decoder := json.NewDecoder(bytes.NewReader(data))
	decoder.UseNumber()
	var document map[string]any
	if err := decoder.Decode(&document); err != nil {
		return false
	}
	var trailing any
	if err := decoder.Decode(&trailing); err != io.EOF {
		return false
	}
	schemaVersion, ok := readinessIntField(document, "schema_version")
	if !ok || schemaVersion != readinessSchemaVersion {
		return false
	}
	result, _ := readinessStringField(document, "result")
	markerRepo, _ := readinessStringField(document, "repo")
	markerBootID, _ := readinessStringField(document, "boot_id")
	if result != "success" || markerRepo != repo || markerBootID != bootID {
		return false
	}
	revision, _ := readinessStringField(document, "revision")
	branch, _ := readinessStringField(document, "branch")
	if !readinessRevisionPattern.MatchString(revision) || strings.TrimSpace(branch) == "" {
		return false
	}
	started, ok := readinessIntField(document, "attempt_started_ns")
	if !ok {
		return false
	}
	completed, ok := readinessIntField(document, "completed_ns")
	if !ok || completed < started {
		return false
	}
	return true
}

func (w *Watcher) bootReadinessConfirmed() bool {
	return readinessConfirmedForBoot(w.repoPath)
}
