package watchlist

import (
	"bytes"
	"context"
	"encoding/base32"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"mime/multipart"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	"github.com/anacrolix/torrent"
	"github.com/anacrolix/torrent/bencode"
	"github.com/anacrolix/torrent/metainfo"
	"github.com/anacrolix/torrent/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func discardLogger() *slog.Logger {
	return slog.New(slog.DiscardHandler)
}

func newTestTorrentService(t *testing.T, cacheBytes int64) *streaming.TorrentService {
	t.Helper()
	service := streaming.NewTorrentService(streaming.TorrentServiceConfig{
		CacheBytes:      cacheBytes,
		DisableDHT:      true,
		DisableTrackers: true,
		Logger:          discardLogger(),
	})
	t.Cleanup(service.Close)
	return service
}

func decodeTorrentStatus(t *testing.T, recorder *httptest.ResponseRecorder) streaming.TorrentStatus {
	t.Helper()
	var status streaming.TorrentStatus
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &status))
	return status
}

func newTorrentTestHandler(t *testing.T, streams *streaming.TorrentService, search *streaming.TorrentSearchService) http.Handler {
	t.Helper()
	api, server, err := app.NewWatchlistRouterWithLAN(
		context.Background(), &config.Settings{}, nil, newTestItemRatingsCache(t))
	require.NoError(t, err)
	server.Torrents = streams
	server.TorrentSearch = search

	mux := http.NewServeMux()
	if streams != nil {
		streams.RegisterStreamRoutes(mux)
	}
	mux.Handle("/", api)
	return validateOpenAPIResponses(t, mux)
}

func TestTorrentRoutesAddListGetDrop(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	mux := newTorrentTestHandler(t, service, nil)

	hash := strings.Repeat("ab", 20)

	add := httptest.NewRecorder()
	addRequest := httptest.NewRequest(http.MethodPost, "/api/torrents",
		strings.NewReader(`{"source":"`+hash+`","title":"Test release"}`))
	addRequest.Header.Set("Content-Type", "application/json; charset=utf-8")
	mux.ServeHTTP(add, addRequest)
	require.Equal(t, http.StatusOK, add.Code, add.Body.String())
	added := decodeTorrentStatus(t, add)
	assert.Equal(t, hash, added.Hash)
	assert.Equal(t, "Test release", added.Title)
	assert.Empty(t, added.Files, "metadata is polled after the add returns")

	list := httptest.NewRecorder()
	mux.ServeHTTP(list, httptest.NewRequest(http.MethodGet, "/api/torrents", nil))
	require.Equal(t, http.StatusOK, list.Code)
	var listed struct {
		Torrents []streaming.TorrentStatus `json:"torrents"`
	}
	require.NoError(t, json.Unmarshal(list.Body.Bytes(), &listed))
	require.Len(t, listed.Torrents, 1)
	assert.Equal(t, hash, listed.Torrents[0].Hash)

	get := httptest.NewRecorder()
	mux.ServeHTTP(get, httptest.NewRequest(http.MethodGet, "/api/torrents/"+hash, nil))
	require.Equal(t, http.StatusOK, get.Code)
	assert.Equal(t, hash, decodeTorrentStatus(t, get).Hash)

	// Without metadata there is no file to stream yet.
	stream := httptest.NewRecorder()
	mux.ServeHTTP(stream, httptest.NewRequest(http.MethodGet,
		"/api/torrents/"+hash+"/stream/1/movie.mkv", nil))
	assert.Equal(t, http.StatusServiceUnavailable, stream.Code)

	drop := httptest.NewRecorder()
	mux.ServeHTTP(drop, httptest.NewRequest(http.MethodDelete, "/api/torrents/"+hash, nil))
	require.Equal(t, http.StatusNoContent, drop.Code)

	missing := httptest.NewRecorder()
	mux.ServeHTTP(missing, httptest.NewRequest(http.MethodGet, "/api/torrents/"+hash, nil))
	assert.Equal(t, http.StatusNotFound, missing.Code)
}

func TestTorrentRoutesRejectBadSource(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	mux := newTorrentTestHandler(t, service, nil)

	recorder := httptest.NewRecorder()
	request := httptest.NewRequest(http.MethodPost, "/api/torrents",
		strings.NewReader(`{"source":"not a torrent"}`))
	request.Header.Set("Content-Type", "application/json")
	mux.ServeHTTP(recorder, request)
	assert.Equal(t, http.StatusBadRequest, recorder.Code)
	assert.Contains(t, recorder.Body.String(), "not a magnet link")
}

func TestTorrentRoutesRequireAnAddBody(t *testing.T) {
	handler := newTorrentTestHandler(t, newTestTorrentService(t, 1<<20), nil)
	recorder := httptest.NewRecorder()
	request := httptest.NewRequest(http.MethodPost, "/api/torrents", nil)
	request.Header.Set("Content-Type", "application/json")
	handler.ServeHTTP(recorder, request)

	require.Equal(t, http.StatusBadRequest, recorder.Code)
	var response streaming.TorrentErrorResponse
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &response))
	assert.NotEmpty(t, response.Error)
}

func TestTorrentRoutesRejectUnsupportedContentTypes(t *testing.T) {
	handler := newTorrentTestHandler(t, newTestTorrentService(t, 1<<20), nil)
	for _, test := range []struct {
		name        string
		contentType string
	}{
		{name: "missing"},
		{name: "plain text", contentType: "text/plain"},
		{name: "binary", contentType: "application/octet-stream"},
		{name: "malformed", contentType: "not a media type"},
	} {
		t.Run(test.name, func(t *testing.T) {
			request := httptest.NewRequest(http.MethodPost, "/api/torrents",
				strings.NewReader(`{"source":"`+strings.Repeat("ab", 20)+`"}`))
			if test.contentType != "" {
				request.Header.Set("Content-Type", test.contentType)
			}
			recorder := httptest.NewRecorder()
			handler.ServeHTTP(recorder, request)

			require.Equal(t, http.StatusUnsupportedMediaType, recorder.Code)
			var response streaming.TorrentErrorResponse
			require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &response))
			assert.Contains(t, response.Error, "application/json")
			assert.Contains(t, response.Error, "multipart/form-data")
		})
	}
}

func TestTorrentRoutesAddMultipartUpload(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	handler := newTorrentTestHandler(t, service, nil)
	request := newTorrentUploadRequest(t, "/api/torrents",
		makeTorrentUploadDataWithContent(t, "multipart upload"), "Multipart title")
	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, request)
	require.Equal(t, http.StatusOK, recorder.Code, recorder.Body.String())
	added := decodeTorrentStatus(t, recorder)
	assert.Equal(t, "Multipart title", added.Title)

	request = newTorrentUploadRequest(t, "/api/torrents?title=Query+title", makeTorrentUploadDataWithContent(t, "query title"), "")
	recorder = httptest.NewRecorder()
	handler.ServeHTTP(recorder, request)
	require.Equal(t, http.StatusOK, recorder.Code, recorder.Body.String())
	assert.Equal(t, "Query title", decodeTorrentStatus(t, recorder).Title)
}

func TestTorrentRoutesRejectInvalidMultipartUpload(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	handler := newTorrentTestHandler(t, service, nil)

	for _, test := range []struct {
		name        string
		fileData    []byte
		includeFile bool
	}{
		{name: "missing file"},
		{name: "invalid torrent file", includeFile: true, fileData: []byte("not bencoded metainfo")},
		{name: "upload over limit", includeFile: true, fileData: bytes.Repeat([]byte("x"), streaming.TorrentUploadLimit+1)},
	} {
		t.Run(test.name, func(t *testing.T) {
			body := &bytes.Buffer{}
			form := multipart.NewWriter(body)
			if test.includeFile {
				file, err := form.CreateFormFile("file", "release.torrent")
				require.NoError(t, err)
				_, err = file.Write(test.fileData)
				require.NoError(t, err)
			}
			require.NoError(t, form.Close())

			request := httptest.NewRequest(http.MethodPost, "/api/torrents", body)
			request.Header.Set("Content-Type", form.FormDataContentType())
			recorder := httptest.NewRecorder()
			handler.ServeHTTP(recorder, request)

			assert.Equal(t, http.StatusBadRequest, recorder.Code, recorder.Body.String())
			var response streaming.TorrentErrorResponse
			require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &response))
			assert.NotEmpty(t, response.Error)
		})
	}
}

func makeTorrentUploadDataWithContent(t *testing.T, content string) []byte {
	t.Helper()
	filePath := filepath.Join(t.TempDir(), "movie.mkv")
	require.NoError(t, os.WriteFile(filePath, []byte(content), 0o644))
	info := &metainfo.Info{PieceLength: 32 << 10}
	require.NoError(t, info.BuildFromFilePath(filePath))
	infoBytes, err := bencode.Marshal(info)
	require.NoError(t, err)
	var data bytes.Buffer
	require.NoError(t, (&metainfo.MetaInfo{InfoBytes: infoBytes}).Write(&data))
	return data.Bytes()
}

func newTorrentUploadRequest(t *testing.T, target string, torrentFile []byte, title string) *http.Request {
	t.Helper()
	body := &bytes.Buffer{}
	form := multipart.NewWriter(body)
	file, err := form.CreateFormFile("file", "release.torrent")
	require.NoError(t, err)
	_, err = file.Write(torrentFile)
	require.NoError(t, err)
	if title != "" {
		require.NoError(t, form.WriteField("title", title))
	}
	require.NoError(t, form.Close())
	request := httptest.NewRequest(http.MethodPost, target, body)
	request.Header.Set("Content-Type", form.FormDataContentType())
	return request
}

func TestTorrentStreamStatusReportsActiveReader(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	stream, err := service.AddSource(strings.Repeat("ab", 20), "Reader release")
	require.NoError(t, err)
	require.Equal(t, 0, stream.Status().Readers)
	require.True(t, stream.BeginRead())
	t.Cleanup(stream.EndRead)
	status := stream.Status()
	assert.Equal(t, 1, status.Readers)
	assert.Zero(t, status.TorrentSize)
	assert.Zero(t, status.BytesCompleted)
}

func TestTorrentServiceMergesPublicTrackers(t *testing.T) {
	trackers := &streaming.TrackerList{Trackers: []string{"udp://public.example.test:1337/announce"}}
	service := streaming.NewTorrentService(streaming.TorrentServiceConfig{
		CacheBytes:      1 << 20,
		DisableDHT:      true,
		DisableTrackers: true,
		Trackers:        trackers,
		Logger:          discardLogger(),
	})
	t.Cleanup(service.Close)

	stream, err := service.AddSource(strings.Repeat("ab", 20), "Tracked release")
	require.NoError(t, err)
	announce := []string{}
	for _, tier := range stream.Handle.Metainfo().AnnounceList {
		announce = append(announce, tier...)
	}
	assert.Contains(t, announce, "udp://public.example.test:1337/announce")
}

func TestTorrentServiceAddsRemoteTorrentFile(t *testing.T) {
	dataDir := t.TempDir()
	filePath := filepath.Join(dataDir, "movie.mkv")
	require.NoError(t, os.WriteFile(filePath, make([]byte, 64<<10), 0o644))
	info := &metainfo.Info{PieceLength: 32 << 10}
	require.NoError(t, info.BuildFromFilePath(filePath))
	infoBytes, err := bencode.Marshal(info)
	require.NoError(t, err)
	metainfoFile := &metainfo.MetaInfo{InfoBytes: infoBytes}

	var torrentFile bytes.Buffer
	require.NoError(t, metainfoFile.Write(&torrentFile))

	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/movie.torrent" {
			http.NotFound(w, r)
			return
		}
		_, _ = w.Write(torrentFile.Bytes())
	}))
	defer server.Close()

	service := newTestTorrentService(t, 1<<20)
	stream, err := service.AddSource(server.URL+"/movie.torrent", "Remote release")
	require.NoError(t, err)
	assert.Equal(t, metainfoFile.HashInfoBytes().HexString(), stream.Hash)
	assert.Equal(t, "Remote release", stream.DisplayTitle())
}

func TestTorrentServiceRejectsFailedRemoteTorrent(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		http.Error(w, "gone", http.StatusNotFound)
	}))
	defer server.Close()

	service := newTestTorrentService(t, 1<<20)
	_, err := service.AddSource(server.URL+"/missing.torrent", "")
	require.Error(t, err)
	assert.Contains(t, err.Error(), "HTTP 404")
}

func TestParseInfoHashAcceptsHexAndBase32(t *testing.T) {
	hex := strings.Repeat("1f", 20)
	parsed, err := streaming.ParseInfoHash(hex)
	require.NoError(t, err)
	assert.Equal(t, hex, parsed.HexString())

	// Base32 of the same 20 bytes normalizes back to the same hex.
	raw := make([]byte, 20)
	for index := range raw {
		raw[index] = 0x1f
	}
	base32Text := base32.StdEncoding.WithPadding(base32.NoPadding).EncodeToString(raw)
	parsed, err = streaming.ParseInfoHash(base32Text)
	require.NoError(t, err)
	assert.Equal(t, hex, parsed.HexString())

	_, err = streaming.ParseInfoHash("movie.mkv")
	assert.Error(t, err)
}

func newSeederClient(t *testing.T, dataDir string) *torrent.Client {
	t.Helper()
	fileStorage := storage.NewFile(dataDir)
	cfg := torrent.NewDefaultClientConfig()
	cfg.DefaultStorage = fileStorage
	cfg.NoDHT = true
	cfg.NoDefaultPortForwarding = true
	cfg.ListenPort = 0
	cfg.Seed = true
	cfg.Slogger = discardLogger()
	client, err := torrent.NewClient(cfg)
	require.NoError(t, err)
	t.Cleanup(func() {
		client.Close()
		_ = fileStorage.Close()
	})
	return client
}

func seederAddr(t *testing.T, client *torrent.Client) string {
	t.Helper()
	for _, addr := range client.ListenAddrs() {
		if addr.Network() == "tcp" {
			return addr.String()
		}
	}
	require.Fail(t, "the seeder is not listening on TCP")
	return ""
}

func TestTorrentStreamServesFileAndRanges(t *testing.T) {
	dataDir := t.TempDir()
	data := make([]byte, 400<<10)
	for index := range data {
		data[index] = byte(index * 7)
	}
	const fileName = "movie.mkv"
	filePath := filepath.Join(dataDir, fileName)
	require.NoError(t, os.WriteFile(filePath, data, 0o644))

	info := &metainfo.Info{PieceLength: 32 << 10}
	require.NoError(t, info.BuildFromFilePath(filePath))
	infoBytes, err := bencode.Marshal(info)
	require.NoError(t, err)
	metainfoFile := &metainfo.MetaInfo{InfoBytes: infoBytes}
	hash := metainfoFile.HashInfoBytes()

	seeder := newSeederClient(t, dataDir)
	seeded, _, err := seeder.AddTorrentSpec(torrent.TorrentSpecFromMetaInfo(metainfoFile))
	require.NoError(t, err)
	require.Eventually(t, func() bool {
		return seeded.BytesCompleted() == seeded.Length()
	}, 20*time.Second, 20*time.Millisecond, "the seeder never verified its own data")
	peer := seederAddr(t, seeder)

	// Any file the streaming client wrote would land here; the memory cache
	// must never create one.
	tempDir := t.TempDir()
	t.Setenv("TMPDIR", tempDir)

	service := newTestTorrentService(t, 4<<20)
	stream, err := service.AddMetainfo(metainfoFile, "movie")
	require.NoError(t, err)
	require.Equal(t, hash.HexString(), stream.Hash)
	stream.Handle.AddPeers([]torrent.PeerInfo{{Addr: torrent.StringAddr(peer)}})

	mux := newTorrentTestHandler(t, service, nil)
	url := "/api/torrents/" + hash.HexString() + "/stream/1/" + fileName

	recorder := httptest.NewRecorder()
	mux.ServeHTTP(recorder, httptest.NewRequest(http.MethodGet, url, nil))
	require.Equal(t, http.StatusOK, recorder.Code)
	assert.Equal(t, "video/x-matroska", recorder.Header().Get("Content-Type"))
	assert.Equal(t, data, recorder.Body.Bytes())

	rangeRecorder := httptest.NewRecorder()
	rangeRequest := httptest.NewRequest(http.MethodGet, url, nil)
	rangeRequest.Header.Set("Range", "bytes=1000-1999")
	mux.ServeHTTP(rangeRecorder, rangeRequest)
	require.Equal(t, http.StatusPartialContent, rangeRecorder.Code)
	assert.Equal(t, data[1000:2000], rangeRecorder.Body.Bytes())

	// The stream is bounded: the whole file never has to fit in the cache.
	assert.LessOrEqual(t, service.Storage.UsedBytes(), int64(4<<20))
	// The served bytes live in the RAM cache, not in a download file.
	assert.Equal(t, int64(len(data)), service.Storage.UsedBytes())
	entries, err := os.ReadDir(tempDir)
	require.NoError(t, err)
	assert.Empty(t, entries, "streaming must not write media to disk")

	// An idle stream hands its pieces back but stays registered, so the open
	// file list keeps working for the next episode.
	stream.Mu.Lock()
	stream.LastUsed = time.Now().Add(-streaming.TorrentIdleTimeout - time.Second)
	stream.Mu.Unlock()
	service.ReapIdle()
	require.NotNil(t, service.Get(hash.HexString()))
	assert.Zero(t, service.Storage.UsedBytes(), "an idle stream must free its pieces")

	// Dropping the stream must give the piece cache back too, otherwise a
	// closed player leaves a full cache resident until the daemon exits.
	require.True(t, service.Drop(hash.HexString()))
	assert.Zero(t, service.Storage.UsedBytes(), "dropping the stream must free its pieces")
}

func TestTorrentStreamWaitsForMetadata(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	stream, err := service.AddSource(strings.Repeat("cd", 20), "x")
	require.NoError(t, err)
	_, _, err = stream.OpenFile(1)
	assert.ErrorIs(t, err, streaming.ErrTorrentMetadataPending)
}

func TestTorrentServicePurgesIdleStreamsThenDropsThem(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	hash := strings.Repeat("ef", 20)
	stream, err := service.AddSource(hash, "idle")
	require.NoError(t, err)

	now := time.Now()
	assert.False(t, stream.NeedsPurge(now))

	// Idle long enough: pieces are released, the torrent stays registered so
	// the still-open file list can play another episode.
	stream.Mu.Lock()
	stream.LastUsed = now.Add(-streaming.TorrentIdleTimeout - time.Second)
	stream.Mu.Unlock()
	assert.True(t, stream.NeedsPurge(time.Now()))
	service.ReapIdle()
	require.NotNil(t, service.Get(hash))
	stream.Mu.Lock()
	assert.True(t, stream.Purged)
	stream.Mu.Unlock()

	stream.BeginRead()
	assert.False(t, stream.NeedsPurge(time.Now()), "an active reader keeps the pieces")
	stream.EndRead()

	stream.Mu.Lock()
	stream.LastUsed = time.Now().Add(-streaming.TorrentRemoveTimeout - time.Second)
	stream.Mu.Unlock()
	service.ReapIdle()
	assert.Nil(t, service.Get(hash))
}

func TestTorrentServiceCapsIdleTorrentHandles(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	streams := make([]*streaming.TorrentStream, streaming.TorrentMaxRetainedIdle+2)
	for index := range streams {
		hash := fmt.Sprintf("%040x", index+1)
		stream, err := service.AddSource(hash, hash)
		require.NoError(t, err)
		stream.Mu.Lock()
		stream.LastUsed = time.Now().Add(-time.Duration(len(streams)-index) * time.Minute)
		stream.Mu.Unlock()
		streams[index] = stream
	}
	// An active reader is never one of the idle entries considered for eviction.
	require.True(t, streams[0].BeginRead())

	service.ReapIdle()

	assert.Same(t, streams[0], service.Get(streams[0].Hash))
	assert.Nil(t, service.Get(streams[1].Hash), "the least-recently-used idle handle is dropped")
	for _, stream := range streams[2:] {
		assert.Same(t, stream, service.Get(stream.Hash))
	}
	service.Mu.Lock()
	assert.Equal(t, streaming.TorrentMaxRetainedIdle+1, len(service.Streams))
	service.Mu.Unlock()
	streams[0].EndRead()
}

func TestTorrentServiceDefersClientAndTrackersUntilStream(t *testing.T) {
	service := streaming.NewTorrentService(streaming.TorrentServiceConfig{
		CacheBytes: 1 << 20,
		DisableDHT: true,
		Logger:     discardLogger(),
	})
	assert.Nil(t, service.Client)
	assert.Nil(t, service.Trackers)

	service.Close()
	assert.Nil(t, service.Client)
	assert.Nil(t, service.Trackers)
	assert.ErrorContains(t, service.EnsureClient(), "closed")
}

func TestTorrentServiceSerializesAddReapAndClose(t *testing.T) {
	service := newTestTorrentService(t, 1<<20)
	const hash = "abababababababababababababababababababab"
	firstAdded := make(chan struct{})
	start := make(chan struct{})
	errs := make(chan error, 1)
	var wait sync.WaitGroup
	wait.Add(3)
	go func() {
		defer wait.Done()
		<-start
		for i := range 50 {
			stream, err := service.AddSource(hash, "concurrent")
			if err != nil {
				if !errors.Is(err, streaming.ErrTorrentServiceClosed) {
					errs <- err
				}
				return
			}
			if i == 0 {
				close(firstAdded)
			}
			stream.Mu.Lock()
			stream.LastUsed = time.Now().Add(-streaming.TorrentRemoveTimeout - time.Second)
			stream.Mu.Unlock()
			service.ReapIdle()
		}
	}()
	go func() {
		defer wait.Done()
		<-start
		<-firstAdded
		for range 50 {
			service.ReapIdle()
		}
	}()
	go func() {
		defer wait.Done()
		<-start
		<-firstAdded
		service.Close()
	}()
	close(start)
	wait.Wait()
	close(errs)
	for err := range errs {
		require.NoError(t, err)
	}
	service.Close()
	_, err := service.AddSource(hash, "after close")
	require.ErrorIs(t, err, streaming.ErrTorrentServiceClosed)
}
