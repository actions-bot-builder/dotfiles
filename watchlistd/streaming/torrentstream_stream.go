// Per-stream reader state, status and release timing.

package streaming

import (
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/anacrolix/torrent"
)

type TorrentStream struct {
	Hash    string
	Handle  *torrent.Torrent
	Storage *MemoryPieceStorage

	Mu       core.WatchlistMutex
	Title    string
	Readers  int
	LastUsed time.Time
	Purged   bool
	Dropped  bool
}

type TorrentFileStatus struct {
	// File ids are 1-based.
	ID     int    `json:"id"`
	Path   string `json:"path"`
	Length int64  `json:"length"`
}

type TorrentStatus struct {
	Hash           string              `json:"hash"`
	Name           string              `json:"name,omitempty"`
	Title          string              `json:"title,omitempty"`
	TorrentSize    int64               `json:"torrent_size"`
	Files          []TorrentFileStatus `json:"file_stats"`
	BytesCompleted int64               `json:"bytes_completed"`
	BytesMissing   int64               `json:"bytes_missing"`
	ActivePeers    int                 `json:"active_peers"`
	TotalPeers     int                 `json:"total_peers"`
	Readers        int                 `json:"readers"`
}

func (s *TorrentStream) readerCount() int {
	s.Mu.Lock()
	defer s.Mu.Unlock()
	return s.Readers
}

func (s *TorrentStream) Status() TorrentStatus {
	title := s.DisplayTitle()
	status := TorrentStatus{Hash: s.Hash, Title: title, Name: title, Readers: s.readerCount()}
	if s.Handle == nil {
		return status
	}
	gauges := s.Handle.Stats()
	status.ActivePeers = gauges.ActivePeers
	status.TotalPeers = gauges.TotalPeers
	info := s.Handle.Info()
	if info == nil {
		return status
	}
	if status.Name == "" {
		status.Name = info.Name
	}
	files := s.Handle.Files()
	status.Files = make([]TorrentFileStatus, 0, len(files))
	for index, file := range files {
		status.Files = append(status.Files, TorrentFileStatus{
			ID:     index + 1,
			Path:   file.Path(),
			Length: file.Length(),
		})
		status.TorrentSize += file.Length()
	}
	if completed := s.Handle.BytesCompleted(); completed > 0 {
		status.BytesCompleted = completed
	}
	if status.TorrentSize > status.BytesCompleted {
		status.BytesMissing = status.TorrentSize - status.BytesCompleted
	}
	return status
}

func (s *TorrentStream) Touch() {
	s.Mu.Lock()
	s.LastUsed = time.Now()
	s.Mu.Unlock()
}

func (s *TorrentStream) DisplayTitle() string {
	s.Mu.Lock()
	defer s.Mu.Unlock()
	return s.Title
}

func (s *TorrentStream) setTitleIfEmpty(title string) {
	title = strings.TrimSpace(title)
	if title == "" {
		return
	}
	s.Mu.Lock()
	if s.Title == "" {
		s.Title = title
	}
	s.Mu.Unlock()
}

func (s *TorrentStream) BeginRead() bool {
	s.Mu.Lock()
	defer s.Mu.Unlock()
	if s.Dropped {
		return false
	}
	s.Readers++
	s.Purged = false
	s.LastUsed = time.Now()
	return true
}

func (s *TorrentStream) hasReader() bool {
	s.Mu.Lock()
	defer s.Mu.Unlock()
	return s.Readers > 0
}

func (s *TorrentStream) EndRead() {
	s.Mu.Lock()
	if s.Readers > 0 {
		s.Readers--
	}
	s.LastUsed = time.Now()
	s.Mu.Unlock()
}

// needsPurge reports whether an idle stream still holds pieces that should be
// handed back to the OS.
func (s *TorrentStream) NeedsPurge(now time.Time) bool {
	s.Mu.Lock()
	defer s.Mu.Unlock()
	return !s.Dropped && !s.Purged && s.Readers == 0 &&
		now.Sub(s.LastUsed) >= TorrentIdleTimeout
}

func (s *TorrentStream) markPurged() {
	s.Mu.Lock()
	s.Purged = true
	s.Mu.Unlock()
}

// purgePieces drops every cached piece of this torrent while keeping the
// torrent registered; its metadata and file list stay available.
func (s *TorrentStream) purgePieces() {
	if s.Storage != nil {
		s.Storage.Purge(s.Handle.InfoHash())
	}
}

func (s *TorrentStream) markDroppedIfIdleBefore(now time.Time, timeout time.Duration) bool {
	s.Mu.Lock()
	defer s.Mu.Unlock()
	if s.Dropped || s.Readers > 0 || now.Sub(s.LastUsed) < timeout {
		return false
	}
	s.Dropped = true
	return true
}

func (s *TorrentStream) idleState() (time.Time, bool) {
	s.Mu.Lock()
	defer s.Mu.Unlock()
	return s.LastUsed, !s.Dropped && s.Readers == 0
}

func (s *TorrentStream) Drop() {
	s.Mu.Lock()
	if s.Dropped {
		s.Mu.Unlock()
		return
	}
	s.Dropped = true
	s.Mu.Unlock()
	s.Handle.Drop()
}

// openFile returns a reader for a 1-based file id. It fails while the metadata
// is still being fetched, which the client polls for.
func (s *TorrentStream) OpenFile(id int) (torrent.Reader, TorrentFileStatus, error) {
	select {
	case <-s.Handle.GotInfo():
	default:
		return nil, TorrentFileStatus{}, ErrTorrentMetadataPending
	}
	files := s.Handle.Files()
	if id < 1 || id > len(files) {
		return nil, TorrentFileStatus{}, errTorrentUnknownFile
	}
	file := files[id-1]
	return file.NewReader(), TorrentFileStatus{ID: id, Path: file.Path(), Length: file.Length()}, nil
}
