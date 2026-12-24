// Bounded in-memory piece cache for the torrent streams.

package streaming

import (
	"context"
	"io"
	"sort"
	"sync/atomic"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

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
type MemoryPieceStorage struct {
	Budget int64
	// Fields so tests can force eviction without waiting.
	ProtectWindow time.Duration
	SweepInterval time.Duration

	Used atomic.Int64
	Mu   core.WatchlistMutex
	// Pieces that currently hold data, i.e. the eviction candidates.
	Pieces map[*MemoryPiece]struct{}
	// Per-torrent storage, so a stream that stopped playing can hand its
	// pieces back while keeping the torrent (and its metadata) registered.
	Torrents map[metainfo.Hash]*memoryTorrentStorage

	sweepMu   core.WatchlistMutex
	lastSweep atomic.Int64
}

func NewMemoryPieceStorage(budget int64) *MemoryPieceStorage {
	if budget <= 0 {
		budget = defaultTorrentCacheBytes
	}
	return &MemoryPieceStorage{
		Budget:        budget,
		ProtectWindow: torrentCacheProtectWindow,
		SweepInterval: torrentCacheSweepInterval,
		Pieces:        make(map[*MemoryPiece]struct{}),
		Torrents:      make(map[metainfo.Hash]*memoryTorrentStorage),
	}
}

func (s *MemoryPieceStorage) OpenTorrent(
	_ context.Context,
	info *metainfo.Info,
	infoHash metainfo.Hash,
) (storage.TorrentImpl, error) {
	t := &memoryTorrentStorage{
		storage:  s,
		infoHash: infoHash,
		Pieces:   make([]*MemoryPiece, info.NumPieces()),
	}
	for index := range t.Pieces {
		t.Pieces[index] = &MemoryPiece{
			storage: s,
			index:   index,
			Length:  info.Piece(index).Length(),
		}
	}
	s.Mu.Lock()
	s.Torrents[infoHash] = t
	s.Mu.Unlock()
	return storage.TorrentImpl{
		PieceWithHash: t.piece,
		Close:         t.close,
	}, nil
}

func (s *MemoryPieceStorage) UsedBytes() int64 {
	return s.Used.Load()
}

// trackLocked updates the accounting while piece.mu is held. Keeping the map
// membership transition under the same lock as data allocation prevents a
// concurrent discard from untracking before this piece is registered.
func (s *MemoryPieceStorage) trackLocked(piece *MemoryPiece, size int64) {
	s.Mu.Lock()
	if _, tracked := s.Pieces[piece]; !tracked {
		s.Pieces[piece] = struct{}{}
		s.Used.Add(size)
	}
	s.Mu.Unlock()
}

// untrackLocked updates the accounting while piece.mu is held, paired with
// trackLocked so the cache map and byte count cannot observe opposite states.
func (s *MemoryPieceStorage) untrackLocked(piece *MemoryPiece, size int64) {
	s.Mu.Lock()
	if _, tracked := s.Pieces[piece]; tracked {
		delete(s.Pieces, piece)
		s.Used.Add(-size)
	}
	s.Mu.Unlock()
}

func (s *MemoryPieceStorage) Sweep() {
	if s.Used.Load() <= s.Budget {
		return
	}
	if !s.sweepMu.TryLock() {
		return
	}
	defer s.sweepMu.Unlock()

	now := time.Now().UnixNano()
	if last := s.lastSweep.Load(); now-last < int64(s.SweepInterval) {
		return
	}
	s.lastSweep.Store(now)

	s.Mu.Lock()
	candidates := make([]*MemoryPiece, 0, len(s.Pieces))
	for piece := range s.Pieces {
		candidates = append(candidates, piece)
	}
	s.Mu.Unlock()

	sort.Slice(candidates, func(i, j int) bool {
		return candidates[i].lastUsed.Load() < candidates[j].lastUsed.Load()
	})
	target := s.Budget * torrentCacheSweepTarget / 10
	protectAfter := now - int64(s.ProtectWindow)
	for _, piece := range candidates {
		if s.Used.Load() <= target {
			return
		}
		if piece.lastUsed.Load() > protectAfter {
			// Candidates are oldest first: everything after this is hotter.
			return
		}
		piece.Evict()
	}
}

type memoryTorrentStorage struct {
	storage  *MemoryPieceStorage
	infoHash metainfo.Hash
	Pieces   []*MemoryPiece
}

func (t *memoryTorrentStorage) piece(p metainfo.Piece, _ g.Option[[]byte]) storage.PieceImpl {
	index := p.Index()
	if index >= 0 && index < len(t.Pieces) {
		return t.Pieces[index]
	}
	// Defensive: the torrent always asks for the pieces it declared.
	return &MemoryPiece{storage: t.storage, index: index, Length: p.Length()}
}

func (s *MemoryPieceStorage) Purge(infoHash metainfo.Hash) int64 {
	s.Mu.Lock()
	t := s.Torrents[infoHash]
	s.Mu.Unlock()
	if t == nil {
		return 0
	}
	var freed int64
	for _, piece := range t.Pieces {
		freed += piece.Discard()
	}
	return freed
}

func (t *memoryTorrentStorage) close() error {
	for _, piece := range t.Pieces {
		piece.Discard()
	}
	t.storage.Mu.Lock()
	delete(t.storage.Torrents, t.infoHash)
	t.storage.Mu.Unlock()
	return nil
}

type MemoryPiece struct {
	storage *MemoryPieceStorage
	index   int
	Length  int64

	Mu       core.WatchlistRWMutex
	Data     []byte
	complete bool
	lastUsed atomic.Int64
}

func (p *MemoryPiece) Touch() {
	p.lastUsed.Store(time.Now().UnixNano())
}

func (p *MemoryPiece) ReadAt(b []byte, off int64) (int, error) {
	if off < 0 {
		return 0, io.EOF
	}
	p.Mu.RLock()
	if p.Data == nil || off >= int64(len(p.Data)) {
		p.Mu.RUnlock()
		return 0, io.EOF
	}
	n := copy(b, p.Data[off:])
	p.Mu.RUnlock()
	p.Touch()
	if n < len(b) {
		return n, io.EOF
	}
	return n, nil
}

func (p *MemoryPiece) WriteAt(b []byte, off int64) (int, error) {
	if off < 0 || off+int64(len(b)) > p.Length {
		return 0, io.ErrShortWrite
	}
	p.Mu.Lock()
	allocated := p.Data == nil
	if allocated {
		p.Data = make([]byte, p.Length)
		p.storage.trackLocked(p, p.Length)
	}
	n := copy(p.Data[off:], b)
	p.Mu.Unlock()
	p.Touch()
	if allocated {
		p.storage.Sweep()
	}
	return n, nil
}

func (p *MemoryPiece) MarkComplete() error {
	p.Mu.Lock()
	allocated := p.Data == nil
	if allocated {
		// A padding piece completes without ever being written.
		p.Data = make([]byte, p.Length)
		p.storage.trackLocked(p, p.Length)
	}
	p.complete = true
	p.Mu.Unlock()
	p.Touch()
	if allocated {
		p.storage.Sweep()
	}
	return nil
}

func (p *MemoryPiece) MarkNotComplete() error {
	p.Mu.Lock()
	size, hadData := int64(0), p.Data != nil
	if hadData {
		size = int64(len(p.Data))
	}
	p.Data = nil
	p.complete = false
	p.Touch()
	if hadData {
		p.storage.untrackLocked(p, size)
	}
	p.Mu.Unlock()
	return nil
}

func (p *MemoryPiece) Completion() storage.Completion {
	p.Mu.RLock()
	complete := p.complete && p.Data != nil
	p.Mu.RUnlock()
	return storage.Completion{Ok: true, Complete: complete}
}

func (p *MemoryPiece) Evict() {
	p.Mu.Lock()
	if p.Data == nil {
		p.Mu.Unlock()
		return
	}
	size := int64(len(p.Data))
	p.Data = nil
	p.complete = false
	p.storage.untrackLocked(p, size)
	p.Mu.Unlock()
}

func (p *MemoryPiece) Discard() int64 {
	p.Mu.Lock()
	hadData := p.Data != nil
	size := int64(0)
	if hadData {
		size = int64(len(p.Data))
	}
	p.Data = nil
	p.complete = false
	if hadData {
		p.storage.untrackLocked(p, size)
	}
	p.Mu.Unlock()
	return size
}
