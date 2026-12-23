// Torrent service: client lifecycle, idle eviction and cache budget.

package watchlist

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"os"
	"runtime/debug"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/anacrolix/torrent"
	"github.com/anacrolix/torrent/metainfo"
)

const (
	// A reader asks for this much ahead of the playhead. mpv buffers on its own;
	// this only has to cover a seek or a slow peer without stalling.
	torrentReadAheadBytes = 4 << 20
	// A stream with no reader for this long hands its pieces back but stays
	// registered, so the file list keeps working and a later episode only has
	// to download again. A paused mpv keeps its connection open, so this fires
	// after the player exits; the grace covers a seek that reconnects.
	torrentIdleTimeout = 20 * time.Second
	// An idle torrent is removed after this long unless the retained-idle cap
	// evicts it sooner. Its metadata stays available between episodes.
	torrentRemoveTimeout = 2 * time.Hour
	// Retain a small LRU of idle torrent handles for quick episode changes.
	torrentMaxRetainedIdle = 8
	// The upload endpoint is for .torrent files, not data.
	torrentUploadLimit = 16 << 20
	// How often idle streams are dropped. Kept short so the piece cache is
	// released soon after the player closes instead of lingering for minutes.
	torrentReapInterval = 5 * time.Second
)

var (
	errTorrentMetadataPending = errors.New("torrent metadata is not available yet")
	errTorrentUnknown         = errors.New("that torrent is not being streamed")
	errTorrentUnknownFile     = errors.New("that file is not in the torrent")
	errTorrentServiceClosed   = errors.New("torrent service is closed")
)

type torrentServiceConfig struct {
	CacheBytes int64
	DisableDHT bool
	// Tests supply their own list so they never fetch the public one.
	Trackers        *trackerList
	DisableTrackers bool
	HTTPClient      *http.Client
	Logger          *slog.Logger
}

// torrentService owns the single anacrolix/torrent client used for streaming.
// The client is created on the first torrent so a daemon that never streams
// opens no sockets.
type torrentService struct {
	cfg torrentServiceConfig

	clientOnce sync.Once
	client     *torrent.Client
	clientErr  error
	storage    *memoryPieceStorage
	trackers   *trackerList
	httpClient *http.Client

	mu      watchlistMutex
	streams map[string]*torrentStream

	lifecycleMu   watchlistMutex
	closed        bool
	closeOnce     sync.Once
	trackerCtx    context.Context
	trackerCancel context.CancelFunc
	stop          chan struct{}
	stopOnce      sync.Once
	wg            sync.WaitGroup
}

func newTorrentService(cfg torrentServiceConfig) *torrentService {
	if cfg.CacheBytes <= 0 {
		cfg.CacheBytes = torrentCacheBytesFromEnv()
	}
	if cfg.Logger == nil {
		cfg.Logger = slog.Default()
	}
	trackerCtx, trackerCancel := context.WithCancel(context.Background())
	service := &torrentService{
		cfg:           cfg,
		streams:       make(map[string]*torrentStream),
		trackerCtx:    trackerCtx,
		trackerCancel: trackerCancel,
		stop:          make(chan struct{}),
		httpClient:    cfg.HTTPClient,
	}
	if service.httpClient == nil {
		service.httpClient = &http.Client{Timeout: 60 * time.Second}
	}
	return service
}

func torrentCacheBytesFromEnv() int64 {
	const defaultMB = defaultTorrentCacheBytes / (1 << 20)
	raw := strings.TrimSpace(os.Getenv("WATCHLISTD_TORRENT_CACHE_MB"))
	if raw == "" {
		return defaultMB << 20
	}
	megabytes, err := strconv.Atoi(raw)
	if err != nil || megabytes <= 0 {
		return defaultMB << 20
	}
	return int64(megabytes) << 20
}

func (s *torrentService) ensureClient() error {
	s.clientOnce.Do(func() {
		s.lifecycleMu.Lock()
		closed := s.closed
		s.lifecycleMu.Unlock()
		if closed {
			s.clientErr = errTorrentServiceClosed
			return
		}
		switch {
		case s.cfg.Trackers != nil:
			s.trackers = s.cfg.Trackers
		case s.cfg.DisableTrackers || s.cfg.DisableDHT:
			s.trackers = newTrackerList(trackerListConfig{
				Disabled: true,
				Logger:   s.cfg.Logger,
			})
		default:
			s.trackers = newTrackerList(trackerListConfig{Logger: s.cfg.Logger})
			s.trackers.start(s.trackerCtx)
		}
		if s.storage == nil {
			s.storage = newMemoryPieceStorage(s.cfg.CacheBytes)
		}
		cfg := torrent.NewDefaultClientConfig()
		cfg.DefaultStorage = s.storage
		cfg.Slogger = s.cfg.Logger
		cfg.NoDefaultPortForwarding = true
		cfg.NoDHT = s.cfg.DisableDHT
		cfg.DisableTrackers = s.cfg.DisableTrackers
		cfg.ListenPort = 0
		client, err := torrent.NewClient(cfg)
		if err != nil {
			s.clientErr = fmt.Errorf("start torrent client: %w", err)
			return
		}
		s.lifecycleMu.Lock()
		if s.closed {
			s.lifecycleMu.Unlock()
			client.Close()
			s.clientErr = errTorrentServiceClosed
			return
		}
		s.client = client
		s.wg.Add(1)
		go s.reapLoop()
		s.lifecycleMu.Unlock()
	})
	return s.clientErr
}

func (s *torrentService) Close() {
	s.closeOnce.Do(func() {
		s.lifecycleMu.Lock()
		s.closed = true
		s.trackerCancel()
		s.stopOnce.Do(func() { close(s.stop) })
		client := s.client
		s.lifecycleMu.Unlock()
		s.wg.Wait()
		s.mu.Lock()
		streams := make([]*torrentStream, 0, len(s.streams))
		for _, stream := range s.streams {
			streams = append(streams, stream)
		}
		s.streams = map[string]*torrentStream{}
		s.mu.Unlock()
		for _, stream := range streams {
			stream.drop()
		}
		if client != nil {
			client.Close()
		}
		s.releaseMemoryIfIdle()
	})
}

func (s *torrentService) reapLoop() {
	defer s.wg.Done()
	ticker := time.NewTicker(torrentReapInterval)
	defer ticker.Stop()
	for {
		select {
		case <-ticker.C:
			s.reapIdle()
		case <-s.stop:
			return
		}
	}
}

func (s *torrentService) reapIdle() {
	s.lifecycleMu.Lock()
	defer s.lifecycleMu.Unlock()
	if s.closed {
		return
	}
	now := time.Now()
	var expired []*torrentStream
	var purge []*torrentStream
	type idleTorrent struct {
		hash     string
		stream   *torrentStream
		lastUsed time.Time
	}
	var idle []idleTorrent
	s.mu.Lock()
	for hash, stream := range s.streams {
		switch {
		case stream.markDroppedIfIdleBefore(now, torrentRemoveTimeout):
			delete(s.streams, hash)
			expired = append(expired, stream)
		default:
			if stream.needsPurge(now) {
				stream.markPurged()
				purge = append(purge, stream)
			}
			if lastUsed, isIdle := stream.idleState(); isIdle {
				idle = append(idle, idleTorrent{hash: hash, stream: stream, lastUsed: lastUsed})
			}
		}
	}
	sort.Slice(idle, func(i, j int) bool { return idle[i].lastUsed.Before(idle[j].lastUsed) })
	if len(idle) > torrentMaxRetainedIdle {
		dropCount := len(idle) - torrentMaxRetainedIdle
		for _, candidate := range idle[:dropCount] {
			if s.streams[candidate.hash] == candidate.stream &&
				candidate.stream.markDroppedIfIdleBefore(now, 0) {
				delete(s.streams, candidate.hash)
				expired = append(expired, candidate.stream)
			}
		}
	}
	s.mu.Unlock()
	for _, stream := range purge {
		s.cfg.Logger.Debug("torrent stream: releasing pieces of an idle torrent",
			"hash", stream.hash)
		stream.purgePieces()
	}
	for _, stream := range expired {
		s.cfg.Logger.Debug("torrent stream: dropping expired torrent", "hash", stream.hash)
		stream.handle.Drop()
	}
	if len(purge)+len(expired) > 0 {
		s.releaseMemoryIfIdle()
	}
}

// releaseMemoryIfIdle asks Go to collect and release unused heap when no
// cached pieces or readers remain.
func (s *torrentService) releaseMemoryIfIdle() {
	if s.storage != nil && s.storage.usedBytes() > 0 {
		return
	}
	s.mu.Lock()
	busy := false
	for _, stream := range s.streams {
		if stream.hasReader() {
			busy = true
			break
		}
	}
	s.mu.Unlock()
	if busy {
		return
	}
	// FreeOSMemory collects as part of returning pages; a preceding GC doubled
	// the pause every time an idle stream was released.
	debug.FreeOSMemory()
}

func (s *torrentService) AddSource(source, title string) (*torrentStream, error) {
	if err := s.ensureClient(); err != nil {
		return nil, err
	}
	source = strings.TrimSpace(source)
	if source == "" {
		return nil, errors.New("torrent source is empty")
	}

	if fileInfo, err := os.Stat(source); err == nil && fileInfo.Mode().IsRegular() {
		metainfoFile, err := metainfo.LoadFromFile(source)
		if err != nil {
			return nil, fmt.Errorf("read torrent file: %w", err)
		}
		return s.addMetainfo(metainfoFile, title)
	}

	if isHTTPURL(source) {
		return s.addRemoteTorrent(source, title)
	}

	if strings.HasPrefix(strings.ToLower(source), "magnet:") {
		spec, err := torrent.TorrentSpecFromMagnetUri(source)
		if err != nil {
			return nil, fmt.Errorf("parse magnet link: %w", err)
		}
		if spec.InfoHash.IsZero() {
			return nil, errors.New("the magnet link has no BitTorrent v1 infohash")
		}
		return s.addSpec(spec, title)
	}

	hash, err := parseInfoHash(source)
	if err != nil {
		return nil, err
	}
	return s.addSpec(&torrent.TorrentSpec{InfoHash: hash}, title)
}

// addRemoteTorrent fetches a .torrent file from an indexer search result.
// Jackett and Rutor both hand out download URLs, and the file itself is a few
// kilobytes, so it never becomes part of the piece cache.
func (s *torrentService) addRemoteTorrent(source, title string) (*torrentStream, error) {
	request, err := http.NewRequest(http.MethodGet, source, nil)
	if err != nil {
		return nil, fmt.Errorf("build torrent download: %w", err)
	}
	response, err := s.httpClient.Do(request)
	if err != nil {
		return nil, fmt.Errorf("download torrent file: %w", err)
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("download torrent file: HTTP %d", response.StatusCode)
	}
	data, err := io.ReadAll(io.LimitReader(response.Body, torrentUploadLimit))
	if err != nil {
		return nil, fmt.Errorf("read torrent file: %w", err)
	}
	// Some indexers answer a .torrent request with a magnet redirect body.
	if trimmed := strings.TrimSpace(string(data)); strings.HasPrefix(trimmed, "magnet:") {
		return s.AddSource(trimmed, title)
	}
	metainfoFile, err := metainfo.Load(bytes.NewReader(data))
	if err != nil {
		return nil, fmt.Errorf("parse downloaded torrent: %w", err)
	}
	return s.AddMetainfo(metainfoFile, title)
}

func (s *torrentService) AddMetainfo(metainfoFile *metainfo.MetaInfo, title string) (*torrentStream, error) {
	if err := s.ensureClient(); err != nil {
		return nil, err
	}
	return s.addMetainfo(metainfoFile, title)
}

func (s *torrentService) addMetainfo(metainfoFile *metainfo.MetaInfo, title string) (*torrentStream, error) {
	if metainfoFile == nil {
		return nil, errors.New("the torrent file is empty")
	}
	return s.addSpec(torrent.TorrentSpecFromMetaInfo(metainfoFile), title)
}

func (s *torrentService) addSpec(spec *torrent.TorrentSpec, title string) (*torrentStream, error) {
	s.lifecycleMu.Lock()
	defer s.lifecycleMu.Unlock()
	if s.closed {
		return nil, errTorrentServiceClosed
	}
	if s.trackers != nil {
		spec.Trackers = s.trackers.merge(spec.Trackers)
	}
	handle, _, err := s.client.AddTorrentSpec(spec)
	if err != nil {
		return nil, fmt.Errorf("add torrent: %w", err)
	}
	hash := handle.InfoHash().HexString()
	if hash == "" {
		handle.Drop()
		return nil, errors.New("the torrent has no infohash")
	}

	s.mu.Lock()
	defer s.mu.Unlock()
	if existing, ok := s.streams[hash]; ok {
		existing.touch()
		existing.setTitleIfEmpty(title)
		return existing, nil
	}
	stream := &torrentStream{
		hash:     hash,
		handle:   handle,
		storage:  s.storage,
		title:    strings.TrimSpace(title),
		lastUsed: time.Now(),
	}
	s.streams[hash] = stream
	return stream, nil
}

func (s *torrentService) get(hash string) *torrentStream {
	hash = strings.ToLower(strings.TrimSpace(hash))
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.streams[hash]
}

func (s *torrentService) list() []*torrentStream {
	s.mu.Lock()
	defer s.mu.Unlock()
	streams := make([]*torrentStream, 0, len(s.streams))
	for _, stream := range s.streams {
		streams = append(streams, stream)
	}
	return streams
}

func (s *torrentService) drop(hash string) bool {
	s.lifecycleMu.Lock()
	defer s.lifecycleMu.Unlock()
	if s.closed {
		return false
	}
	hash = strings.ToLower(strings.TrimSpace(hash))
	s.mu.Lock()
	stream, ok := s.streams[hash]
	if ok {
		delete(s.streams, hash)
	}
	s.mu.Unlock()
	if ok {
		stream.drop()
		s.releaseMemoryIfIdle()
	}
	return ok
}

func parseInfoHash(value string) (metainfo.Hash, error) {
	var hash metainfo.Hash
	normalized := normalizeInfoHash(value)
	if normalized == "" {
		return hash, fmt.Errorf("%q is not a magnet link, infohash or .torrent file", value)
	}
	if err := hash.FromHexString(normalized); err != nil {
		return hash, fmt.Errorf("parse infohash: %w", err)
	}
	return hash, nil
}
