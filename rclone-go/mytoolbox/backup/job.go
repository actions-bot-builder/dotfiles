// Backup job state, checksum comparison and sync execution.

package backup

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

var (
	// ErrSourceMissing is returned when a configured source file is absent.
	ErrSourceMissing = errors.New("backup source does not exist")
	// ErrChecksumMissing is returned when a JSON document has no root checksum.
	ErrChecksumMissing = errors.New("JSON document has no root checksum")
)

// JobState is an immutable snapshot of a backup job for menu rendering.
type JobState struct {
	Name        string
	Source      string
	Destination string
	Strategy    config.BackupStrategy
	LastSync    time.Time
	LastError   string
}

// Job copies one configured source file to its destination.
type Job struct {
	cfg config.BackupJob

	syncMu sync.Mutex
	mu     sync.RWMutex
	state  JobState
}

// NewJob creates a Job from its configuration, filling in defaults.
func NewJob(cfg config.BackupJob) *Job {
	if strings.TrimSpace(string(cfg.Strategy)) == "" {
		cfg.Strategy = config.BackupStrategySHA256
	}
	if cfg.Debounce <= 0 {
		cfg.Debounce = config.DefaultBackupDebounce
	}
	return &Job{
		cfg: cfg,
		state: JobState{
			Name:        cfg.Name,
			Source:      cfg.Source,
			Destination: cfg.Destination,
			Strategy:    cfg.Strategy,
		},
	}
}

func (j *Job) Config() config.BackupJob {
	return j.cfg
}

// State returns a copy of the current job state.
func (j *Job) State() JobState {
	j.mu.RLock()
	defer j.mu.RUnlock()
	return j.state
}

func (j *Job) setError(err error) {
	j.mu.Lock()
	defer j.mu.Unlock()
	if err == nil {
		j.state.LastError = ""
		return
	}
	j.state.LastError = err.Error()
}

// Sync compares the source and destination and copies the source when they
// differ. It returns true when a copy happened. Errors are also recorded in
// the job state so the tray can surface them.
func (j *Job) Sync(ctx context.Context) (bool, error) {
	j.syncMu.Lock()
	defer j.syncMu.Unlock()

	if err := ctx.Err(); err != nil {
		return false, err
	}

	differs, err := differ(j.cfg.Strategy, j.cfg.Source, j.cfg.Destination)
	if err != nil {
		j.setError(err)
		return false, err
	}
	if !differs {
		j.setError(nil)
		return false, nil
	}

	if err := copyAtomic(j.cfg.Source, j.cfg.Destination); err != nil {
		j.setError(err)
		return false, err
	}

	j.mu.Lock()
	j.state.LastSync = time.Now()
	j.state.LastError = ""
	j.mu.Unlock()

	slog.Info(
		"Backup: copied file",
		"job", j.cfg.Name,
		"source", j.cfg.Source,
		"destination", j.cfg.Destination,
	)
	return true, nil
}

// differ reports whether source and destination should be considered
// different. A missing destination always differs, so the first sync is a
// plain copy.
func differ(strategy config.BackupStrategy, source, destination string) (bool, error) {
	srcInfo, err := os.Stat(source)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return false, fmt.Errorf("%w: %s", ErrSourceMissing, source)
		}
		return false, fmt.Errorf("stat source %s: %w", source, err)
	}
	if srcInfo.IsDir() {
		return false, fmt.Errorf("backup source %s is a directory", source)
	}

	// Validate the source comparison key before deciding anything, so a
	// malformed source (for example JSON without a root checksum) is reported
	// instead of being copied blindly on the first run.
	srcKey, err := comparisonKey(strategy, source)
	if err != nil {
		return false, err
	}

	dstInfo, err := os.Stat(destination)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return true, nil
		}
		return false, fmt.Errorf("stat destination %s: %w", destination, err)
	}
	if dstInfo.IsDir() {
		return false, fmt.Errorf("backup destination %s is a directory", destination)
	}

	dstKey, err := comparisonKey(strategy, destination)
	if err != nil {
		// A corrupt or stale destination must not block the backup; the source
		// is authoritative once its own key parsed.
		slog.Warn(
			"Backup: destination has no usable comparison key; replacing it",
			"destination", destination,
			"error", err,
		)
		return true, nil
	}
	return srcKey != dstKey, nil
}

// comparisonKey returns the value used to decide whether a source and
// destination differ.
func comparisonKey(strategy config.BackupStrategy, path string) (string, error) {
	switch strategy {
	case config.BackupStrategyJSONRootChecksum:
		return jsonRootChecksum(path)
	case config.BackupStrategySHA256:
		sum, err := fileSHA256(path)
		if err != nil {
			return "", err
		}
		return hex.EncodeToString(sum[:]), nil
	default:
		return "", fmt.Errorf("unknown backup strategy %q", strategy)
	}
}

type checksumDocument struct {
	Checksum string `json:"checksum"`
}

// measured as the cheapest option.
func jsonRootChecksum(path string) (string, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return "", fmt.Errorf("read %s: %w", path, err)
	}

	var doc checksumDocument
	if err := json.Unmarshal(data, &doc); err != nil {
		return "", fmt.Errorf("parse %s: %w", path, err)
	}

	checksum := strings.TrimSpace(doc.Checksum)
	if checksum == "" {
		return "", fmt.Errorf("%w: %s", ErrChecksumMissing, path)
	}
	return checksum, nil
}

func fileSHA256(path string) ([sha256.Size]byte, error) {
	var result [sha256.Size]byte

	file, err := os.Open(path)
	if err != nil {
		return result, fmt.Errorf("open %s: %w", path, err)
	}
	defer func() { _ = file.Close() }()

	hash := sha256.New()
	if _, err := io.Copy(hash, file); err != nil {
		return result, fmt.Errorf("hash %s: %w", path, err)
	}
	copy(result[:], hash.Sum(nil))
	return result, nil
}

func copyAtomic(source, destination string) error {
	info, err := os.Stat(source)
	if err != nil {
		return fmt.Errorf("stat source %s: %w", source, err)
	}

	dir := filepath.Dir(destination)
	if err := os.MkdirAll(dir, 0o750); err != nil {
		return fmt.Errorf("create destination directory %s: %w", dir, err)
	}

	tmp, err := os.CreateTemp(dir, "."+filepath.Base(destination)+".tmp-*")
	if err != nil {
		return fmt.Errorf("create temporary file in %s: %w", dir, err)
	}
	tmpName := tmp.Name()
	cleanup := func() {
		_ = tmp.Close()
		_ = os.Remove(tmpName)
	}

	src, err := os.Open(source)
	if err != nil {
		cleanup()
		return fmt.Errorf("open source %s: %w", source, err)
	}
	_, copyErr := io.Copy(tmp, src)
	closeSrcErr := src.Close()
	if copyErr != nil {
		cleanup()
		return fmt.Errorf("copy %s: %w", source, copyErr)
	}
	if closeSrcErr != nil {
		cleanup()
		return fmt.Errorf("close source %s: %w", source, closeSrcErr)
	}
	if err := tmp.Sync(); err != nil {
		cleanup()
		return fmt.Errorf("sync temporary file: %w", err)
	}
	if err := tmp.Chmod(info.Mode().Perm()); err != nil {
		cleanup()
		return fmt.Errorf("chmod temporary file: %w", err)
	}
	if err := tmp.Close(); err != nil {
		_ = os.Remove(tmpName)
		return fmt.Errorf("close temporary file: %w", err)
	}
	if err := os.Rename(tmpName, destination); err != nil {
		_ = os.Remove(tmpName)
		return fmt.Errorf("replace %s: %w", destination, err)
	}
	return nil
}
