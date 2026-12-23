// Per-stream reader state, status and release timing.

package watchlist

import (
	"strings"
	"time"

	"github.com/anacrolix/torrent"
)

type torrentStream struct {
	hash    string
	handle  *torrent.Torrent
	storage *memoryPieceStorage

	mu       watchlistMutex
	title    string
	readers  int
	lastUsed time.Time
	purged   bool
	dropped  bool
}

type torrentFileStatus struct {
	// File ids are 1-based.
	ID     int    `json:"id"`
	Path   string `json:"path"`
	Length int64  `json:"length"`
}

type torrentStatus struct {
	Hash        string              `json:"hash"`
	Name        string              `json:"name,omitempty"`
	Title       string              `json:"title,omitempty"`
	TorrentSize int64               `json:"torrent_size"`
	Files       []torrentFileStatus `json:"file_stats"`
}

func (s *torrentStream) status() torrentStatus {
	title := s.displayTitle()
	status := torrentStatus{Hash: s.hash, Title: title, Name: title}
	info := s.handle.Info()
	if info == nil {
		return status
	}
	if status.Name == "" {
		status.Name = info.Name
	}
	files := s.handle.Files()
	status.Files = make([]torrentFileStatus, 0, len(files))
	for index, file := range files {
		status.Files = append(status.Files, torrentFileStatus{
			ID:     index + 1,
			Path:   file.Path(),
			Length: file.Length(),
		})
		status.TorrentSize += file.Length()
	}
	return status
}

func (s *torrentStream) touch() {
	s.mu.Lock()
	s.lastUsed = time.Now()
	s.mu.Unlock()
}

func (s *torrentStream) displayTitle() string {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.title
}

func (s *torrentStream) setTitleIfEmpty(title string) {
	title = strings.TrimSpace(title)
	if title == "" {
		return
	}
	s.mu.Lock()
	if s.title == "" {
		s.title = title
	}
	s.mu.Unlock()
}

func (s *torrentStream) beginRead() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.dropped {
		return false
	}
	s.readers++
	s.purged = false
	s.lastUsed = time.Now()
	return true
}

func (s *torrentStream) hasReader() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.readers > 0
}

func (s *torrentStream) endRead() {
	s.mu.Lock()
	if s.readers > 0 {
		s.readers--
	}
	s.lastUsed = time.Now()
	s.mu.Unlock()
}

// needsPurge reports whether an idle stream still holds pieces that should be
// handed back to the OS.
func (s *torrentStream) needsPurge(now time.Time) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return !s.dropped && !s.purged && s.readers == 0 &&
		now.Sub(s.lastUsed) >= torrentIdleTimeout
}

func (s *torrentStream) markPurged() {
	s.mu.Lock()
	s.purged = true
	s.mu.Unlock()
}

// purgePieces drops every cached piece of this torrent while keeping the
// torrent registered; its metadata and file list stay available.
func (s *torrentStream) purgePieces() {
	if s.storage != nil {
		s.storage.purge(s.handle.InfoHash())
	}
}

func (s *torrentStream) markDroppedIfIdleBefore(now time.Time, timeout time.Duration) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.dropped || s.readers > 0 || now.Sub(s.lastUsed) < timeout {
		return false
	}
	s.dropped = true
	return true
}

func (s *torrentStream) idleState() (time.Time, bool) {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.lastUsed, !s.dropped && s.readers == 0
}

func (s *torrentStream) drop() {
	s.mu.Lock()
	if s.dropped {
		s.mu.Unlock()
		return
	}
	s.dropped = true
	s.mu.Unlock()
	s.handle.Drop()
}

// openFile returns a reader for a 1-based file id. It fails while the metadata
// is still being fetched, which the client polls for.
func (s *torrentStream) openFile(id int) (torrent.Reader, torrentFileStatus, error) {
	select {
	case <-s.handle.GotInfo():
	default:
		return nil, torrentFileStatus{}, errTorrentMetadataPending
	}
	files := s.handle.Files()
	if id < 1 || id > len(files) {
		return nil, torrentFileStatus{}, errTorrentUnknownFile
	}
	file := files[id-1]
	return file.NewReader(), torrentFileStatus{ID: id, Path: file.Path(), Length: file.Length()}, nil
}
