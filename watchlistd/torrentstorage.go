// Bounded in-memory piece cache for the torrent streams.

package watchlist

import (
	"context"
	"io"
	"sort"
	"sync/atomic"
	"time"

	g "github.com/anacrolix/generics"
	"github.com/anacrolix/torrent/metainfo"
	"github.com/anacrolix/torrent/storage"
)

const (
	// defaultTorrentCacheBytes bounds the shared in-memory piece cache,
	// evicted least-recently-used first so streaming cannot grow past budget.
	defaultTorrentCacheBytes = 128 << 20
	// A piece touched more recently than this is never evicted: it is almost
	// certainly inside an active reader's window.
	torrentCacheProtectWindow = time.Second
	// Sweeps are coalesced; a busy download would otherwise sort the candidate
	// list on every completed piece.
	torrentCacheSweepInterval = 100 * time.Millisecond
	// Leave this much headroom under the budget so the next few completed
	// pieces do not trigger another sweep immediately.
	torrentCacheSweepTarget = 9 // evict down to budget * 9 / 10
)

// memoryPieceStorage is an anacrolix/torrent storage backend that keeps pieces
// in one bounded, shared in-memory cache. Nothing is ever written to disk, so
// streaming never touches the SSD; the budget is enforced by evicting the
// least recently used resident pieces. anacrolix/torrent's reader notices an
// evicted piece after a failed read, marks it incomplete and downloads it
// again, so seeking backwards costs a re-download instead of unbounded RAM.
type memoryPieceStorage struct {
	budget int64
	// Fields so tests can force eviction without waiting.
	protectWindow time.Duration
	sweepInterval time.Duration

	used atomic.Int64
	mu   watchlistMutex
	// Pieces that currently hold data, i.e. the eviction candidates.
	pieces map[*memoryPiece]struct{}
	// Per-torrent storage, so a stream that stopped playing can hand its
	// pieces back while keeping the torrent (and its metadata) registered.
	torrents map[metainfo.Hash]*memoryTorrentStorage

	sweepMu   watchlistMutex
	lastSweep atomic.Int64
}

func newMemoryPieceStorage(budget int64) *memoryPieceStorage {
	if budget <= 0 {
		budget = defaultTorrentCacheBytes
	}
	return &memoryPieceStorage{
		budget:        budget,
		protectWindow: torrentCacheProtectWindow,
		sweepInterval: torrentCacheSweepInterval,
		pieces:        make(map[*memoryPiece]struct{}),
		torrents:      make(map[metainfo.Hash]*memoryTorrentStorage),
	}
}

func (s *memoryPieceStorage) OpenTorrent(
	_ context.Context,
	info *metainfo.Info,
	infoHash metainfo.Hash,
) (storage.TorrentImpl, error) {
	t := &memoryTorrentStorage{
		storage:  s,
		infoHash: infoHash,
		pieces:   make([]*memoryPiece, info.NumPieces()),
	}
	for index := range t.pieces {
		t.pieces[index] = &memoryPiece{
			storage: s,
			index:   index,
			length:  info.Piece(index).Length(),
		}
	}
	s.mu.Lock()
	s.torrents[infoHash] = t
	s.mu.Unlock()
	return storage.TorrentImpl{
		PieceWithHash: t.piece,
		Close:         t.close,
	}, nil
}

func (s *memoryPieceStorage) usedBytes() int64 {
	return s.used.Load()
}

// trackLocked updates the accounting while piece.mu is held. Keeping the map
// membership transition under the same lock as data allocation prevents a
// concurrent discard from untracking before this piece is registered.
func (s *memoryPieceStorage) trackLocked(piece *memoryPiece, size int64) {
	s.mu.Lock()
	if _, tracked := s.pieces[piece]; !tracked {
		s.pieces[piece] = struct{}{}
		s.used.Add(size)
	}
	s.mu.Unlock()
}

// untrackLocked updates the accounting while piece.mu is held, paired with
// trackLocked so the cache map and byte count cannot observe opposite states.
func (s *memoryPieceStorage) untrackLocked(piece *memoryPiece, size int64) {
	s.mu.Lock()
	if _, tracked := s.pieces[piece]; tracked {
		delete(s.pieces, piece)
		s.used.Add(-size)
	}
	s.mu.Unlock()
}

func (s *memoryPieceStorage) sweep() {
	if s.used.Load() <= s.budget {
		return
	}
	if !s.sweepMu.TryLock() {
		return
	}
	defer s.sweepMu.Unlock()

	now := time.Now().UnixNano()
	if last := s.lastSweep.Load(); now-last < int64(s.sweepInterval) {
		return
	}
	s.lastSweep.Store(now)

	s.mu.Lock()
	candidates := make([]*memoryPiece, 0, len(s.pieces))
	for piece := range s.pieces {
		candidates = append(candidates, piece)
	}
	s.mu.Unlock()

	sort.Slice(candidates, func(i, j int) bool {
		return candidates[i].lastUsed.Load() < candidates[j].lastUsed.Load()
	})
	target := s.budget * torrentCacheSweepTarget / 10
	protectAfter := now - int64(s.protectWindow)
	for _, piece := range candidates {
		if s.used.Load() <= target {
			return
		}
		if piece.lastUsed.Load() > protectAfter {
			// Candidates are oldest first: everything after this is hotter.
			return
		}
		piece.evict()
	}
}

type memoryTorrentStorage struct {
	storage  *memoryPieceStorage
	infoHash metainfo.Hash
	pieces   []*memoryPiece
}

func (t *memoryTorrentStorage) piece(p metainfo.Piece, _ g.Option[[]byte]) storage.PieceImpl {
	index := p.Index()
	if index >= 0 && index < len(t.pieces) {
		return t.pieces[index]
	}
	// Defensive: the torrent always asks for the pieces it declared.
	return &memoryPiece{storage: t.storage, index: index, length: p.Length()}
}

func (s *memoryPieceStorage) purge(infoHash metainfo.Hash) int64 {
	s.mu.Lock()
	t := s.torrents[infoHash]
	s.mu.Unlock()
	if t == nil {
		return 0
	}
	var freed int64
	for _, piece := range t.pieces {
		freed += piece.discard()
	}
	return freed
}

func (t *memoryTorrentStorage) close() error {
	for _, piece := range t.pieces {
		piece.discard()
	}
	t.storage.mu.Lock()
	delete(t.storage.torrents, t.infoHash)
	t.storage.mu.Unlock()
	return nil
}

type memoryPiece struct {
	storage *memoryPieceStorage
	index   int
	length  int64

	mu       watchlistRWMutex
	data     []byte
	complete bool
	lastUsed atomic.Int64
}

func (p *memoryPiece) touch() {
	p.lastUsed.Store(time.Now().UnixNano())
}

func (p *memoryPiece) ReadAt(b []byte, off int64) (int, error) {
	if off < 0 {
		return 0, io.EOF
	}
	p.mu.RLock()
	if p.data == nil || off >= int64(len(p.data)) {
		p.mu.RUnlock()
		return 0, io.EOF
	}
	n := copy(b, p.data[off:])
	p.mu.RUnlock()
	p.touch()
	if n < len(b) {
		return n, io.EOF
	}
	return n, nil
}

func (p *memoryPiece) WriteAt(b []byte, off int64) (int, error) {
	if off < 0 || off+int64(len(b)) > p.length {
		return 0, io.ErrShortWrite
	}
	p.mu.Lock()
	allocated := p.data == nil
	if allocated {
		p.data = make([]byte, p.length)
		p.storage.trackLocked(p, p.length)
	}
	n := copy(p.data[off:], b)
	p.mu.Unlock()
	p.touch()
	if allocated {
		p.storage.sweep()
	}
	return n, nil
}

func (p *memoryPiece) MarkComplete() error {
	p.mu.Lock()
	allocated := p.data == nil
	if allocated {
		// A padding piece completes without ever being written.
		p.data = make([]byte, p.length)
		p.storage.trackLocked(p, p.length)
	}
	p.complete = true
	p.mu.Unlock()
	p.touch()
	if allocated {
		p.storage.sweep()
	}
	return nil
}

func (p *memoryPiece) MarkNotComplete() error {
	p.mu.Lock()
	size, hadData := int64(0), p.data != nil
	if hadData {
		size = int64(len(p.data))
	}
	p.data = nil
	p.complete = false
	p.touch()
	if hadData {
		p.storage.untrackLocked(p, size)
	}
	p.mu.Unlock()
	return nil
}

func (p *memoryPiece) Completion() storage.Completion {
	p.mu.RLock()
	complete := p.complete && p.data != nil
	p.mu.RUnlock()
	return storage.Completion{Ok: true, Complete: complete}
}

func (p *memoryPiece) evict() {
	p.mu.Lock()
	if p.data == nil {
		p.mu.Unlock()
		return
	}
	size := int64(len(p.data))
	p.data = nil
	p.complete = false
	p.storage.untrackLocked(p, size)
	p.mu.Unlock()
}

func (p *memoryPiece) discard() int64 {
	p.mu.Lock()
	hadData := p.data != nil
	size := int64(0)
	if hadData {
		size = int64(len(p.data))
	}
	p.data = nil
	p.complete = false
	if hadData {
		p.storage.untrackLocked(p, size)
	}
	p.mu.Unlock()
	return size
}
