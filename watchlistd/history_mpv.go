// Path resolution and snapshot encode/decode for watch history.

package watchlist

import (
	"encoding/base32"
	"encoding/hex"
	"encoding/json/v2"
	"net/url"
	"os"
	pathpkg "path"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
)

const LocalWatchHistoryExportInterval = 1 * time.Hour

const (
	// MPV writes local wall-clock timestamps; parse them in time.Local before
	// converting the resulting instant to UTC.
	mpvLocalTimestampLayout        = "2006-01-02 15:04:05"
	mpvLocalISO8601TimestampLayout = "2006-01-02T15:04:05"
	mpvLegacyTimestampLayout       = "02/Jan/06 15:04:05"
	mpvCustomTimestampLayout       = "02/01/2006 15:04:05"
)

// DATA CONTRACT: synced across hosts in history/<hostname>.json; existing
// fields are additive-only for backward compatibility.
type LocalShowWatchHistory struct {
	ID                         string    `json:"id"`
	Title                      string    `json:"title,omitempty"`
	LastWatchedAt              time.Time `json:"last_watched_at,omitzero"`
	LastWatchedPath            string    `json:"last_watched_path,omitempty"`
	LastWatchedPosition        *float64  `json:"last_watched_position,omitempty"`
	TorrentLastWatchedAt       time.Time `json:"torrent_last_watched_at,omitzero"`
	TorrentLastWatchedPath     string    `json:"torrent_last_watched_path,omitempty"`
	TorrentLastWatchedPosition *float64  `json:"torrent_last_watched_position,omitempty"`
	// Lets the history frame reopen the release without guessing from a file name.
	TorrentLastWatchedSource *string `json:"torrent_last_watched_source,omitempty"`
	TorrentLastWatchedHash   *string `json:"torrent_last_watched_hash,omitempty"`
	TorrentLastWatchedFileID *int64  `json:"torrent_last_watched_file_id,omitempty"`
	// Reported is set when the player named the item explicitly, so its path is
	// authoritative even though the file name does not look like the title.
	Reported bool `json:"reported,omitzero"`
	// Every play this host has seen, newest first. The last_* fields above stay
	// the source of truth for the current one.
	ViewHistory []ViewHistoryEntry `json:"view_history,omitempty"`
}

// Single source of truth for playback, written to <baseDir>/history/<hostname>.json
// and merged across hosts so the newest last_watched_at wins everywhere.
type LocalWatchHistorySnapshot struct {
	Hostname   string                  `json:"hostname"`
	ExportedAt time.Time               `json:"exported_at"`
	Shows      []LocalShowWatchHistory `json:"shows"`
}

var (
	localShowWatchHistoryJSONStructFields = jsonStructFieldsFor(LocalShowWatchHistory{})
	localShowWatchHistoryJSONFields       = localShowWatchHistoryJSONStructFields.names()
	localWatchHistorySnapshotJSONFields   = jsonStructFieldsFor(LocalWatchHistorySnapshot{})
	localShowWatchHistoryIDFieldName      = localShowWatchHistoryJSONStructFields.key("ID")
	localWatchHistoryShowsFieldName       = localWatchHistorySnapshotJSONFields.key("Shows")
	localWatchHistoryHostnameFieldName    = localWatchHistorySnapshotJSONFields.key("Hostname")
	localWatchHistoryExportedAtFieldName  = localWatchHistorySnapshotJSONFields.key("ExportedAt")
	localWatchHistoryMu                   watchlistMutex

	customDateRegex = regexp.MustCompile(`^[A-Za-z]+/[A-Za-z]+\s+(\d{1,2}/\d{1,2}/\d{4})\s+(\d{1,2}:\d{2}:\d{2})$`)
	isoPrefixRegex  = regexp.MustCompile(`^\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}(:\d{2})?`)
	positionRegex   = regexp.MustCompile(`time\s*=\s*(-?[0-9]+(?:\.[0-9]+)?)`)
)

func GetHistoryDir(baseDir string) string {
	if strings.TrimSpace(baseDir) == "" {
		baseDir = getBaseDir()
	}
	return filepath.Join(baseDir, "history")
}

func GetHistoryFilePath(baseDir, hostname string) string {
	return filepath.Join(GetHistoryDir(baseDir), hostname+".json")
}

func GetMpvHistoryPath() string {
	if env := strings.TrimSpace(os.Getenv("MPV_HISTORY_PATH")); env != "" {
		return filepath.Clean(expandHome(env))
	}
	if xdg := strings.TrimSpace(os.Getenv("XDG_CONFIG_HOME")); xdg != "" {
		return filepath.Join(filepath.Clean(expandHome(xdg)), "mpv", "mpvHistory.log")
	}
	if home := os.Getenv("HOME"); home != "" {
		return filepath.Join(home, ".config", "mpv", "mpvHistory.log")
	}
	return ""
}

// True when the snapshot is missing, stale, or older than the log. The interval
// uses this host's last-attempt stamp so no-op exports do not rewrite shared data.
func ShouldExportLocalWatchHistory(baseDir, hostname, mpvPath string, now time.Time) bool {
	path := GetHistoryFilePath(baseDir, hostname)
	info, err := os.Stat(path)
	if err != nil {
		return true
	}

	var snapshotTime time.Time
	if data, err := os.ReadFile(path); err == nil {
		var snapshot LocalWatchHistorySnapshot
		if err := json.Unmarshal(data, &snapshot); err == nil && !snapshot.ExportedAt.IsZero() {
			snapshotTime = snapshot.ExportedAt
		}
	}
	if snapshotTime.IsZero() {
		snapshotTime = info.ModTime()
	}
	if exportedAt, ok := GetWatchHistoryExported(hostname); ok && exportedAt.After(snapshotTime) {
		snapshotTime = exportedAt
	}

	if now.Sub(snapshotTime) >= LocalWatchHistoryExportInterval {
		return true
	}

	if mpvPath != "" {
		if mpvInfo, err := os.Stat(mpvPath); err == nil {
			if mpvInfo.ModTime().After(snapshotTime) {
				return true
			}
		}
	}

	return false
}

func parseMpvLogTimestamp(tsStr string) (time.Time, bool) {
	tsStr = strings.TrimSpace(tsStr)
	if tsStr == "" {
		return time.Time{}, false
	}
	if t, err := time.ParseInLocation(mpvLocalTimestampLayout, tsStr, time.Local); err == nil {
		return t.UTC(), true
	}
	if t, err := time.Parse(time.RFC3339, tsStr); err == nil {
		return t.UTC(), true
	}
	if t, err := time.ParseInLocation(mpvLocalISO8601TimestampLayout, tsStr, time.Local); err == nil {
		return t.UTC(), true
	}
	if t, err := time.ParseInLocation(mpvLegacyTimestampLayout, tsStr, time.Local); err == nil {
		return t.UTC(), true
	}
	if match := customDateRegex.FindStringSubmatch(tsStr); len(match) == 3 {
		combined := match[1] + " " + match[2]
		if t, err := time.ParseInLocation(mpvCustomTimestampLayout, combined, time.Local); err == nil {
			return t.UTC(), true
		}
	}
	return time.Time{}, false
}

type mpvHistoryEntry struct {
	path      string
	timestamp time.Time
	stream    bool
}

func parseMpvHistoryLine(line string) (mpvHistoryEntry, bool) {
	line = strings.TrimSpace(line)
	if line == "" {
		return mpvHistoryEntry{}, false
	}

	var ts time.Time
	var pathPart string

	if strings.HasPrefix(line, "[") {
		closeIdx := strings.Index(line, "]")
		if closeIdx > 1 {
			tsStr := line[1:closeIdx]
			if t, ok := parseMpvLogTimestamp(tsStr); ok {
				ts = t
			}
			pathPart = strings.TrimSpace(line[closeIdx+1:])
		} else {
			pathPart = line
		}
	} else if match := isoPrefixRegex.FindString(line); match != "" {
		if t, ok := parseMpvLogTimestamp(match); ok {
			ts = t
		}
		pathPart = strings.TrimSpace(line[len(match):])
	} else {
		pathPart = line
	}

	head, tail := pathPart, ""
	if pipeIdx := strings.Index(pathPart, "|"); pipeIdx >= 0 {
		head = strings.TrimSpace(pathPart[:pipeIdx])
		tail = strings.TrimSpace(pathPart[pipeIdx+1:])
	}

	if streamPath := torrentFileNameFromHistory(head, tail); streamPath != "" {
		return mpvHistoryEntry{path: streamPath, timestamp: ts, stream: true}, true
	}
	// A non-torrent URL (a peer's served copy) is not a path here; the head beside
	// it is only the window title.
	if strings.Contains(tail, "://") || strings.Contains(head, "://") {
		return mpvHistoryEntry{}, false
	}

	pathPart = stripHistoryPathDecorations(head)
	if pathPart == "" {
		return mpvHistoryEntry{}, false
	}

	return mpvHistoryEntry{path: pathPart, timestamp: ts}, true
}

func stripHistoryPathDecorations(pathPart string) string {
	if len(pathPart) >= 2 {
		first := pathPart[0]
		last := pathPart[len(pathPart)-1]
		if (first == '"' && last == '"') || (first == '\'' && last == '\'') {
			pathPart = strings.TrimSpace(pathPart[1 : len(pathPart)-1])
		}
	}

	if strings.HasSuffix(pathPart, ")") {
		if openParen := strings.LastIndex(pathPart, " ("); openParen > 0 {
			pathPart = strings.TrimSpace(pathPart[:openParen])
		}
	}
	return pathPart
}

// Stream URLs carry the infohash and file id either as link/index query
// parameters or in the /torrents/<hash>/stream/<id>/<name> path.
type torrentStreamRef struct {
	FileName  string
	Hash      string
	FileID    int64
	HasFileID bool
}

func parseTorrentStreamURL(value string) (torrentStreamRef, bool) {
	parsed, ok := torrentStreamURL(value)
	if !ok {
		return torrentStreamRef{}, false
	}
	name := pathpkg.Base(parsed.Path)
	if name == "" || name == "." || name == "/" {
		return torrentStreamRef{}, false
	}
	ref := torrentStreamRef{FileName: name}
	query := parsed.Query()
	ref.Hash = infoHashFromSource(query.Get("link"))
	if fileID, err := strconv.ParseInt(strings.TrimSpace(query.Get("index")), 10, 64); err == nil && fileID > 0 {
		ref.FileID = fileID
		ref.HasFileID = true
	}
	if ref.Hash == "" || !ref.HasFileID {
		if pathRef, ok := torrentStreamRefFromPath(parsed.Path); ok {
			if ref.Hash == "" {
				ref.Hash = pathRef.Hash
			}
			if !ref.HasFileID {
				ref.FileID = pathRef.FileID
				ref.HasFileID = true
			}
		}
	}
	return ref, true
}

func torrentStreamRefFromPath(path string) (torrentStreamRef, bool) {
	segments := strings.Split(strings.Trim(path, "/"), "/")
	for i := 0; i+3 < len(segments); i++ {
		if segments[i] != "torrents" || segments[i+2] != "stream" {
			continue
		}
		hash := infoHashFromSource(segments[i+1])
		if hash == "" {
			continue
		}
		fileID, err := strconv.ParseInt(segments[i+3], 10, 64)
		if err != nil || fileID <= 0 {
			continue
		}
		return torrentStreamRef{Hash: hash, FileID: fileID, HasFileID: true}, true
	}
	return torrentStreamRef{}, false
}

func torrentFileNameFromHistory(head, tail string) string {
	candidates := []string{head}
	if tail != "" {
		candidates = append(candidates, strings.TrimSpace(strings.SplitN(tail, "|", 2)[0]))
	}
	for _, candidate := range candidates {
		if ref, ok := parseTorrentStreamURL(candidate); ok {
			return ref.FileName
		}
	}
	return ""
}

var infoHashPattern = regexp.MustCompile(`(?i)urn:btih:([a-z0-9]+)`)

// Normalizes a magnet, bare hash or .torrent path to a lowercase hex infohash.
func infoHashFromSource(value string) string {
	value = strings.TrimSpace(value)
	if value == "" {
		return ""
	}
	if match := infoHashPattern.FindStringSubmatch(value); len(match) == 2 {
		return normalizeInfoHash(match[1])
	}
	return normalizeInfoHash(value)
}

func normalizeInfoHash(value string) string {
	value = strings.ToLower(strings.TrimSpace(value))
	switch len(value) {
	case 40:
		if _, err := hex.DecodeString(value); err == nil {
			return value
		}
	case 32:
		raw, err := base32.StdEncoding.WithPadding(base32.NoPadding).DecodeString(strings.ToUpper(value))
		if err == nil && len(raw) == 20 {
			return hex.EncodeToString(raw)
		}
	}
	return ""
}

func isHTTPURL(value string) bool {
	lower := strings.ToLower(strings.TrimSpace(value))
	return strings.HasPrefix(lower, "http://") || strings.HasPrefix(lower, "https://")
}

func isStreamURL(path string) bool {
	return isHTTPURL(path)
}

// torrentStreamURL parses the streamer's own shape of an http URL: the infohash
// travels in link= or in /torrents/<hash>/stream/<id>, and a TorrServer-style
// /stream/ names only the file. A peer's served copy (http://host:port/media/...)
// is not one.
func torrentStreamURL(value string) (*url.URL, bool) {
	candidate := strings.TrimSpace(strings.Trim(value, "'\""))
	if !isStreamURL(candidate) {
		return nil, false
	}
	parsed, err := url.Parse(candidate)
	if err != nil || parsed.Host == "" {
		return nil, false
	}
	if infoHashFromSource(parsed.Query().Get("link")) != "" {
		return parsed, true
	}
	if _, ok := torrentStreamRefFromPath(parsed.Path); ok {
		return parsed, true
	}
	if strings.HasPrefix(parsed.Path, "/stream/") {
		return parsed, true
	}
	return nil, false
}

// Entries recorded without a position, such as a plain playlist add, have none.
func parseMpvHistoryPosition(line string) (float64, bool) {
	match := positionRegex.FindStringSubmatch(line)
	if len(match) != 2 {
		return 0, false
	}
	seconds, err := strconv.ParseFloat(match[1], 64)
	if err != nil {
		return 0, false
	}
	// mpv writes "-0" and resume_offset can make it slightly negative; canonical
	// zero keeps identical states hashing the same on every host.
	if seconds <= 0 {
		return 0, true
	}
	return seconds, true
}

func candidatesFromHistoryPath(cleanPath string) []string {
	cleanPath = filepath.Clean(cleanPath)
	fileName := filepath.Base(cleanPath)
	if strings.HasSuffix(strings.ToLower(fileName), incompleteDownloadSuffix) {
		fileName = fileName[:len(fileName)-len(incompleteDownloadSuffix)]
	}

	candidates := []string{fileName}

	dir := filepath.Dir(cleanPath)
	for i := 0; i < 6; i++ {
		base := filepath.Base(dir)
		if base == "" || base == "." || base == "/" {
			break
		}
		candidates = append(candidates, base)
		nextDir := filepath.Dir(dir)
		if nextDir == dir {
			break
		}
		dir = nextDir
	}
	return candidates
}
