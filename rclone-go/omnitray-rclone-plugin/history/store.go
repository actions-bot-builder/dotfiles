// History store layout, exclusions and retention settings.

package history

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
)

// Store binds history data to one synchronization root and local history directory.
// An empty directory keeps the original <root>/.history location.
type Store struct {
	root      string
	directory string
}

func NewStore(root, directory string) Store {
	return Store{root: root, directory: directory}
}

// DirectoryPath returns the effective history directory without creating it.
func (s Store) DirectoryPath() (string, error) {
	_, directory, err := s.paths()
	return directory, err
}

// DirectoryForExport is relative to the sync root when history is inside it,
// and absolute when history is stored elsewhere.
func (s Store) DirectoryForExport() (string, error) {
	root, directory, err := s.paths()
	if err != nil {
		return "", err
	}
	relative, err := filepath.Rel(root, directory)
	if err != nil {
		return "", err
	}
	if isWithinRoot(relative) {
		return filepath.ToSlash(relative), nil
	}
	return directory, nil
}

func (s Store) RelativeDirectory() (string, bool, error) {
	root, directory, err := s.paths()
	if err != nil {
		return "", false, err
	}
	relative, err := filepath.Rel(root, directory)
	if err != nil {
		return "", false, err
	}
	if !isWithinRoot(relative) {
		return "", false, nil
	}
	return filepath.ToSlash(relative), true, nil
}

// ExcludedDirectories lists root-relative history trees that must not enter
// bisync or watcher state. The old default tree stays excluded after a move.
func (s Store) ExcludedDirectories() ([]string, error) {
	directories := []string{DirectoryName}
	custom, inside, err := s.RelativeDirectory()
	if err != nil {
		return nil, err
	}
	if inside && !isWithinDirectory(custom, DirectoryName) {
		directories = append(directories, custom)
	}
	return directories, nil
}

func (s Store) ExcludePatterns() ([]string, error) {
	directories, err := s.ExcludedDirectories()
	if err != nil {
		return nil, err
	}
	patterns := make([]string, 0, len(directories))
	for _, directory := range directories {
		patterns = append(patterns, "/"+directory+"/**")
	}
	return patterns, nil
}

func (s Store) Ensure() error {
	_, directory, err := s.paths()
	if err != nil {
		return err
	}
	if err := os.MkdirAll(directory, 0o700); err != nil {
		return fmt.Errorf("create history directory %q: %w", directory, err)
	}
	info, err := os.Lstat(directory)
	if err != nil {
		return err
	}
	if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
		return fmt.Errorf("history directory is not a real directory")
	}
	resolved, err := filepath.EvalSymlinks(directory)
	if err != nil {
		return err
	}
	if filepath.Clean(resolved) != filepath.Clean(directory) {
		return fmt.Errorf("history directory resolves through a symbolic link")
	}
	return nil
}

func (s Store) ValidateRelativePath(relativePath string) error {
	if err := ValidateRelativePath(relativePath); err != nil {
		return err
	}
	if s.isCustomHistoryPath(relativePath) {
		return fmt.Errorf("history-internal paths cannot be addressed as live files")
	}
	return nil
}

func (s Store) IsInternalRelativePath(relativePath string) bool {
	return IsInternalRelativePath(relativePath) || s.isCustomHistoryPath(relativePath)
}

func (s Store) IsHistoryTreeRelativePath(relativePath string) bool {
	if isWithinDirectory(relativePath, DirectoryName) {
		return true
	}
	return s.isCustomHistoryPath(relativePath)
}

func (s Store) isCustomHistoryPath(relativePath string) bool {
	directory, inside, err := s.RelativeDirectory()
	return err == nil && inside && isWithinDirectory(relativePath, directory)
}

func (s Store) ensureHistoryParent(relativeParent string) (string, error) {
	_, historyRoot, err := s.paths()
	if err != nil {
		return "", err
	}
	if err := s.Ensure(); err != nil {
		return "", err
	}
	if relativeParent == "." || relativeParent == "" {
		return historyRoot, nil
	}
	cleanParent := filepath.Clean(relativeParent)
	if filepath.IsAbs(cleanParent) || cleanParent == ".." || strings.HasPrefix(cleanParent, ".."+string(filepath.Separator)) {
		return "", fmt.Errorf("history parent escapes the history directory")
	}
	current := historyRoot
	for _, part := range strings.Split(cleanParent, string(filepath.Separator)) {
		if part == "." || part == "" {
			continue
		}
		current = filepath.Join(current, part)
		if err := ensureDirectory(current); err != nil {
			return "", err
		}
	}
	return historyRoot, nil
}

func (s Store) paths() (string, string, error) {
	root, err := filepath.EvalSymlinks(s.root)
	if err != nil {
		return "", "", err
	}
	rootInfo, err := os.Lstat(root)
	if err != nil || !rootInfo.IsDir() || rootInfo.Mode()&os.ModeSymlink != 0 {
		return "", "", fmt.Errorf("synchronization root is not a real directory")
	}
	root = filepath.Clean(root)

	configured := strings.TrimSpace(s.directory)
	if configured == "" {
		configured = DirectoryName
	}
	directory := configured
	if !filepath.IsAbs(directory) {
		directory = filepath.Join(root, directory)
	} else {
		directory, err = filepath.Abs(directory)
		if err != nil {
			return "", "", err
		}
		for _, candidateRoot := range uniquePaths(root, s.root) {
			candidateRoot, err = filepath.Abs(candidateRoot)
			if err != nil {
				continue
			}
			relative, relErr := filepath.Rel(filepath.Clean(candidateRoot), filepath.Clean(directory))
			if relErr == nil && isWithinRoot(relative) {
				directory = filepath.Join(root, relative)
				break
			}
		}
	}
	if info, err := os.Lstat(directory); err == nil && info.Mode()&os.ModeSymlink != 0 {
		return "", "", fmt.Errorf("history directory cannot be a symbolic link")
	} else if err != nil && !errors.Is(err, os.ErrNotExist) {
		return "", "", err
	}
	directory, err = resolveExistingPrefix(directory)
	if err != nil {
		return "", "", err
	}
	if filepath.Clean(directory) == root {
		return "", "", fmt.Errorf("history directory cannot be the synchronization root")
	}
	return root, filepath.Clean(directory), nil
}

func resolveExistingPrefix(path string) (string, error) {
	path, err := filepath.Abs(path)
	if err != nil {
		return "", err
	}
	path = filepath.Clean(path)
	var missing []string
	for current := path; ; current = filepath.Dir(current) {
		_, err := os.Lstat(current)
		if err == nil {
			resolved, err := filepath.EvalSymlinks(current)
			if err != nil {
				return "", err
			}
			for index := len(missing) - 1; index >= 0; index-- {
				resolved = filepath.Join(resolved, missing[index])
			}
			return filepath.Clean(resolved), nil
		}
		if !errors.Is(err, os.ErrNotExist) {
			return "", err
		}
		parent := filepath.Dir(current)
		if parent == current {
			return "", fmt.Errorf("history directory has no existing ancestor")
		}
		missing = append(missing, filepath.Base(current))
	}
}

func uniquePaths(paths ...string) []string {
	result := make([]string, 0, len(paths))
	for _, path := range paths {
		clean := filepath.Clean(path)
		found := false
		for _, existing := range result {
			if existing == clean {
				found = true
				break
			}
		}
		if !found {
			result = append(result, clean)
		}
	}
	return result
}

func isWithinRoot(relative string) bool {
	return relative != "." && relative != ".." && !strings.HasPrefix(relative, ".."+string(filepath.Separator))
}

func isWithinDirectory(relativePath, directory string) bool {
	cleanPath := filepath.ToSlash(filepath.Clean(relativePath))
	cleanDirectory := filepath.ToSlash(filepath.Clean(directory))
	return cleanPath == cleanDirectory || strings.HasPrefix(cleanPath, cleanDirectory+"/")
}
