// Directory browsing responses for the LAN media server.

package mediaserver

import (
	"errors"
	"os"
	"path"
	"path/filepath"
	"slices"
	"strings"
)

var videoExtensions = map[string]struct{}{
	".mp4": {}, ".mkv": {}, ".avi": {}, ".mov": {}, ".webm": {},
	".flv": {}, ".wmv": {}, ".m4v": {}, ".ts": {},
}

type BrowseEntry struct {
	Name           string  `json:"name"`
	Path           string  `json:"path"`
	IsDir          bool    `json:"is_dir"`
	Size           int64   `json:"size,omitempty"`
	WatchState     string  `json:"watch_state,omitempty"`
	ResumePosition float64 `json:"resume_position,omitempty"`
	EpisodeTag     string  `json:"episode_tag,omitempty"`
}

type BrowseResponse struct {
	Root    MediaRoot     `json:"root"`
	Path    string        `json:"path"`
	Entries []BrowseEntry `json:"entries"`
}

func isVideoFileName(name string) bool {
	if strings.HasSuffix(strings.ToLower(name), ".!qb") {
		return false
	}
	_, ok := videoExtensions[filepath.Ext(strings.ToLower(name))]
	return ok
}

func resolveMediaPath(rootIndex int, relPath string) (MediaRoot, string, os.FileInfo, error) {
	roots := LoadAllMediaRoots()
	if rootIndex < 0 || rootIndex >= len(roots) {
		return MediaRoot{}, "", nil, errors.New("media root not found")
	}
	root := roots[rootIndex]
	cleaned := path.Clean("/" + strings.ReplaceAll(strings.TrimSpace(relPath), "\\", "/"))
	relSlash := strings.TrimPrefix(cleaned, "/")
	for _, part := range strings.Split(relSlash, "/") {
		if part == ".." {
			return MediaRoot{}, "", nil, errors.New("invalid path")
		}
	}

	absTarget := root.Path
	if relSlash != "" {
		absTarget = filepath.Join(root.Path, filepath.FromSlash(relSlash))
	}
	if !pathWithin(root.Path, absTarget) {
		return MediaRoot{}, "", nil, errors.New("path escapes root")
	}

	resolvedRoot, err := filepath.EvalSymlinks(root.Path)
	if err != nil {
		return MediaRoot{}, "", nil, err
	}
	resolvedTarget, err := filepath.EvalSymlinks(absTarget)
	if err != nil {
		return MediaRoot{}, "", nil, err
	}
	if !pathWithin(resolvedRoot, resolvedTarget) {
		return MediaRoot{}, "", nil, errors.New("symlink escapes root")
	}

	info, err := os.Stat(resolvedTarget)
	if err != nil {
		return MediaRoot{}, "", nil, err
	}
	return root, resolvedTarget, info, nil
}

func browseDirectory(rootIndex int, relPath string) (BrowseResponse, error) {
	root, absDir, info, err := resolveMediaPath(rootIndex, relPath)
	if err != nil {
		return BrowseResponse{}, err
	}
	if !info.IsDir() {
		return BrowseResponse{}, errors.New("target is not a directory")
	}

	dirEntries, err := os.ReadDir(absDir)
	if err != nil {
		return BrowseResponse{}, err
	}

	cleanedRel := strings.TrimPrefix(path.Clean("/"+strings.ReplaceAll(strings.TrimSpace(relPath), "\\", "/")), "/")
	entries := make([]BrowseEntry, 0, len(dirEntries))
	for _, entry := range dirEntries {
		name := entry.Name()
		if strings.HasPrefix(name, ".") {
			continue
		}
		fullPath := filepath.Join(absDir, name)
		resolvedEntry, err := filepath.EvalSymlinks(fullPath)
		if err != nil {
			continue
		}
		resolvedRoot, err := filepath.EvalSymlinks(root.Path)
		if err != nil || !pathWithin(resolvedRoot, resolvedEntry) {
			continue
		}
		entryInfo, err := os.Stat(resolvedEntry)
		if err != nil {
			continue
		}
		isDir := entryInfo.IsDir()
		if !isDir && !isVideoFileName(name) {
			continue
		}
		childRel := name
		if cleanedRel != "" {
			childRel = cleanedRel + "/" + name
		}
		item := BrowseEntry{
			Name:  name,
			Path:  childRel,
			IsDir: isDir,
		}
		if !isDir {
			item.Size = entryInfo.Size()
		}
		entries = append(entries, item)
	}

	slices.SortFunc(entries, func(a, b BrowseEntry) int {
		if a.IsDir != b.IsDir {
			if a.IsDir {
				return -1
			}
			return 1
		}
		return strings.Compare(strings.ToLower(a.Name), strings.ToLower(b.Name))
	})

	return BrowseResponse{
		Root:    root,
		Path:    cleanedRel,
		Entries: entries,
	}, nil
}

func pathWithin(root, target string) bool {
	rel, err := filepath.Rel(root, target)
	if err != nil {
		return false
	}
	return rel == "." || (rel != ".." && !strings.HasPrefix(rel, ".."+string(filepath.Separator)))
}
