// Torrent service: client lifecycle, idle eviction and cache budget.

package streaming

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

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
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
	TorrentIdleTimeout = 20 * time.Second
	// An idle torrent is removed after this long unless the retained-idle cap
	// evicts it sooner. Its metadata stays available between episodes.
	TorrentRemoveTimeout = 2 * time.Hour
	// Retain a small LRU of idle torrent handles for quick episode changes.
	TorrentMaxRetainedIdle = 8
	// The upload endpoint is for .torrent files, not data.
	TorrentUploadLimit = 16 << 20
	// How often idle streams are dropped. Kept short so the piece cache is
	// released soon after the player closes instead of lingering for minutes.
	torrentReapInterval = 5 * time.Second
)

var (
	ErrTorrentMetadataPending = errors.New("torrent metadata is not available yet")
	ErrTorrentUnknown         = errors.New("that torrent is not being streamed")
	errTorrentUnknownFile     = errors.New("that file is not in the torrent")
	ErrTorrentServiceClosed   = errors.New("torrent service is closed")
)

type TorrentServiceConfig struct {
	CacheBytes int64
	DisableDHT bool
	// Tests supply their own list so they never fetch the public one.
	Trackers        *TrackerList
	DisableTrackers bool
	HTTPClient      *http.Client
	Logger          *slog.Logger
}

// torrentService owns the single anacrolix/torrent client used for streaming.
// The client is created on the first torrent so a daemon that never streams
// opens no sockets.
type TorrentService struct {
	cfg TorrentServiceConfig

	clientOnce sync.Once
	Client     *torrent.Client
	clientErr  error
	Storage    *MemoryPieceStorage
	Trackers   *TrackerList
	httpClient *http.Client

	Mu      core.WatchlistMutex
	Streams map[string]*TorrentStream

	lifecycleMu   core.WatchlistMutex
	closed        bool
	closeOnce     sync.Once
	trackerCtx    context.Context
	trackerCancel context.CancelFunc
	stop          chan struct{}
	stopOnce      sync.Once
	wg            sync.WaitGroup
}

func NewTorrentService(cfg TorrentServiceConfig) *TorrentService {
	if cfg.CacheBytes <= 0 {
		cfg.CacheBytes = torrentCacheBytesFromEnv()
	}
	if cfg.Logger == nil {
		cfg.Logger = slog.Default()
	}
	trackerCtx, trackerCancel := context.WithCancel(context.Background())
	service := &TorrentService{
		cfg:           cfg,
		Streams:       make(map[string]*TorrentStream),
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

func (s *TorrentService) EnsureClient() error {
	s.clientOnce.Do(func() {
		s.lifecycleMu.Lock()
		closed := s.closed
		s.lifecycleMu.Unlock()
		if closed {
			s.clientErr = ErrTorrentServiceClosed
			return
		}
		switch {
		case s.cfg.Trackers != nil:
			s.Trackers = s.cfg.Trackers
		case s.cfg.DisableTrackers || s.cfg.DisableDHT:
			s.Trackers = NewTrackerList(TrackerListConfig{
				Disabled: true,
				Logger:   s.cfg.Logger,
			})
		default:
			s.Trackers = NewTrackerList(TrackerListConfig{Logger: s.cfg.Logger})
			s.Trackers.start(s.trackerCtx)
		}
		if s.Storage == nil {
			s.Storage = NewMemoryPieceStorage(s.cfg.CacheBytes)
		}
		cfg := torrent.NewDefaultClientConfig()
		cfg.DefaultStorage = s.Storage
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
			s.clientErr = ErrTorrentServiceClosed
			return
		}
		s.Client = client
		s.wg.Add(1)
		go s.reapLoop()
		s.lifecycleMu.Unlock()
	})
	return s.clientErr
}

func (s *TorrentService) Close() {
	s.closeOnce.Do(func() {
		s.lifecycleMu.Lock()
		s.closed = true
		s.trackerCancel()
		s.stopOnce.Do(func() { close(s.stop) })
		client := s.Client
		s.lifecycleMu.Unlock()
		s.wg.Wait()
		s.Mu.Lock()
		streams := make([]*TorrentStream, 0, len(s.Streams))
		for _, stream := range s.Streams {
			streams = append(streams, stream)
		}
		s.Streams = map[string]*TorrentStream{}
		s.Mu.Unlock()
		for _, stream := range streams {
			stream.Drop()
		}
		if client != nil {
			client.Close()
		}
		s.releaseMemoryIfIdle()
	})
}

func (s *TorrentService) reapLoop() {
	defer s.wg.Done()
	ticker := time.NewTicker(torrentReapInterval)
	defer ticker.Stop()
	for {
		select {
		case <-ticker.C:
			s.ReapIdle()
		case <-s.stop:
			return
		}
	}
}

func (s *TorrentService) ReapIdle() {
	s.lifecycleMu.Lock()
	defer s.lifecycleMu.Unlock()
	if s.closed {
		return
	}
	now := time.Now()
	var expired []*TorrentStream
	var purge []*TorrentStream
	type idleTorrent struct {
		hash     string
		stream   *TorrentStream
		lastUsed time.Time
	}
	var idle []idleTorrent
	s.Mu.Lock()
	for hash, stream := range s.Streams {
		switch {
		case stream.markDroppedIfIdleBefore(now, TorrentRemoveTimeout):
			delete(s.Streams, hash)
			expired = append(expired, stream)
		default:
			if stream.NeedsPurge(now) {
				stream.markPurged()
				purge = append(purge, stream)
			}
			if lastUsed, isIdle := stream.idleState(); isIdle {
				idle = append(idle, idleTorrent{hash: hash, stream: stream, lastUsed: lastUsed})
			}
		}
	}
	sort.Slice(idle, func(i, j int) bool { return idle[i].lastUsed.Before(idle[j].lastUsed) })
	if len(idle) > TorrentMaxRetainedIdle {
		dropCount := len(idle) - TorrentMaxRetainedIdle
		for _, candidate := range idle[:dropCount] {
			if s.Streams[candidate.hash] == candidate.stream &&
				candidate.stream.markDroppedIfIdleBefore(now, 0) {
				delete(s.Streams, candidate.hash)
				expired = append(expired, candidate.stream)
			}
		}
	}
	s.Mu.Unlock()
	for _, stream := range purge {
		s.cfg.Logger.Debug("torrent stream: releasing pieces of an idle torrent",
			"hash", stream.Hash)
		stream.purgePieces()
	}
	for _, stream := range expired {
		s.cfg.Logger.Debug("torrent stream: dropping expired torrent", "hash", stream.Hash)
		stream.Handle.Drop()
	}
	if len(purge)+len(expired) > 0 {
		s.releaseMemoryIfIdle()
	}
}

// releaseMemoryIfIdle asks Go to collect and release unused heap when no
// cached pieces or readers remain.
func (s *TorrentService) releaseMemoryIfIdle() {
	if s.Storage != nil && s.Storage.UsedBytes() > 0 {
		return
	}
	s.Mu.Lock()
	busy := false
	for _, stream := range s.Streams {
		if stream.hasReader() {
			busy = true
			break
		}
	}
	s.Mu.Unlock()
	if busy {
		return
	}
	// FreeOSMemory collects as part of returning pages; a preceding GC doubled
	// the pause every time an idle stream was released.
	debug.FreeOSMemory()
}

func (s *TorrentService) AddSource(source, title string) (*TorrentStream, error) {
	if err := s.EnsureClient(); err != nil {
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

	if core.IsHTTPURL(source) {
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

	hash, err := ParseInfoHash(source)
	if err != nil {
		return nil, err
	}
	return s.addSpec(&torrent.TorrentSpec{InfoHash: hash}, title)
}

// addRemoteTorrent fetches a .torrent file from an indexer search result.
// Jackett and Rutor both hand out download URLs, and the file itself is a few
// kilobytes, so it never becomes part of the piece cache.
func (s *TorrentService) addRemoteTorrent(source, title string) (*TorrentStream, error) {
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
	data, err := io.ReadAll(io.LimitReader(response.Body, TorrentUploadLimit))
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

func (s *TorrentService) AddMetainfo(metainfoFile *metainfo.MetaInfo, title string) (*TorrentStream, error) {
	if err := s.EnsureClient(); err != nil {
		return nil, err
	}
	return s.addMetainfo(metainfoFile, title)
}

func (s *TorrentService) addMetainfo(metainfoFile *metainfo.MetaInfo, title string) (*TorrentStream, error) {
	if metainfoFile == nil {
		return nil, errors.New("the torrent file is empty")
	}
	return s.addSpec(torrent.TorrentSpecFromMetaInfo(metainfoFile), title)
}

func (s *TorrentService) addSpec(spec *torrent.TorrentSpec, title string) (*TorrentStream, error) {
	s.lifecycleMu.Lock()
	defer s.lifecycleMu.Unlock()
	if s.closed {
		return nil, ErrTorrentServiceClosed
	}
	if s.Trackers != nil {
		spec.Trackers = s.Trackers.Merge(spec.Trackers)
	}
	handle, _, err := s.Client.AddTorrentSpec(spec)
	if err != nil {
		return nil, fmt.Errorf("add torrent: %w", err)
	}
	hash := handle.InfoHash().HexString()
	if hash == "" {
		handle.Drop()
		return nil, errors.New("the torrent has no infohash")
	}

	s.Mu.Lock()
	defer s.Mu.Unlock()
	if existing, ok := s.Streams[hash]; ok {
		existing.Touch()
		existing.setTitleIfEmpty(title)
		return existing, nil
	}
	stream := &TorrentStream{
		Hash:     hash,
		Handle:   handle,
		Storage:  s.Storage,
		Title:    strings.TrimSpace(title),
		LastUsed: time.Now(),
	}
	s.Streams[hash] = stream
	return stream, nil
}

func (s *TorrentService) Get(hash string) *TorrentStream {
	hash = strings.ToLower(strings.TrimSpace(hash))
	s.Mu.Lock()
	defer s.Mu.Unlock()
	return s.Streams[hash]
}

func (s *TorrentService) List() []*TorrentStream {
	s.Mu.Lock()
	defer s.Mu.Unlock()
	streams := make([]*TorrentStream, 0, len(s.Streams))
	for _, stream := range s.Streams {
		streams = append(streams, stream)
	}
	return streams
}

func (s *TorrentService) Drop(hash string) bool {
	s.lifecycleMu.Lock()
	defer s.lifecycleMu.Unlock()
	if s.closed {
		return false
	}
	hash = strings.ToLower(strings.TrimSpace(hash))
	s.Mu.Lock()
	stream, ok := s.Streams[hash]
	if ok {
		delete(s.Streams, hash)
	}
	s.Mu.Unlock()
	if ok {
		stream.Drop()
		s.releaseMemoryIfIdle()
	}
	return ok
}

func ParseInfoHash(value string) (metainfo.Hash, error) {
	var hash metainfo.Hash
	normalized := core.NormalizeInfoHash(value)
	if normalized == "" {
		return hash, fmt.Errorf("%q is not a magnet link, infohash or .torrent file", value)
	}
	if err := hash.FromHexString(normalized); err != nil {
		return hash, fmt.Errorf("parse infohash: %w", err)
	}
	return hash, nil
}
