// Handles dotfiles rebase conflicts and automatic conflict recovery.

package dotfiles

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"

	"github.com/samber/lo"
)

// maxRebaseConflictRounds bounds the resolution loop: one round handles the
// conflicts of one replayed commit, and a rebase can replay several.
const maxRebaseConflictRounds = 16

// resolveWatchlistRebaseConflict returns true only when the rebase actually
// finished. Anything short of that (a conflict it may not touch, a failed
// continue/step, the round limit) returns false so the caller aborts and leaves
// git's state intact instead of treating a half-applied rebase as success.
func (w *Watcher) resolveWatchlistRebaseConflict(ctx context.Context) (bool, error) {
	runGit := func(args ...string) ([]byte, error) {
		command := newGitCommand(ctx, w.repoPath, append([]string{"git"}, args...)...)
		output, err := command.CombinedOutput()
		if err != nil {
			return output, fmt.Errorf("git %s: %w: %s", strings.Join(args, " "), err, strings.TrimSpace(string(output)))
		}
		return output, nil
	}
	for round := 1; round <= maxRebaseConflictRounds; round++ {
		paths, err := unmergedConflictPaths(runGit)
		if err != nil {
			return false, err
		}
		if len(paths) == 0 || !allWatchlistConflicts(paths) {
			return false, nil
		}
		if err := w.resolveConflictPaths(runGit, paths); err != nil {
			return false, err
		}
		// A union resolution can end up identical to upstream; then there is
		// nothing to commit and `--continue` stops with "No changes".
		step := "--continue"
		staged, err := hasStagedChanges(ctx, w.repoPath)
		if err != nil {
			return false, err
		}
		if !staged {
			step = "--skip"
		}
		output, stepErr := runRebaseStep(ctx, w.repoPath, step)
		if stepErr == nil {
			return true, nil
		}
		remaining, pathsErr := unmergedConflictPaths(runGit)
		if pathsErr != nil {
			return false, pathsErr
		}
		if len(remaining) == 0 {
			return false, fmt.Errorf("rebase %s after resolving watchlist conflict: %w: %s", step, stepErr, strings.TrimSpace(string(output)))
		}
		// Another commit in the series conflicted; resolve it on the next round.
	}
	return false, fmt.Errorf("rebase still conflicted after %d resolution rounds", maxRebaseConflictRounds)
}

func unmergedConflictPaths(runGit func(...string) ([]byte, error)) ([]string, error) {
	output, err := runGit("diff", "--name-only", "--diff-filter=U")
	if err != nil {
		return nil, err
	}
	// One path per line; a path may contain spaces.
	return lo.FilterMap(strings.Split(string(output), "\n"), func(line string, _ int) (string, bool) {
		line = strings.TrimSpace(line)
		return line, line != ""
	}), nil
}

func allWatchlistConflicts(paths []string) bool {
	for _, path := range paths {
		allowed := path == watchlistSnapshotRelPath ||
			path == watchlistConfigRelPath ||
			path == watchlistCalendarRelPath ||
			path == watchlistMetadataRelPath ||
			(strings.HasPrefix(path, watchlistLeasesPrefix) && strings.HasSuffix(path, ".json")) ||
			(strings.HasPrefix(path, watchlistEventsPrefix) && strings.HasSuffix(path, ".jsonl"))
		if !allowed {
			return false
		}
	}
	return true
}

func (w *Watcher) resolveConflictPaths(runGit func(...string) ([]byte, error), paths []string) error {
	var archived []string
	for _, path := range paths {
		ours, oursErr := runGit("show", ":2:"+path)
		theirs, theirsErr := runGit("show", ":3:"+path)
		var resolved []byte
		var err error
		switch {
		case strings.HasPrefix(path, watchlistEventsPrefix):
			resolved, err = mergeJournalConflictStages(ours, oursErr, theirs, theirsErr)
			if err != nil {
				return fmt.Errorf("merge journal conflict for %s: %w", path, err)
			}
		case path == watchlistMetadataRelPath:
			resolved, err = mergeDerivedMetadataConflictStages(ours, oursErr, theirs, theirsErr)
			if err != nil {
				return fmt.Errorf("merge metadata conflict for %s: %w", path, err)
			}
		case path == watchlistConfigRelPath:
			base, baseErr := runGit("show", ":1:"+path)
			resolved, err = mergeConfigConflictStages(base, baseErr, ours, oursErr, theirs, theirsErr)
			if err != nil {
				return fmt.Errorf("merge config conflict for %s: %w", path, err)
			}
		default:
			resolved, err = selectConflictStage(path, ours, oursErr, theirs, theirsErr)
			if err != nil {
				return fmt.Errorf("select conflict stage for %s: %w", path, err)
			}
		}
		if !strings.HasPrefix(path, watchlistEventsPrefix) {
			// Archive both stages in Git before overwriting with the resolved copy.
			preserved, archiveErr := w.archiveConflictStages(path, ours, oursErr, theirs, theirsErr)
			if archiveErr != nil {
				return fmt.Errorf("preserve conflict stages for %s: %w", path, archiveErr)
			}
			archived = append(archived, preserved...)
		}
		fullPath := filepath.Join(w.repoPath, filepath.FromSlash(path))
		if err := os.MkdirAll(filepath.Dir(fullPath), 0o750); err != nil {
			return err
		}
		if err := os.WriteFile(fullPath, resolved, 0o600); err != nil {
			return err
		}
		if _, err := runGit("add", "--", path); err != nil {
			return err
		}
	}
	for _, path := range archived {
		if _, err := runGit("add", "--", path); err != nil {
			return err
		}
	}
	return nil
}

func runRebaseStep(ctx context.Context, repoPath, step string) ([]byte, error) {
	command := newGitCommand(ctx, repoPath, "git", "rebase", step)
	command.Env = append(command.Env, "GIT_EDITOR=true")
	return command.CombinedOutput()
}

// hasStagedChanges reports whether the index differs from HEAD, which after a
// conflict resolution means the commit still has content to record.
func hasStagedChanges(ctx context.Context, repoPath string) (bool, error) {
	err := newGitCommand(ctx, repoPath, "git", "diff", "--cached", "--quiet").Run()
	if err == nil {
		return false, nil
	}
	var exitErr *exec.ExitError
	if errors.As(err, &exitErr) && exitErr.ExitCode() == 1 {
		return true, nil
	}
	return false, fmt.Errorf("git diff --cached --quiet: %w", err)
}

// mergeConfigConflictStages keeps upstream values for keys changed on both
// hosts and carries forward changes made on only one host. The caller archives
// both stages before writing this resolved document, so overlapping edits
// remain available for manual recovery.
func mergeConfigConflictStages(base []byte, baseErr error, upstream []byte, upstreamErr error, local []byte, localErr error) ([]byte, error) {
	decode := func(data []byte, err error) (map[string]json.RawMessage, error) {
		if err != nil {
			return nil, err
		}
		var object map[string]json.RawMessage
		if err := json.Unmarshal(data, &object); err != nil {
			return nil, err
		}
		if object == nil {
			return nil, errors.New("config must be a JSON object")
		}
		return object, nil
	}
	baseObject, baseDecodeErr := decode(base, baseErr)
	upstreamObject, upstreamDecodeErr := decode(upstream, upstreamErr)
	localObject, localDecodeErr := decode(local, localErr)
	if upstreamDecodeErr != nil && localDecodeErr != nil {
		return nil, fmt.Errorf("neither config conflict stage is readable: upstream: %v; local: %v", upstreamDecodeErr, localDecodeErr)
	}
	if upstreamDecodeErr != nil {
		encoded, err := json.MarshalIndent(localObject, "", "  ")
		if err != nil {
			return nil, err
		}
		return append(encoded, '\n'), nil
	}
	if localDecodeErr != nil {
		encoded, err := json.MarshalIndent(upstreamObject, "", "  ")
		if err != nil {
			return nil, err
		}
		return append(encoded, '\n'), nil
	}
	if baseDecodeErr != nil {
		baseObject = map[string]json.RawMessage{}
	}
	merged := make(map[string]json.RawMessage, len(baseObject)+len(upstreamObject)+len(localObject))
	keys := make(map[string]struct{}, len(merged))
	for key := range baseObject {
		keys[key] = struct{}{}
	}
	for key := range upstreamObject {
		keys[key] = struct{}{}
	}
	for key := range localObject {
		keys[key] = struct{}{}
	}
	for key := range keys {
		baseValue, baseHas := baseObject[key]
		upstreamValue, upstreamHas := upstreamObject[key]
		localValue, localHas := localObject[key]
		switch {
		case equalJSONField(upstreamValue, upstreamHas, localValue, localHas):
			if upstreamHas {
				merged[key] = upstreamValue
			}
		case equalJSONField(upstreamValue, upstreamHas, baseValue, baseHas):
			if localHas {
				merged[key] = localValue
			}
		case equalJSONField(localValue, localHas, baseValue, baseHas):
			if upstreamHas {
				merged[key] = upstreamValue
			}
		default:
			// Both hosts changed this key. Keep upstream in the active config;
			// resolve the local value from the conflict-stage archives.
			if upstreamHas {
				merged[key] = upstreamValue
			}
		}
	}
	encoded, err := json.MarshalIndent(merged, "", "  ")
	if err != nil {
		return nil, err
	}
	return append(encoded, '\n'), nil
}

func equalJSONField(left json.RawMessage, leftPresent bool, right json.RawMessage, rightPresent bool) bool {
	if leftPresent != rightPresent {
		return false
	}
	if !leftPresent {
		return true
	}
	var leftValue, rightValue any
	if json.Unmarshal(left, &leftValue) != nil || json.Unmarshal(right, &rightValue) != nil {
		return bytes.Equal(left, right)
	}
	leftJSON, _ := json.Marshal(leftValue)
	rightJSON, _ := json.Marshal(rightValue)
	return bytes.Equal(leftJSON, rightJSON)
}

// mergeJournalConflictStages unions conflicted journal lines, deduping exact matches.
func mergeJournalConflictStages(ours []byte, oursErr error, theirs []byte, theirsErr error) ([]byte, error) {
	if oursErr != nil && theirsErr != nil {
		return nil, fmt.Errorf("no readable journal conflict stages: %v; %v", oursErr, theirsErr)
	}
	lines := lo.Uniq(lo.Filter(strings.Split(string(ours)+"\n"+string(theirs), "\n"), func(line string, _ int) bool {
		return strings.TrimSpace(line) != ""
	}))
	if len(lines) == 0 {
		return nil, nil
	}
	return []byte(strings.Join(lines, "\n") + "\n"), nil
}

// selectConflictStage chooses upstream by default; parseable JSON beats corrupt stages.
func selectConflictStage(path string, ours []byte, oursErr error, theirs []byte, theirsErr error) ([]byte, error) {
	usableOurs := oursErr == nil && len(ours) > 0
	usableTheirs := theirsErr == nil && len(theirs) > 0
	requiresJSON := strings.HasSuffix(path, ".json")
	parseable := func(data []byte) bool { return !requiresJSON || json.Valid(data) }
	switch {
	case usableOurs && parseable(ours):
		return ours, nil
	case usableTheirs && parseable(theirs):
		return theirs, nil
	case usableOurs:
		return ours, nil
	case usableTheirs:
		return theirs, nil
	default:
		return nil, fmt.Errorf("no readable conflict stages for %s: %v; %v", path, oursErr, theirsErr)
	}
}

// mergeDerivedMetadataConflictStages unions metadata sidecars by show ID; conflicts keep upstream.
func mergeDerivedMetadataConflictStages(ours []byte, oursErr error, theirs []byte, theirsErr error) ([]byte, error) {
	const metadataPath = watchlistMetadataRelPath
	stages := []struct {
		data []byte
		err  error
	}{
		{data: ours, err: oursErr},
		{data: theirs, err: theirsErr},
	}
	parsed := make([]map[string]json.RawMessage, 0, 2)
	for _, stage := range stages {
		if stage.err != nil || len(stage.data) == 0 {
			continue
		}
		var metadata map[string]json.RawMessage
		if err := json.Unmarshal(stage.data, &metadata); err != nil {
			// One side corrupt: the valid side wins (corrupt bytes get archived).
			return selectConflictStage(metadataPath, ours, oursErr, theirs, theirsErr)
		}
		if metadata == nil {
			metadata = make(map[string]json.RawMessage)
		}
		parsed = append(parsed, metadata)
	}
	if len(parsed) == 0 {
		return selectConflictStage(metadataPath, ours, oursErr, theirs, theirsErr)
	}
	merged := make(map[string]json.RawMessage)
	if len(parsed) == 2 {
		for id, metadata := range parsed[1] {
			merged[id] = metadata
		}
	}
	for id, metadata := range parsed[0] {
		merged[id] = metadata
	}
	encoded, err := json.MarshalIndent(merged, "", "  ")
	if err != nil {
		return nil, fmt.Errorf("encode merged TVMaze metadata: %w", err)
	}
	return append(encoded, '\n'), nil
}

// archiveConflictStages writes conflict stages into .config/mymedia/recovery.
func (w *Watcher) archiveConflictStages(path string, ours []byte, oursErr error, theirs []byte, theirsErr error) ([]string, error) {
	recoveryDir := filepath.Join(w.repoPath, filepath.FromSlash(watchlistRecoveryRelDir))
	stages := []struct {
		name string
		data []byte
		err  error
	}{
		{name: "stage2", data: ours, err: oursErr},
		{name: "stage3", data: theirs, err: theirsErr},
	}
	var written []string
	for _, stage := range stages {
		if stage.err != nil || len(stage.data) == 0 {
			continue
		}
		if err := os.MkdirAll(recoveryDir, 0o750); err != nil {
			return written, err
		}
		base := sanitizeRecoveryName(filepath.Base(path))
		var fullPath string
		for suffix := 0; ; suffix++ {
			name := fmt.Sprintf("%s-%s-%d", stage.name, base, time.Now().UnixNano())
			if suffix > 0 {
				name = fmt.Sprintf("%s-%s-%d-%d", stage.name, base, time.Now().UnixNano(), suffix)
			}
			fullPath = filepath.Join(recoveryDir, name)
			if _, err := os.Stat(fullPath); errors.Is(err, os.ErrNotExist) {
				break
			} else if err != nil {
				return written, err
			}
		}
		if err := os.WriteFile(fullPath, stage.data, 0o600); err != nil {
			return written, err
		}
		relative, err := filepath.Rel(w.repoPath, fullPath)
		if err != nil {
			return written, err
		}
		written = append(written, filepath.ToSlash(relative))
	}
	return written, nil
}

func sanitizeRecoveryName(name string) string {
	return strings.Map(func(r rune) rune {
		switch {
		case r >= 'a' && r <= 'z', r >= 'A' && r <= 'Z', r >= '0' && r <= '9', r == '.', r == '-', r == '_':
			return r
		default:
			return '-'
		}
	}, name)
}
