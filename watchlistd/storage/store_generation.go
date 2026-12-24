// Cheap cache validation: a fingerprint of every file the state is built from.
//
// Replaying the journals is what makes a store operation expensive, so a cached
// store compares this generation before deciding to replay again. It costs a
// few directory listings and stats, not a scan.

package storage

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
)

// Events reach the state through append-only journals; the snapshot, the
// derived metadata sidecar and each peer's history file are rewritten whole.
// All of them are inputs to the cached state.
func (store *JSONLStore) diskGeneration() (string, error) {
	var b strings.Builder
	if err := appendDirGeneration(&b, filepath.Join(store.RootDir, EventsDirName), JournalFileExt, true); err != nil {
		return "", err
	}
	appendFileGeneration(&b, filepath.Join(store.RootDir, core.SnapshotFilename))
	appendFileGeneration(&b, filepath.Join(store.RootDir, DerivedMetadataFilename))
	if err := appendDirGeneration(&b, history.GetHistoryDir(store.RootDir), ".json", false); err != nil {
		return "", err
	}
	return b.String(), nil
}

// appendDirGeneration records name/size/mtime for the files with suffix, and
// one level of subdirectories when recurse is set (the archive layout). Lock
// files and other scratch entries are skipped: they change without changing
// the state, and counting them would defeat the check.
func appendDirGeneration(b *strings.Builder, dir, suffix string, recurse bool) error {
	entries, err := os.ReadDir(dir)
	if errors.Is(err, os.ErrNotExist) {
		fmt.Fprintf(b, "%s=absent\n", dir)
		return nil
	}
	if err != nil {
		return fmt.Errorf("read state directory %s: %w", dir, err)
	}
	b.WriteString(dir)
	b.WriteByte('\n')
	for _, entry := range entries {
		if entry.IsDir() {
			if recurse {
				if err := appendDirGeneration(b, filepath.Join(dir, entry.Name()), suffix, false); err != nil {
					return err
				}
			}
			continue
		}
		if filepath.Ext(entry.Name()) != suffix {
			continue
		}
		info, err := entry.Info()
		if err != nil {
			return fmt.Errorf("stat %s: %w", filepath.Join(dir, entry.Name()), err)
		}
		appendFileStamp(b, entry.Name(), info)
	}
	return nil
}

func appendFileGeneration(b *strings.Builder, path string) {
	info, err := os.Stat(path)
	if err != nil {
		b.WriteString(filepath.Base(path))
		b.WriteString("=absent\n")
		return
	}
	appendFileStamp(b, filepath.Base(path), info)
}

// appendFileStamp records size, mtime and, when available, filesystem identity
// so a replacement that preserves size and mtime still invalidates the cache.
func appendFileStamp(b *strings.Builder, name string, info os.FileInfo) {
	b.WriteString(name)
	b.WriteByte('=')
	b.WriteString(strconv.FormatInt(info.Size(), 10))
	b.WriteByte(':')
	b.WriteString(strconv.FormatInt(info.ModTime().UnixNano(), 10))
	if device, inode, ctimeNano, ok := FileIdentity(info); ok {
		b.WriteByte(':')
		b.WriteString(strconv.FormatUint(device, 10))
		b.WriteByte(':')
		b.WriteString(strconv.FormatUint(inode, 10))
		b.WriteByte(':')
		b.WriteString(strconv.FormatInt(ctimeNano, 10))
	} else {
		b.WriteString(":unknown")
	}
	b.WriteByte('\n')
}
