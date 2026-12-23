// Fetches and displays recent watchlist items in the media server.

package mediaserver

import (
	"context"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/actions-bot-builder/dotfiles/watchlistd/mediamatch"
)

const (
	defaultWatchlistdURL  = "http://127.0.0.1:8787"
	watchlistFetchTimeout = 1500 * time.Millisecond
	watchStateSeen        = "seen"
	watchStateCurrent     = "current"
	maxRecentWatchItems   = 40
	maxRelocateWalkDepth  = 3
)

type RecentWatchItem struct {
	ID          string  `json:"id"`
	Title       string  `json:"title"`
	Type        string  `json:"type"`
	WatchedAt   string  `json:"watched_at"`
	EpisodeText string  `json:"episode_text"`
	FileName    string  `json:"file_name,omitempty"`
	Position    float64 `json:"position,omitempty"`
	RootIndex   int     `json:"root_index"`
	RelPath     string  `json:"rel_path,omitempty"`
	Playable    bool    `json:"playable"`
	FrameURL    string  `json:"frame_url,omitempty"`
}

type RecentWatchResponse struct {
	Available bool              `json:"available"`
	Items     []RecentWatchItem `json:"items"`
}

type watchlistClient struct {
	baseURL    string
	httpClient *http.Client
	api        watchlistapi.ClientWithResponsesInterface
}

func newWatchlistClient(baseURL string, httpClient *http.Client) *watchlistClient {
	baseURL = strings.TrimSpace(baseURL)
	if baseURL == "" {
		baseURL = strings.TrimSpace(os.Getenv("WATCHLISTD_URL"))
	}
	if baseURL == "" {
		baseURL = defaultWatchlistdURL
	}
	if httpClient == nil {
		httpClient = &http.Client{Timeout: 3 * time.Second}
	}
	client, err := watchlistapi.NewClientWithResponses(baseURL, watchlistapi.WithHTTPClient(httpClient))
	if err != nil {
		return nil
	}
	return &watchlistClient{
		baseURL:    baseURL,
		httpClient: httpClient,
		api:        client,
	}
}

func (wc *watchlistClient) close() {
	if wc != nil && wc.httpClient != nil {
		wc.httpClient.CloseIdleConnections()
	}
}

func (wc *watchlistClient) fetchItems(ctx context.Context) ([]watchlistapi.MediaItem, error) {
	if wc == nil || wc.api == nil {
		return nil, fmt.Errorf("watchlist client is not configured")
	}
	resp, err := wc.api.ListItemsWithResponse(ctx, &watchlistapi.ListItemsParams{})
	if err != nil {
		return nil, err
	}
	if resp.StatusCode() != http.StatusOK || resp.JSON200 == nil {
		return nil, fmt.Errorf("watchlistd returned HTTP %d", resp.StatusCode())
	}
	return *resp.JSON200, nil
}

type showWatchMeta struct {
	Item          watchlistapi.MediaItem
	LocalPath     string
	CurrentPath   string
	CurrentAt     time.Time
	CurrentPos    float64
	CurrentSE     mediamatch.EpisodeRef
	Progress      int64
	TotalUnits    int64
	HistoryByPath map[string]float64
	HistoryByBase map[string]float64
	HistoryBySE   map[mediamatch.EpisodeRef]float64
	SeenSE        map[mediamatch.EpisodeRef]bool
	PreparedTitle mediamatch.PreparedTitle
}

func buildWatchMetas(items []watchlistapi.MediaItem) []*showWatchMeta {
	metas := make([]*showWatchMeta, 0, len(items))
	for i := range items {
		item := items[i]
		if item.IsDeleted != nil && *item.IsDeleted {
			continue
		}
		if item.Type != watchlistapi.MediaItemTypeTv && item.Type != watchlistapi.MediaItemTypeMovie {
			continue
		}
		meta := &showWatchMeta{
			Item:          item,
			HistoryByPath: make(map[string]float64),
			HistoryByBase: make(map[string]float64),
			HistoryBySE:   make(map[mediamatch.EpisodeRef]float64),
			SeenSE:        make(map[mediamatch.EpisodeRef]bool),
			PreparedTitle: mediamatch.PrepareTitle(item.Title),
		}
		if item.LocalPath != nil && strings.TrimSpace(*item.LocalPath) != "" {
			meta.LocalPath = filepath.Clean(strings.TrimSpace(*item.LocalPath))
		}
		if item.Progress != nil {
			meta.Progress = *item.Progress
		}
		if item.TotalUnits != nil {
			meta.TotalUnits = *item.TotalUnits
		}

		recordCandidate := func(path string, at time.Time, pos float64) {
			path = strings.TrimSpace(path)
			if path == "" {
				return
			}
			clean := filepath.Clean(path)
			base := strings.ToLower(filepath.Base(clean))
			se := mediamatch.ParseSeasonEpisode(clean)
			if pos > 0 {
				if prev, ok := meta.HistoryByPath[clean]; !ok || pos > prev {
					meta.HistoryByPath[clean] = pos
				}
				if base != "" {
					if prev, ok := meta.HistoryByBase[base]; !ok || pos > prev {
						meta.HistoryByBase[base] = pos
					}
				}
				if se.Valid() {
					if prev, ok := meta.HistoryBySE[se]; !ok || pos > prev {
						meta.HistoryBySE[se] = pos
					}
				}
			}
			if se.Valid() {
				meta.SeenSE[se] = true
			}
			if !at.IsZero() && (meta.CurrentAt.IsZero() || at.After(meta.CurrentAt)) {
				meta.CurrentAt = at
				meta.CurrentPath = path
				meta.CurrentPos = pos
				meta.CurrentSE = se
			}
		}

		if item.LastWatchedAt != nil && item.LastWatchedPath != nil {
			pos := 0.0
			if item.LastWatchedPosition != nil {
				pos = *item.LastWatchedPosition
			}
			recordCandidate(*item.LastWatchedPath, *item.LastWatchedAt, pos)
		}
		if item.TorrentLastWatchedAt != nil && item.TorrentLastWatchedPath != nil {
			pos := 0.0
			if item.TorrentLastWatchedPosition != nil {
				pos = *item.TorrentLastWatchedPosition
			}
			recordCandidate(*item.TorrentLastWatchedPath, *item.TorrentLastWatchedAt, pos)
		}
		if item.ViewHistory != nil {
			for _, entry := range *item.ViewHistory {
				pos := 0.0
				if entry.Position != nil {
					pos = *entry.Position
				}
				recordCandidate(entry.Path, entry.At, pos)
			}
		}
		if meta.CurrentPath != "" && meta.CurrentPos == 0 {
			if pos, ok := meta.HistoryByPath[filepath.Clean(meta.CurrentPath)]; ok {
				meta.CurrentPos = pos
			}
		}
		metas = append(metas, meta)
	}
	return metas
}

func matchTargetToMeta(absTarget, rootPath string, metas []*showWatchMeta) *showWatchMeta {
	cleanTarget := filepath.Clean(absTarget)
	cleanRoot := filepath.Clean(rootPath)
	if cleanTarget == cleanRoot {
		return nil
	}

	var best *showWatchMeta
	bestLen := -1
	for _, meta := range metas {
		if meta.LocalPath != "" && pathWithin(meta.LocalPath, cleanTarget) {
			if len(meta.LocalPath) > bestLen {
				best = meta
				bestLen = len(meta.LocalPath)
			}
		}
	}
	if best != nil {
		return best
	}

	for _, meta := range metas {
		for histPath := range meta.HistoryByPath {
			if histPath == cleanTarget || pathWithin(cleanTarget, histPath) {
				return meta
			}
		}
		if meta.CurrentPath != "" {
			cleanCur := filepath.Clean(meta.CurrentPath)
			if cleanCur == cleanTarget || pathWithin(cleanTarget, cleanCur) {
				return meta
			}
		}
	}

	rel, err := filepath.Rel(cleanRoot, cleanTarget)
	if err == nil && rel != "." && !strings.HasPrefix(rel, "..") {
		parts := strings.Split(filepath.ToSlash(rel), "/")
		for _, part := range parts {
			prepared := mediamatch.PrepareName(part)
			for _, meta := range metas {
				if prepared.Matches(meta.PreparedTitle) {
					return meta
				}
			}
		}
	}
	return nil
}

func sameFilePath(a, b string) bool {
	if a == "" || b == "" {
		return false
	}
	if filepath.Clean(a) == filepath.Clean(b) {
		return true
	}
	ra, errA := filepath.EvalSymlinks(a)
	rb, errB := filepath.EvalSymlinks(b)
	return errA == nil && errB == nil && ra == rb
}

func isItemCompleted(item watchlistapi.MediaItem) bool {
	if item.CompletedAt != nil && !item.CompletedAt.IsZero() {
		return true
	}
	if item.TotalUnits != nil && *item.TotalUnits > 0 && item.Progress != nil {
		return *item.Progress >= *item.TotalUnits
	}
	return false
}

func classifyFile(meta *showWatchMeta, absFilePath string) (watchState string, resumePos float64) {
	if meta == nil {
		return "", 0
	}
	cleanFile := filepath.Clean(absFilePath)
	base := strings.ToLower(filepath.Base(cleanFile))
	fileSE := mediamatch.ParseSeasonEpisode(cleanFile)

	isCurrent := false
	switch {
	case sameFilePath(cleanFile, meta.CurrentPath):
		isCurrent = true
	case meta.CurrentSE.Valid() && fileSE == meta.CurrentSE:
		isCurrent = true
	case meta.CurrentPath != "" && strings.EqualFold(filepath.Base(cleanFile), filepath.Base(meta.CurrentPath)):
		isCurrent = true
	}

	if pos, ok := meta.HistoryByPath[cleanFile]; ok && pos > 0 {
		resumePos = pos
	} else if pos, ok := meta.HistoryByBase[base]; ok && pos > 0 {
		resumePos = pos
	} else if fileSE.Valid() {
		if pos, ok := meta.HistoryBySE[fileSE]; ok && pos > 0 {
			resumePos = pos
		}
	}

	if isCurrent {
		if meta.CurrentPos > 0 && resumePos == 0 {
			resumePos = meta.CurrentPos
		}
		return watchStateCurrent, resumePos
	}

	switch {
	case meta.CurrentSE.Valid() && fileSE.Valid():
		if fileSE.Season < meta.CurrentSE.Season ||
			(fileSE.Season == meta.CurrentSE.Season && fileSE.Episode < meta.CurrentSE.Episode) {
			return watchStateSeen, resumePos
		}
	case meta.Progress > 0 && fileSE.Season > 0 && int64(fileSE.Season) <= meta.Progress:
		return watchStateSeen, resumePos
	case meta.SeenSE[fileSE] && fileSE.Valid():
		return watchStateSeen, resumePos
	case meta.HistoryByPath[cleanFile] > 0:
		return watchStateSeen, resumePos
	case isItemCompleted(meta.Item) && !meta.CurrentSE.Valid():
		return watchStateSeen, resumePos
	}
	return "", resumePos
}

func classifyDirectory(meta *showWatchMeta, dirMatched bool, dirName string) (watchState, episodeTag string) {
	if meta == nil {
		return "", ""
	}
	if !dirMatched {
		episodeTag = meta.CurrentSE.Label()
		if episodeTag == "" && isItemCompleted(meta.Item) {
			return watchStateSeen, ""
		}
		return "", episodeTag
	}
	dirSeason := mediamatch.ParseFolderSeason(dirName)
	if dirSeason <= 0 {
		return "", ""
	}
	switch {
	case meta.CurrentSE.Season > 0:
		if dirSeason == meta.CurrentSE.Season {
			return watchStateCurrent, meta.CurrentSE.Label()
		}
		if dirSeason < meta.CurrentSE.Season {
			return watchStateSeen, ""
		}
	case meta.Progress > 0 && int64(dirSeason) <= meta.Progress:
		return watchStateSeen, ""
	}
	return "", ""
}

func (wc *watchlistClient) enrichBrowse(ctx context.Context, root MediaRoot, absDir string, resp *BrowseResponse) {
	if wc == nil || resp == nil || len(resp.Entries) == 0 {
		return
	}
	items, err := wc.fetchItems(ctx)
	if err != nil {
		return
	}
	metas := buildWatchMetas(items)
	if len(metas) == 0 {
		return
	}
	dirMeta := matchTargetToMeta(absDir, root.Path, metas)
	for i := range resp.Entries {
		entry := &resp.Entries[i]
		entryAbs := filepath.Join(absDir, entry.Name)
		meta := dirMeta
		dirMatched := meta != nil
		if meta == nil {
			meta = matchTargetToMeta(entryAbs, root.Path, metas)
		}
		if meta == nil {
			continue
		}
		if entry.IsDir {
			entry.WatchState, entry.EpisodeTag = classifyDirectory(meta, dirMatched, entry.Name)
		} else {
			entry.WatchState, entry.ResumePosition = classifyFile(meta, entryAbs)
			if se := mediamatch.ParseSeasonEpisode(entryAbs); se.Valid() {
				entry.EpisodeTag = se.Label()
			}
		}
	}
}

func (wc *watchlistClient) probeFileState(ctx context.Context, absFilePath, rootPath string) (string, float64) {
	if wc == nil {
		return "", 0
	}
	items, err := wc.fetchItems(ctx)
	if err != nil {
		return "", 0
	}
	metas := buildWatchMetas(items)
	meta := matchTargetToMeta(absFilePath, rootPath, metas)
	if meta == nil {
		return "", 0
	}
	return classifyFile(meta, absFilePath)
}

func (wc *watchlistClient) recentItems(ctx context.Context) RecentWatchResponse {
	if wc == nil {
		return RecentWatchResponse{Available: false, Items: []RecentWatchItem{}}
	}
	items, err := wc.fetchItems(ctx)
	if err != nil {
		return RecentWatchResponse{Available: false, Items: []RecentWatchItem{}}
	}
	metas := buildWatchMetas(items)
	var watched []*showWatchMeta
	for _, meta := range metas {
		if meta.CurrentAt.IsZero() || strings.TrimSpace(meta.CurrentPath) == "" {
			continue
		}
		watched = append(watched, meta)
	}
	slices.SortFunc(watched, func(a, b *showWatchMeta) int {
		if !a.CurrentAt.Equal(b.CurrentAt) {
			if a.CurrentAt.After(b.CurrentAt) {
				return -1
			}
			return 1
		}
		if c := strings.Compare(strings.ToLower(a.Item.Title), strings.ToLower(b.Item.Title)); c != 0 {
			return c
		}
		return strings.Compare(a.Item.Id, b.Item.Id)
	})
	if len(watched) > maxRecentWatchItems {
		watched = watched[:maxRecentWatchItems]
	}

	roots := LoadAllMediaRoots()
	result := make([]RecentWatchItem, 0, len(watched))
	for _, meta := range watched {
		rootIdx, relPath, playable := resolvePlayableHistoryFile(meta, roots)
		episodeText := meta.CurrentSE.Label()
		if episodeText == "" {
			if meta.Item.Type == watchlistapi.MediaItemTypeMovie {
				episodeText = "Movie"
			} else {
				episodeText = filepath.Base(meta.CurrentPath)
			}
		}
		fileName := filepath.Base(meta.CurrentPath)
		if playable && relPath != "" {
			fileName = filepath.Base(filepath.FromSlash(relPath))
		}
		entry := RecentWatchItem{
			ID:          meta.Item.Id,
			Title:       meta.Item.Title,
			Type:        string(meta.Item.Type),
			WatchedAt:   meta.CurrentAt.UTC().Format(time.RFC3339),
			EpisodeText: episodeText,
			FileName:    fileName,
			Position:    meta.CurrentPos,
			RootIndex:   rootIdx,
			RelPath:     relPath,
			Playable:    playable,
		}
		if playable {
			entry.FrameURL = fmt.Sprintf("/api/frame?root=%d&path=%s&t=%.2f",
				rootIdx, urlQueryEscape(relPath), meta.CurrentPos)
		}
		result = append(result, entry)
	}
	return RecentWatchResponse{Available: true, Items: result}
}

func resolvePlayableHistoryFile(meta *showWatchMeta, roots []MediaRoot) (int, string, bool) {
	if idx, rel, ok := findFileInRoots(meta.CurrentPath, roots); ok {
		return idx, rel, true
	}
	base := filepath.Base(meta.CurrentPath)
	if meta.LocalPath != "" {
		if idx, rel, ok := relocateInDir(meta.LocalPath, base, meta.CurrentSE, roots); ok {
			return idx, rel, true
		}
	}
	for _, root := range roots {
		entries, err := os.ReadDir(root.Path)
		if err != nil {
			continue
		}
		for _, entry := range entries {
			if !entry.IsDir() && isVideoFileName(entry.Name()) {
				if strings.EqualFold(entry.Name(), base) {
					return root.Index, entry.Name(), true
				}
				continue
			}
			if entry.IsDir() && mediamatch.PrepareName(entry.Name()).Matches(meta.PreparedTitle) {
				showDir := filepath.Join(root.Path, entry.Name())
				if idx, rel, ok := relocateInDir(showDir, base, meta.CurrentSE, roots); ok {
					return idx, rel, true
				}
			}
		}
	}
	return 0, "", false
}

func findFileInRoots(absFile string, roots []MediaRoot) (int, string, bool) {
	if absFile == "" || !filepath.IsAbs(absFile) {
		return 0, "", false
	}
	info, err := os.Stat(absFile)
	if err != nil || info.IsDir() || !isVideoFileName(info.Name()) {
		return 0, "", false
	}
	resolvedFile, err := filepath.EvalSymlinks(absFile)
	if err != nil {
		resolvedFile = filepath.Clean(absFile)
	}
	for _, root := range roots {
		resolvedRoot, err := filepath.EvalSymlinks(root.Path)
		if err != nil {
			resolvedRoot = filepath.Clean(root.Path)
		}
		if pathWithin(resolvedRoot, resolvedFile) {
			rel, relErr := filepath.Rel(resolvedRoot, resolvedFile)
			if relErr == nil && rel != "." && !strings.HasPrefix(rel, "..") {
				return root.Index, filepath.ToSlash(rel), true
			}
		}
	}
	return 0, "", false
}

func relocateInDir(dir, wantBase string, wantSE mediamatch.EpisodeRef, roots []MediaRoot) (int, string, bool) {
	var bySEMatch string
	var walk func(current string, depth int) string
	walk = func(current string, depth int) string {
		if depth > maxRelocateWalkDepth {
			return ""
		}
		entries, err := os.ReadDir(current)
		if err != nil {
			return ""
		}
		for _, entry := range entries {
			if strings.HasPrefix(entry.Name(), ".") {
				continue
			}
			full := filepath.Join(current, entry.Name())
			if entry.IsDir() {
				if found := walk(full, depth+1); found != "" {
					return found
				}
				continue
			}
			if !isVideoFileName(entry.Name()) {
				continue
			}
			if wantBase != "" && strings.EqualFold(entry.Name(), wantBase) {
				return full
			}
			if bySEMatch == "" && wantSE.Valid() && mediamatch.ParseSeasonEpisode(full) == wantSE {
				bySEMatch = full
			}
		}
		return ""
	}

	found := walk(dir, 0)
	if found == "" {
		found = bySEMatch
	}
	if found == "" {
		return 0, "", false
	}
	return findFileInRoots(found, roots)
}
