package watchlist

import (
	"bufio"
	"bytes"
	"context"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"runtime/pprof"
	"sync"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	relatedpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist/related"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	"github.com/stretchr/testify/require"
)

func TestDaemonGenerateSnapshot(t *testing.T) {
	for _, tc := range []struct {
		name       string
		isMaster   bool
		wantOffset uint64
	}{
		{"writes snapshot on master", true, 1},
		{"skips followers", false, 0},
	} {
		t.Run(tc.name, func(t *testing.T) {
			tmpDir := newTestStorage(t)
			store, ok := core.CurrentEventStore().(*storage.JSONLStore)
			require.True(t, ok)
			_, err := store.Append(context.Background(), core.Event{Type: core.EventIgnoredAdd, ItemID: "tt1234567"})
			require.NoError(t, err)

			p := app.NewDaemon(&config.Settings{})
			p.IsMaster.Store(tc.isMaster)
			core.ResetWatchlistBackgroundJobTracking()
			status, code, _ := p.RunMaintenance(context.Background(), app.MaintenanceActionSnapshot)
			if tc.isMaster {
				require.Equal(t, http.StatusAccepted, status)
			} else {
				require.Equal(t, http.StatusConflict, status)
				require.Equal(t, core.ApiErrorNotMaster, code)
			}
			core.WaitForWatchlistBackgroundJobs()
			core.ResetWatchlistBackgroundJobTracking()

			snapshot, err := storage.ReadSnapshot(tmpDir)
			require.NoError(t, err)
			require.Equal(t, tc.wantOffset, snapshot.CompactedOffsets["test-node"])
			if tc.isMaster {
				require.Contains(t, snapshot.Ignored, "tt1234567")
			} else {
				require.Empty(t, snapshot.Ignored)
			}
		})
	}
}

func TestWatchlistCorsMiddleware(t *testing.T) {
	handler := app.CorsMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte("ok"))
	}))

	optReq := newTestRequest(http.MethodOptions, "/api/items", nil)
	optRec := httptest.NewRecorder()
	handler.ServeHTTP(optRec, optReq)

	require.Equal(t, http.StatusOK, optRec.Code)
	require.Equal(t, "*", optRec.Header().Get("Access-Control-Allow-Origin"))
	require.Equal(t, "GET, POST, PUT, DELETE, OPTIONS, PATCH", optRec.Header().Get("Access-Control-Allow-Methods"))
	require.Equal(t, "*", optRec.Header().Get("Access-Control-Allow-Headers"))
	require.Empty(t, optRec.Body.String())

	getReq := newTestRequest(http.MethodGet, "/api/items", nil)
	getRec := httptest.NewRecorder()
	handler.ServeHTTP(getRec, getReq)

	require.Equal(t, http.StatusOK, getRec.Code)
	require.Equal(t, "*", getRec.Header().Get("Access-Control-Allow-Origin"))
	require.Equal(t, "ok", getRec.Body.String())
}

func TestDaemonFailsWhenPortIsInUse(t *testing.T) {
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	require.NoError(t, err)
	t.Cleanup(func() { _ = listener.Close() })
	daemon := app.NewDaemon(&config.Settings{})
	daemon.Addr = listener.Addr().String()
	require.ErrorContains(t, daemon.Run(context.Background()), "listen on")
}

func TestMaintenanceRejectsBrowserOrigin(t *testing.T) {
	handler := newValidatedWatchlistHandler(t, &config.Settings{})

	req := newTestRequest(http.MethodPost, "/api/maintenance/history", nil)
	req.Header.Set("Origin", "https://example.test")
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)
	require.Equal(t, http.StatusForbidden, rec.Code)
	require.Contains(t, rec.Body.String(), string(core.ApiErrorLocalIntent))

	// Without an Origin the same route reaches the daemon controls; this handler
	// has no daemon behind it.
	req = newTestRequest(http.MethodPost, "/api/maintenance/history", nil)
	rec = httptest.NewRecorder()
	handler.ServeHTTP(rec, req)
	require.Equal(t, http.StatusServiceUnavailable, rec.Code)
}

func TestRunMaintenanceMapsTheDaemonAnswer(t *testing.T) {
	for _, tc := range []struct {
		name     string
		status   int
		code     core.ApiErrorCode
		expected any
	}{
		{"accepted", http.StatusAccepted, "", watchlistapi.RunMaintenance202JSONResponse{}},
		{"busy", http.StatusConflict, core.ApiErrorActionRunning, watchlistapi.RunMaintenance409JSONResponse{}},
		{"not master", http.StatusConflict, core.ApiErrorNotMaster, watchlistapi.RunMaintenance409JSONResponse{}},
		{"shutting down", http.StatusServiceUnavailable, core.ApiErrorShuttingDown, watchlistapi.RunMaintenance503JSONResponse{}},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := app.NewWatchlistServer(context.Background(), &config.Settings{}, newTestItemRatingsCache(t))
			server.Maintenance = func(app.MaintenanceAction) (int, core.ApiErrorCode, string) {
				return tc.status, tc.code, "message"
			}
			response, err := server.RunMaintenance(context.Background(),
				watchlistapi.RunMaintenanceRequestObject{Action: string(app.MaintenanceActionCalendar)})
			require.NoError(t, err)
			require.IsType(t, tc.expected, response)
		})
	}
}

func TestDaemonLifecycle(t *testing.T) {
	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	baseDir := filepath.Join(configHome, "mymedia")
	require.NoError(t, storage.WriteSnapshot(baseDir, core.Snapshot{SchemaVersion: storage.SnapshotSchemaVersion, CompactedOffsets: map[string]uint64{}}))
	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	p := app.NewDaemon(cfg)
	// A concrete free port, so the test can wait for the server to accept before
	// it asks for shutdown instead of guessing how long startup takes.
	probe, err := net.Listen("tcp", "127.0.0.1:0")
	require.NoError(t, err)
	p.Addr = probe.Addr().String()
	require.NoError(t, probe.Close())

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		_ = p.Run(ctx)
		close(done)
	}()

	require.Eventually(t, func() bool {
		conn, err := net.DialTimeout("tcp", p.Addr, 100*time.Millisecond)
		if err != nil {
			return false
		}
		_ = conn.Close()
		return true
	}, 5*time.Second, 10*time.Millisecond, "the daemon must be serving before it is asked to stop")
	cancel()

	select {
	case <-done:
	case <-time.After(10 * time.Second):
		t.Fatal("Daemon.Run did not terminate cleanly on context cancellation")
	}
}

func TestWatchlistHealthReportsSkippedJournalEvents(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	require.NoError(t, os.MkdirAll(filepath.Join(root, storage.EventsDirName), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(root, storage.EventsDirName, "node-a"+storage.JournalFileExt), []byte("not-json\n"), 0o644))
	core.SetEventStore(store)
	t.Cleanup(func() { core.SetEventStore(nil) })

	handler := newValidatedWatchlistHandler(t, &config.Settings{})
	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, newTestRequest(http.MethodGet, "/api/health", nil))
	require.Equal(t, http.StatusOK, recorder.Code)
	require.Contains(t, recorder.Body.String(), `"skipped_events":1`)
}

func TestConfigureEventStoreAcceptsJournalDirectoryWithoutSnapshot(t *testing.T) {
	storage.SetStorageConfig(nil)
	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	root := filepath.Join(configHome, "mymedia")
	core.SetEventStore(nil)
	t.Cleanup(func() { core.SetEventStore(nil) })
	require.NoError(t, os.MkdirAll(filepath.Join(root, storage.EventsDirName), 0o755))
	require.NoError(t, storage.ConfigureEventStoreFromSnapshot(context.Background(), nil))
	require.NotNil(t, core.CurrentEventStore())
}

func TestConfigureUsesXDGLocalStateBeforeFirstDecoratedRevision(t *testing.T) {
	storage.SetStorageConfig(nil)
	core.SetEventStore(nil)
	configHome := t.TempDir()
	stateHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	t.Setenv("XDG_STATE_HOME", stateHome)
	root := filepath.Join(configHome, "mymedia")
	item := core.MediaItem{ID: "tt9200099", Type: core.MediaTypeBook, Title: "Local State", AddedAt: time.Now().UTC()}
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion: storage.SnapshotSchemaVersion, CompactedOffsets: map[string]uint64{}, Items: []core.MediaItem{item},
	}))
	legacy := []byte(`{"revision":1,"items":{"tt9200099":{"collection":"Legacy Shelf"}},"ignored_kindle_books":[]}`)
	require.NoError(t, os.WriteFile(filepath.Join(root, storage.LocalStateFilename), legacy, 0o600))
	xdgStatePath := filepath.Join(stateHome, "watchlistd", storage.LocalStateFilename)
	require.NoError(t, os.MkdirAll(filepath.Dir(xdgStatePath), 0o700))
	active := []byte(`{"revision":1,"items":{"tt9200099":{"collection":"Current Shelf"}},"ignored_kindle_books":[]}`)
	require.NoError(t, os.WriteFile(xdgStatePath, active, 0o600))
	t.Cleanup(func() { storage.SetStorageConfig(nil); core.SetEventStore(nil) })

	require.NoError(t, storage.ConfigureEventStoreFromSnapshot(context.Background(), nil))
	activePath := storage.LocalStatePath(root)
	require.Equal(t, xdgStatePath, activePath)
	activeState, err := os.ReadFile(activePath)
	require.NoError(t, err)
	require.Equal(t, active, activeState)

	baseRevision, err := core.CurrentEventStore().Revision(context.Background())
	require.NoError(t, err)
	response, err := (&app.WatchlistServer{}).GetRevision(context.Background(), watchlistapi.GetRevisionRequestObject{})
	require.NoError(t, err)
	decorated, ok := response.(watchlistapi.GetRevision200JSONResponse)
	require.True(t, ok)
	require.Equal(t, app.DecorateWatchlistRevision(root, baseRevision), decorated.Revision)
	require.NotEqual(t, baseRevision, decorated.Revision, "the first decorated revision includes XDG local state")

	handler := newValidatedWatchlistHandler(t, &config.Settings{})
	list := do(t, handler, http.MethodGet, "/api/items", nil)
	require.Equal(t, http.StatusOK, list.Code)
	require.Contains(t, list.Body.String(), `"collection":"Current Shelf"`)
	require.NotContains(t, list.Body.String(), `"collection":"Legacy Shelf"`)

	legacyAfter, err := os.ReadFile(filepath.Join(root, storage.LocalStateFilename))
	require.NoError(t, err)
	require.Equal(t, legacy, legacyAfter, "the tracked config-root copy is ignored")
}

func TestConfigureEventStoreRejectsMissingStoreDirectories(t *testing.T) {
	storage.SetStorageConfig(nil)
	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	root := filepath.Join(configHome, "mymedia")
	core.SetEventStore(nil)
	t.Cleanup(func() { core.SetEventStore(nil) })
	require.NoError(t, os.MkdirAll(root, 0o755))
	require.ErrorContains(t, storage.ConfigureEventStoreFromSnapshot(context.Background(), nil), "neither events/ nor "+core.SnapshotFilename)
}

func startDaemonForTest(t *testing.T, wrap func(http.Handler) http.Handler) (string, *http.Client, context.CancelFunc, <-chan struct{}) {
	t.Helper()

	// Run resolves the store from the environment, which a storage config left
	// behind by another test would override: that config can point at a temp
	// directory this test does not own, and startup then fails before the API
	// listens.
	storage.SetStorageConfig(nil)

	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	baseDir := filepath.Join(configHome, "mymedia")
	require.NoError(t, storage.WriteSnapshot(baseDir, core.Snapshot{SchemaVersion: storage.SnapshotSchemaVersion, CompactedOffsets: map[string]uint64{}}))

	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = t.TempDir()

	listener, err := net.Listen("tcp", "127.0.0.1:0")
	require.NoError(t, err)
	addr := listener.Addr().String()

	p := app.NewDaemon(cfg)
	p.Addr = addr
	p.TestWrapHandler = func(handler http.Handler) http.Handler {
		if wrap != nil {
			handler = wrap(handler)
		}
		return validateOpenAPIResponses(t, handler)
	}

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		_ = p.Serve(ctx, listener)
		close(done)
	}()
	t.Cleanup(func() {
		cancel()
		select {
		case <-done:
		case <-time.After(app.WatchlistShutdownTimeout + 2*time.Second):
		}
		core.ResetWatchlistBackgroundJobTracking()
	})

	client := &http.Client{
		Timeout:   2 * time.Second,
		Transport: &http.Transport{Proxy: nil},
	}
	t.Cleanup(client.CloseIdleConnections)
	require.Eventually(t, func() bool {
		resp, err := client.Get("http://" + addr + "/api/ping")
		if err != nil {
			return false
		}
		defer func() { _ = resp.Body.Close() }()
		return resp.StatusCode == http.StatusOK
	}, 2*time.Second, 10*time.Millisecond)

	return addr, client, cancel, done
}

func TestDaemonRunWaitsForInFlightRequests(t *testing.T) {
	requestStarted := make(chan struct{}, 1)
	releaseRequest := make(chan struct{})
	var releaseOnce sync.Once
	release := func() {
		releaseOnce.Do(func() { close(releaseRequest) })
	}
	t.Cleanup(release)

	addr, client, cancel, done := startDaemonForTest(t, func(next http.Handler) http.Handler {
		return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			if r.URL.Path == "/test/slow" {
				requestStarted <- struct{}{}
				<-releaseRequest
			}
			next.ServeHTTP(w, r)
		})
	})

	requestDone := make(chan error, 1)
	go func() {
		resp, err := client.Get("http://" + addr + "/test/slow")
		if err == nil {
			_ = resp.Body.Close()
		}
		requestDone <- err
	}()

	select {
	case <-requestStarted:
	case <-time.After(2 * time.Second):
		t.Fatal("slow request did not reach the handler")
	}

	cancel()
	select {
	case <-done:
		t.Fatal("Run returned before the in-flight request completed")
	case <-time.After(150 * time.Millisecond):
	}

	release()
	select {
	case err := <-requestDone:
		require.NoError(t, err)
	case <-time.After(2 * time.Second):
		t.Fatal("in-flight request did not complete")
	}
	// Run may spend the rest of its documented grace period draining workers
	// and background jobs, so this bound is that deadline rather than a
	// stopwatch: a 2s bound failed whenever a scheduled pass was draining.
	select {
	case <-done:
	case <-time.After(app.WatchlistShutdownTimeout + time.Second):
		t.Fatal("Run did not return after the in-flight request completed")
	}
}

func TestDaemonRunWaitsForBackgroundJobs(t *testing.T) {
	_, _, cancel, done := startDaemonForTest(t, nil)

	jobStarted := make(chan struct{})
	releaseJob := make(chan struct{})
	var releaseOnce sync.Once
	release := func() {
		releaseOnce.Do(func() { close(releaseJob) })
	}
	t.Cleanup(func() {
		release()
		core.WaitForWatchlistBackgroundJobs()
		core.ResetWatchlistBackgroundJobTracking()
	})

	require.True(t, core.StartWatchlistBackgroundJob())
	go func() {
		defer core.FinishWatchlistBackgroundJob()
		close(jobStarted)
		<-releaseJob
	}()
	<-jobStarted

	cancel()
	select {
	case <-done:
		t.Fatal("Run returned before background jobs completed")
	case <-time.After(150 * time.Millisecond):
	}

	release()
	// The daemon waits at most its grace period for workers and in-flight
	// requests; a tighter bound fails on a busy machine without an actual hang.
	select {
	case <-done:
	case <-time.After(app.WatchlistShutdownTimeout + time.Second):
		t.Fatal("Run did not return after background jobs completed")
	}
}

func TestDaemonRunClosesEventStreamsOnShutdown(t *testing.T) {
	addr, client, cancel, done := startDaemonForTest(t, nil)

	resp, err := client.Get("http://" + addr + "/api/events")
	require.NoError(t, err)
	defer func() { _ = resp.Body.Close() }()
	require.Equal(t, http.StatusOK, resp.StatusCode)

	reader := bufio.NewReader(resp.Body)
	_, err = reader.ReadString('\n')
	require.NoError(t, err)

	cancel()
	select {
	case <-done:
	case <-time.After(app.WatchlistShutdownTimeout + time.Second):
		t.Fatal("Run did not finish shutdown with an active SSE connection")
	}
	// The daemon waits at most its grace period for workers and in-flight
	// requests, so the bound above is that deadline rather than a stopwatch. A
	// shutdown that does use the whole period ends with a force-close, which
	// aborts the stream instead of ending it cleanly: either way the open stream
	// must not outlive the daemon.
	readDone := make(chan struct{}, 1)
	go func() {
		// A force-close aborts the read; only the end of the read matters here.
		_, _ = io.ReadAll(reader)
		readDone <- struct{}{}
	}()
	select {
	case <-readDone:
	case <-time.After(time.Second):
		t.Fatal("the event stream stayed open after shutdown")
	}
	profile := pprof.Lookup("goroutineleak")
	require.NotNil(t, profile, "Go's runtime goroutine leak profile must be available")
	var leaks bytes.Buffer
	require.NoError(t, profile.WriteTo(&leaks, 1))
	require.Regexp(t, `goroutineleak profile: total 0`, leaks.String(), "daemon shutdown must leave no permanently blocked goroutines")
}

func TestWaitForWatchlistBackgroundJobsUntilHonorsDeadline(t *testing.T) {
	core.ResetWatchlistBackgroundJobTracking()
	require.True(t, core.StartWatchlistBackgroundJob())
	defer func() {
		core.FinishWatchlistBackgroundJob()
		core.WaitForWatchlistBackgroundJobs()
		core.ResetWatchlistBackgroundJobTracking()
	}()

	started := time.Now()
	require.False(t, core.WaitForWatchlistBackgroundJobsUntil(started.Add(50*time.Millisecond)))
	require.GreaterOrEqual(t, time.Since(started), 40*time.Millisecond)
}

func TestDaemonExposesLANControlRoutes(t *testing.T) {
	addr, client, _, _ := startDaemonForTest(t, nil)

	for _, path := range []string{"/api/lan/status", "/api/lan/peers"} {
		resp, err := client.Get("http://" + addr + path)
		require.NoError(t, err)
		body, readErr := io.ReadAll(resp.Body)
		_ = resp.Body.Close()
		require.NoError(t, readErr)
		require.Equalf(t, http.StatusOK, resp.StatusCode, "%s: %s", path, body)
	}

	// Toggling is exercised on a connection-less service in lanserve_test.go so
	// the real LAN never receives start/stop broadcasts from the test suite.
	resp, err := client.Get("http://" + addr + "/api/lan/status")
	require.NoError(t, err)
	body, err := io.ReadAll(resp.Body)
	_ = resp.Body.Close()
	require.NoError(t, err)
	require.Contains(t, string(body), `"serving":false`)
}

// One scheduled pass must report every job it owns, and a job that keeps
// failing must raise the persistent warning only once it has repeated: that health
// state drives /api/health.
func TestRunPeriodicProviderChecksReportsJobHealth(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	disableCalendarGistForTest(t)

	previousDelay := catalogue.CandidateDelay
	catalogue.CandidateDelay = 0
	t.Cleanup(func() { catalogue.CandidateDelay = previousDelay })

	storage.SaveItem(core.MediaItem{
		ID:       "tt3000100",
		Type:     core.MediaTypeTV,
		Title:    "Health Probe",
		TvmazeID: ptr(uint64(990)),
		Status:   ptr(string(core.MediaStatusRunning)),
		AddedAt:  time.Now().UTC(),
	})

	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	plugin := app.NewDaemon(cfg)
	plugin.SetMasterState(true, core.DaemonStatusMaster)

	// A server error is not a transient provider failure, so the pass counts it.
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusInternalServerError, `{}`)
	})

	ctx := context.Background()
	plugin.RunPeriodicProviderChecks(ctx)
	statuses := healthByName(plugin.Health.Snapshot())
	require.Len(t, statuses, len(core.BackgroundJobs), "every job must be reported, even before it fails")
	require.Equal(t, core.BackgroundStatusRetrying, statuses[core.JobTVMaze].Status)
	require.Equal(t, core.BackgroundStatusOK, statuses[core.JobCalendar].Status)

	plugin.RunPeriodicProviderChecks(ctx)
	statuses = healthByName(plugin.Health.Snapshot())
	require.Equal(t, core.BackgroundStatusFailing, statuses[core.JobTVMaze].Status)
	require.GreaterOrEqual(t, statuses[core.JobTVMaze].ConsecutiveFailures,
		core.PersistentBackgroundFailureThreshold)
	require.True(t, plugin.Health.Warning())

	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"id":990,"status":"Running","_embedded":{"seasons":[]}}`)
	})
	plugin.RunPeriodicProviderChecks(ctx)
	statuses = healthByName(plugin.Health.Snapshot())
	require.Equal(t, core.BackgroundStatusOK, statuses[core.JobTVMaze].Status)
	require.False(t, plugin.Health.Warning())
}

// A follower still records the calendar result but must not spend provider
// requests; the master's pass is the only one that touches TVMaze or AniList.
func TestRunPeriodicProviderChecksSkipsProvidersOnFollower(t *testing.T) {
	useTestStorage(t, t.TempDir())
	disableCalendarGistForTest(t)

	storage.SaveItem(core.MediaItem{
		ID: "tt3000101", Type: core.MediaTypeTV, Title: "Follower Probe",
		TvmazeID: ptr(uint64(991)), Status: ptr(string(core.MediaStatusRunning)), AddedAt: time.Now().UTC(),
	})

	requests := 0
	stubHTTPClient(t, func(*http.Request) *http.Response {
		requests++
		return jsonResponse(http.StatusOK, `{}`)
	})

	plugin := app.NewDaemon(&config.Settings{})
	plugin.SetMasterState(false, core.FollowerDaemonStatus("elsewhere"))
	plugin.RunPeriodicProviderChecks(context.Background())

	require.Zero(t, requests, "a follower must not call the providers")
	statuses := healthByName(plugin.Health.Snapshot())
	require.Equal(t, core.BackgroundStatusOK, statuses[core.JobTVMaze].Status)
	require.False(t, plugin.Health.Warning())
}

func TestRunPeriodicProviderChecksRefreshesRelatedTitlesOnFollower(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	disableCalendarGistForTest(t)

	previousSpacing := relatedpkg.RelatedTitlesRequestSpacing
	relatedpkg.RelatedTitlesRequestSpacing = 0
	t.Cleanup(func() { relatedpkg.RelatedTitlesRequestSpacing = previousSpacing })

	storage.SaveItem(core.MediaItem{
		ID: "tt3000102", Type: core.MediaTypeTV, Title: "Follower Related",
		AddedAt: time.Now().UTC(),
	})

	requests := 0
	stubHTTPClient(t, func(*http.Request) *http.Response {
		requests++
		return jsonResponse(http.StatusOK, `{"query":{"search":[]}}`)
	})

	client := catalogue.NewWikidataClient(nil)
	client.ApiURL = "https://wikidata.test/api.php"
	client.SparqlURLs = []string{"https://qlever.test/sparql"}
	client.BaseDelay = 0
	plugin := app.NewDaemon(&config.Settings{})
	plugin.Related = client
	plugin.SetMasterState(false, core.FollowerDaemonStatus("elsewhere"))
	plugin.RunPeriodicProviderChecks(context.Background())

	require.NotZero(t, requests, "a follower must refresh its own related sidecars")
	record, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt3000102")
	require.True(t, ok)
	require.Empty(t, record.Related)
	require.WithinDuration(t, time.Now(), record.FetchedAt, time.Minute)
}

func healthByName(statuses []core.BackgroundHealthStatus) map[core.BackgroundJob]core.BackgroundHealthStatus {
	byName := make(map[core.BackgroundJob]core.BackgroundHealthStatus, len(statuses))
	for _, status := range statuses {
		byName[status.Name] = status
	}
	return byName
}

// runMasterElection publishes this host's lease and adopts the election result:
// a node whose claim period has elapsed must become master, which is what
// unlocks its periodic provider passes.
func TestRunMasterElectionPublishesLeaseAndBecomesMaster(t *testing.T) {
	root := t.TempDir()
	remote := filepath.Join(root, "remote.git")
	seed := filepath.Join(root, "seed")
	repoPath := filepath.Join(root, "repo")

	runTestGit(t, "", "init", "--bare", "--initial-branch=main", remote)
	runTestGit(t, "", "clone", remote, seed)
	runTestGit(t, seed, "config", "user.name", "Election Test")
	runTestGit(t, seed, "config", "user.email", "election-test@example.invalid")
	require.NoError(t, os.WriteFile(filepath.Join(seed, "README.md"), []byte("election\n"), 0o644))
	runTestGit(t, seed, "add", "README.md")
	runTestGit(t, seed, "commit", "-m", "initialize election repository")
	runTestGit(t, seed, "push", "--set-upstream", "origin", "main")

	hostname, err := os.Hostname()
	require.NoError(t, err)
	require.True(t, core.ValidNodeID(hostname), "the elected node id must be a valid journal name")

	// A lease from a previous run: the cold-start claim period is already over.
	now := time.Now().UTC()
	require.NoError(t, os.MkdirAll(filepath.Join(seed, core.LeasesDirName), 0o755))
	writeLeaseForTest(t, filepath.Join(seed, core.LeasesDirName), core.Lease{
		Hostname:       hostname,
		Priority:       100,
		CandidateSince: now.Add(-2 * core.LeaseClaimPeriod),
		Heartbeat:      now,
		ExpiresAt:      now.Add(core.LeaseDuration),
	})
	runTestGit(t, seed, "add", core.LeasesDirName)
	runTestGit(t, seed, "commit", "-m", "seed lease")
	runTestGit(t, seed, "push")

	runTestGit(t, "", "clone", remote, repoPath)
	runTestGit(t, repoPath, "config", "user.name", "Election Test")
	runTestGit(t, repoPath, "config", "user.email", "election-test@example.invalid")

	// The election takes a per-user process lock, so keep it inside the test.
	t.Setenv("XDG_STATE_HOME", t.TempDir())
	useTestStorage(t, t.TempDir())

	cfg := &config.Settings{}
	cfg.Watchlist.LeaseRepoPath = repoPath
	plugin := app.NewDaemon(cfg)

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		plugin.RunMasterElection(ctx)
		close(done)
	}()
	t.Cleanup(func() {
		cancel()
		<-done
	})

	require.Eventually(t, func() bool { return plugin.IsMaster.Load() }, 30*time.Second, 20*time.Millisecond)
	require.True(t, core.IsMasterNode())
	plugin.Mu.Lock()
	status := plugin.Status
	plugin.Mu.Unlock()
	require.Equal(t, string(core.DaemonStatusMaster), string(status))

	// The heartbeat reached the shared repository, not just the local clone.
	require.Contains(t, runCalendarGit(t, repoPath, "log", "-1", "--pretty=%s"),
		"Renew watchlist lease")
	remoteLog := runCalendarGit(t, remote, "log", "--pretty=%s", "main")
	require.Contains(t, remoteLog, "Renew watchlist lease")
}

// A git sync rewrites the journals under the daemon's feet;
// RefreshEventStoreFromDisk is how the daemon sees that without a restart.
func TestRefreshEventStoreFromDiskReloadsAndBroadcasts(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)

	require.Nil(t, storage.GetItem("tt4000001"))

	peer, err := storage.NewJSONLStore(baseDir, "peer-node")
	require.NoError(t, err)
	payload, err := storage.ItemUpsertEventPayload(nil, core.MediaItem{
		ID: "tt4000001", Type: core.MediaTypeTV, Title: "Synced From Peer", AddedAt: time.Now().UTC(),
	})
	require.NoError(t, err)
	_, err = peer.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: "tt4000001", Payload: payload,
	})
	require.NoError(t, err)
	require.Nil(t, storage.GetItem("tt4000001"), "the cached state must not see a journal written behind it")

	revisions := core.GlobalHub.Subscribe()
	t.Cleanup(func() { core.GlobalHub.Unsubscribe(revisions) })

	storage.RefreshEventStoreFromDisk()

	require.NotNil(t, storage.GetItem("tt4000001"), "the refresh must replay the new journal")
	select {
	case <-revisions:
	case <-time.After(2 * time.Second):
		t.Fatal("a refresh must broadcast the new revision to subscribers")
	}
}
