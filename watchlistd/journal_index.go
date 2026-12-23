// Sidecar index that skips already-scanned journal bytes.

package watchlist

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json/v2"
	"os"
	"path/filepath"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

// journalIndex caches journal sequence scan metadata outside the synced repo.
type journalIndex struct {
	Size         int64  `json:"size"`
	ModTimeNano  int64  `json:"mod_time_nano"`
	Device       uint64 `json:"device"`
	Inode        uint64 `json:"inode"`
	CtimeNano    int64  `json:"ctime_nano"`
	MinSequence  uint64 `json:"min_sequence"`
	MaxSequence  uint64 `json:"max_sequence"`
	CorruptLines uint64 `json:"corrupt_lines"`
	Monotonic    bool   `json:"monotonic"`
}

// initial trailing-byte search window; doubles up to journalTailWindowMax
// before falling back to a full scan.
var journalTailWindow int64 = 64 << 10

const journalTailWindowMax = 4 << 20

// journalIndexDirOverride is set by tests so the cache stays in a temp dir.
var journalIndexDirOverride string

func journalIndexDirectory() string {
	if journalIndexDirOverride != "" {
		return journalIndexDirOverride
	}
	cacheDir, err := os.UserCacheDir()
	if err != nil {
		cacheDir = os.TempDir()
	}
	return filepath.Join(cacheDir, mytoolboxDirName, "watchlist-journal-index")
}

func journalIndexPath(journalPath string) string {
	absolute, err := filepath.Abs(journalPath)
	if err != nil {
		absolute = journalPath
	}
	sum := sha256.Sum256([]byte(filepath.Clean(absolute)))
	return filepath.Join(journalIndexDirectory(), hex.EncodeToString(sum[:])+".json")
}

func readJournalIndex(journalPath string) (journalIndex, bool) {
	data, err := os.ReadFile(journalIndexPath(journalPath))
	if err != nil {
		return journalIndex{}, false
	}
	var index journalIndex
	if err := json.Unmarshal(data, &index); err != nil {
		return journalIndex{}, false
	}
	return index, true
}

func matchingJournalIndex(journalPath string, info os.FileInfo) (journalIndex, bool) {
	if info == nil {
		return journalIndex{}, false
	}
	index, ok := readJournalIndex(journalPath)
	if !ok || index.Size != info.Size() || index.ModTimeNano != info.ModTime().UnixNano() {
		return journalIndex{}, false
	}
	device, inode, ctimeNano, haveIdentity := fileIdentity(info)
	if !haveIdentity || index.Device != device || index.Inode != inode || index.CtimeNano != ctimeNano {
		return journalIndex{}, false
	}
	if index.MinSequence > index.MaxSequence {
		return journalIndex{}, false
	}
	return index, true
}

func writeJournalIndex(journalPath string, index journalIndex) {
	data, err := json.Marshal(index)
	if err != nil {
		return
	}
	_ = omnitray.WriteFileAtomic(journalIndexPath(journalPath), data, 0o644)
}

// cacheJournalScan skips the write when the journal changed during the scan.
func cacheJournalScan(journalPath string, before os.FileInfo, result journalScan) {
	after, err := os.Stat(journalPath)
	if err != nil || before == nil {
		return
	}
	if before.Size() != after.Size() || before.ModTime().UnixNano() != after.ModTime().UnixNano() {
		return
	}
	device, inode, ctimeNano, ok := fileIdentity(after)
	if !ok {
		return
	}
	writeJournalIndex(journalPath, journalIndex{
		Size:         after.Size(),
		ModTimeNano:  after.ModTime().UnixNano(),
		Device:       device,
		Inode:        inode,
		CtimeNano:    ctimeNano,
		MinSequence:  result.MinSequence,
		MaxSequence:  result.MaxSequence,
		CorruptLines: result.CorruptLines,
		Monotonic:    result.Monotonic,
	})
}

// journalTailStart locates the first event above offset; assumes a monotonic journal.
func journalTailStart(path string, size int64, offset uint64) (int64, bool) {
	if size <= 0 || offset == 0 {
		return 0, false
	}
	file, err := os.Open(path)
	if err != nil {
		return 0, false
	}
	defer func() { _ = file.Close() }()
	window := journalTailWindow
	if window <= 0 {
		window = 64 << 10
	}
	for {
		if window > size {
			window = size
		}
		start := size - window
		data := make([]byte, window)
		if _, err := file.ReadAt(data, start); err != nil {
			return 0, false
		}
		if boundary, ok := journalTailBoundary(data, start, size, offset); ok {
			return boundary, true
		}
		if window >= size || window >= journalTailWindowMax {
			return 0, false
		}
		window *= 2
		if window > journalTailWindowMax {
			window = journalTailWindowMax
		}
	}
}

// journalTailBoundary returns the byte offset following the last event at or below offset.
func journalTailBoundary(data []byte, start, size int64, offset uint64) (int64, bool) {
	position := size
	var previous uint64
	havePrevious := false
	for position > start {
		relative := position - start
		end := relative
		if data[end-1] == '\n' {
			end--
		}
		lineStart := int64(0)
		if newline := bytes.LastIndexByte(data[:end], '\n'); newline >= 0 {
			lineStart = int64(newline) + 1
		}
		if lineStart == 0 && start > 0 {
			// Leftmost line is truncated by the window; a larger one is
			// needed to prove the boundary.
			return 0, false
		}
		line := bytes.TrimSpace(data[lineStart:end])
		if len(line) > 0 {
			var event Event
			if err := json.Unmarshal(line, &event); err != nil {
				return 0, false
			}
			if err := validateEvent(event); err != nil {
				return 0, false
			}
			if havePrevious && event.Sequence >= previous {
				return 0, false
			}
			if event.Sequence <= offset {
				return position, true
			}
			previous = event.Sequence
			havePrevious = true
		}
		position = start + lineStart
	}
	return 0, false
}
