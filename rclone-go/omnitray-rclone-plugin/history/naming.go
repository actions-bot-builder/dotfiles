// Archive file naming, parsing and path validation.

package history

import (
	"fmt"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
)

const DirectoryName = ".history"

var epochSuffix = regexp.MustCompile(`^(.+)\.([0-9]{19})$`)

// ArchiveName appends a nanosecond Unix epoch to the complete filename.
func ArchiveName(name string, epoch int64) (string, error) {
	if name == "" || filepath.Base(name) != name || epoch <= 0 {
		return "", fmt.Errorf("invalid history filename or epoch")
	}
	return fmt.Sprintf("%s.%019d", name, epoch), nil
}

// ParseArchiveName returns the original filename and archive time.
func ParseArchiveName(name string) (string, time.Time, bool) {
	match := epochSuffix.FindStringSubmatch(name)
	if len(match) != 3 {
		return "", time.Time{}, false
	}
	epoch, err := strconv.ParseInt(match[2], 10, 64)
	if err != nil || epoch <= 0 {
		return "", time.Time{}, false
	}
	return match[1], time.Unix(0, epoch), true
}

// ArchivePath returns the mirrored history path for a live relative path.
func ArchivePath(historyRoot, relativePath string, epoch int64) (string, error) {
	if err := ValidateRelativePath(relativePath); err != nil {
		return "", err
	}
	name, err := ArchiveName(filepath.Base(relativePath), epoch)
	if err != nil {
		return "", err
	}
	return filepath.Join(historyRoot, filepath.Dir(relativePath), name), nil
}

// ValidateRelativePath rejects rooted, escaping, empty, and history-internal paths.
func ValidateRelativePath(relativePath string) error {
	if relativePath == "" || filepath.IsAbs(relativePath) || strings.ContainsRune(relativePath, '\\') {
		return fmt.Errorf("path must be a non-empty relative path")
	}
	clean := filepath.Clean(relativePath)
	if clean == "." || clean == ".." || strings.HasPrefix(clean, ".."+string(filepath.Separator)) {
		return fmt.Errorf("path escapes the synchronization root")
	}
	if IsInternalRelativePath(clean) {
		return fmt.Errorf("history-internal paths cannot be addressed as live files")
	}
	return nil
}

// IsInternalRelativePath identifies the root history tree and temporary files
// created beside live files during an atomic restore. Nested user directories
// named .history remain ordinary synchronization paths.
func IsInternalRelativePath(relativePath string) bool {
	clean := filepath.ToSlash(filepath.Clean(relativePath))
	parts := strings.Split(clean, "/")
	if len(parts) == 0 {
		return false
	}
	if parts[0] == DirectoryName {
		return true
	}
	for _, part := range parts {
		if strings.HasPrefix(part, ".history-tmp-") {
			return true
		}
	}
	return false
}
