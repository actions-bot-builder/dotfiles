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
			store, ok := currentEventStore().(*JSONLStore)
			require.True(t, ok)
			_, err := store.Append(context.Background(), Event{Type: EventIgnoredAdd, ItemID: "tt1234567"})
			require.NoError(t, err)

			p := NewDaemon(&config.Settings{})
			p.isMaster.Store(tc.isMaster)
			resetWatchlistBackgroundJobTracking()
			status, code, _ := p.runMaintenance(context.Background(), maintenanceActionSnapshot)
			if tc.isMaster {
				require.Equal(t, http.StatusAccepted, status)
			} else {
				require.Equal(t, http.StatusConflict, status)
				require.Equal(t, apiErrorNotMaster, code)
			}
			waitForWatchlistBackgroundJobs()
			resetWatchlistBackgroundJobTracking()

			snapshot, err := readSnapshot(tmpDir)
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
	handler := corsMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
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
	daemon := NewDaemon(&config.Settings{})
	daemon.addr = listener.Addr().String()
	require.ErrorContains(t, daemon.Run(context.Background()), "listen on")
}

func TestMaintenanceRejectsBrowserOrigin(t *testing.T) {
	handler := newValidatedWatchlistHandler(t, &config.Settings{})

	req := newTestRequest(http.MethodPost, "/api/maintenance/history", nil)
	req.Header.Set("Origin", "https://example.test")
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)
	require.Equal(t, http.StatusForbidden, rec.Code)
	require.Contains(t, rec.Body.String(), string(apiErrorLocalIntent))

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
		code     apiErrorCode
		expected any
	}{
		{"accepted", http.StatusAccepted, "", watchlistapi.RunMaintenance202JSONResponse{}},
		{"busy", http.StatusConflict, apiErrorActionRunning, watchlistapi.RunMaintenance409JSONResponse{}},
		{"not master", http.StatusConflict, apiErrorNotMaster, watchlistapi.RunMaintenance409JSONResponse{}},
		{"shutting down", http.StatusServiceUnavailable, apiErrorShuttingDown, watchlistapi.RunMaintenance503JSONResponse{}},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := newWatchlistServer(context.Background(), &config.Settings{}, newTestItemRatingsCache(t))
			server.maintenance = func(maintenanceAction) (int, apiErrorCode, string) {
				return tc.status, tc.code, "message"
			}
			response, err := server.RunMaintenance(context.Background(),
				watchlistapi.RunMaintenanceRequestObject{Action: string(maintenanceActionCalendar)})
			require.NoError(t, err)
			require.IsType(t, tc.expected, response)
		})
	}
}

func TestDaemonLifecycle(t *testing.T) {
	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	baseDir := filepath.Join(configHome, "mymedia")
	require.NoError(t, writeSnapshot(baseDir, Snapshot{SchemaVersion: SnapshotSchemaVersion, CompactedOffsets: map[string]uint64{}}))
	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	p := NewDaemon(cfg)
	// A concrete free port, so the test can wait for the server to accept before
	// it asks for shutdown instead of guessing how long startup takes.
	probe, err := net.Listen("tcp", "127.0.0.1:0")
	require.NoError(t, err)
	p.addr = probe.Addr().String()
	require.NoError(t, probe.Close())

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		_ = p.Run(ctx)
		close(done)
	}()

	require.Eventually(t, func() bool {
		conn, err := net.DialTimeout("tcp", p.addr, 100*time.Millisecond)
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
	store, err := NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	require.NoError(t, os.MkdirAll(filepath.Join(root, eventsDirName), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(root, eventsDirName, "node-a"+journalFileExt), []byte("not-json\n"), 0o644))
	SetEventStore(store)
	t.Cleanup(func() { SetEventStore(nil) })

	handler := newValidatedWatchlistHandler(t, &config.Settings{})
	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, newTestRequest(http.MethodGet, "/api/health", nil))
	require.Equal(t, http.StatusOK, recorder.Code)
	require.Contains(t, recorder.Body.String(), `"skipped_events":1`)
}

func TestConfigureEventStoreAcceptsJournalDirectoryWithoutSnapshot(t *testing.T) {
	SetStorageConfig(nil)
	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	root := filepath.Join(configHome, "mymedia")
	SetEventStore(nil)
	t.Cleanup(func() { SetEventStore(nil) })
	require.NoError(t, os.MkdirAll(filepath.Join(root, eventsDirName), 0o755))
	require.NoError(t, configureEventStoreFromSnapshot(context.Background(), nil))
	require.NotNil(t, currentEventStore())
}

func TestConfigureUsesXDGLocalStateBeforeFirstDecoratedRevision(t *testing.T) {
	SetStorageConfig(nil)
	SetEventStore(nil)
	configHome := t.TempDir()
	stateHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	t.Setenv("XDG_STATE_HOME", stateHome)
	root := filepath.Join(configHome, "mymedia")
	item := MediaItem{ID: "tt9200099", Type: MediaTypeBook, Title: "Local State", AddedAt: time.Now().UTC()}
	require.NoError(t, writeSnapshot(root, Snapshot{
		SchemaVersion: SnapshotSchemaVersion, CompactedOffsets: map[string]uint64{}, Items: []MediaItem{item},
	}))
	legacy := []byte(`{"revision":1,"items":{"tt9200099":{"collection":"Legacy Shelf"}},"ignored_kindle_books":[]}`)
	require.NoError(t, os.WriteFile(filepath.Join(root, localStateFilename), legacy, 0o600))
	xdgStatePath := filepath.Join(stateHome, "watchlistd", localStateFilename)
	require.NoError(t, os.MkdirAll(filepath.Dir(xdgStatePath), 0o700))
	active := []byte(`{"revision":1,"items":{"tt9200099":{"collection":"Current Shelf"}},"ignored_kindle_books":[]}`)
	require.NoError(t, os.WriteFile(xdgStatePath, active, 0o600))
	t.Cleanup(func() { SetStorageConfig(nil); SetEventStore(nil) })

	require.NoError(t, configureEventStoreFromSnapshot(context.Background(), nil))
	activePath := localStatePath(root)
	require.Equal(t, xdgStatePath, activePath)
	activeState, err := os.ReadFile(activePath)
	require.NoError(t, err)
	require.Equal(t, active, activeState)

	baseRevision, err := currentEventStore().Revision(context.Background())
	require.NoError(t, err)
	response, err := (&watchlistServer{}).GetRevision(context.Background(), watchlistapi.GetRevisionRequestObject{})
	require.NoError(t, err)
	decorated, ok := response.(watchlistapi.GetRevision200JSONResponse)
	require.True(t, ok)
	require.Equal(t, decorateWatchlistRevision(root, baseRevision), decorated.Revision)
	require.NotEqual(t, baseRevision, decorated.Revision, "the first decorated revision includes XDG local state")

	handler := newValidatedWatchlistHandler(t, &config.Settings{})
	list := do(t, handler, http.MethodGet, "/api/items", nil)
	require.Equal(t, http.StatusOK, list.Code)
	require.Contains(t, list.Body.String(), `"collection":"Current Shelf"`)
	require.NotContains(t, list.Body.String(), `"collection":"Legacy Shelf"`)

	legacyAfter, err := os.ReadFile(filepath.Join(root, localStateFilename))
	require.NoError(t, err)
	require.Equal(t, legacy, legacyAfter, "the tracked config-root copy is ignored")
}

func TestConfigureEventStoreRejectsMissingStoreDirectories(t *testing.T) {
	SetStorageConfig(nil)
	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	root := filepath.Join(configHome, "mymedia")
	SetEventStore(nil)
	t.Cleanup(func() { SetEventStore(nil) })
	require.NoError(t, os.MkdirAll(root, 0o755))
	require.ErrorContains(t, configureEventStoreFromSnapshot(context.Background(), nil), "neither events/ nor "+snapshotFilename)
}

func startDaemonForTest(t *testing.T, wrap func(http.Handler) http.Handler) (string, *http.Client, context.CancelFunc, <-chan struct{}) {
	t.Helper()

	// Run resolves the store from the environment, which a storage config left
	// behind by another test would override: that config can point at a temp
	// directory this test does not own, and startup then fails before the API
	// listens.
	SetStorageConfig(nil)

	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	baseDir := filepath.Join(configHome, "mymedia")
	require.NoError(t, writeSnapshot(baseDir, Snapshot{SchemaVersion: SnapshotSchemaVersion, CompactedOffsets: map[string]uint64{}}))

	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = t.TempDir()

	listener, err := net.Listen("tcp", "127.0.0.1:0")
	require.NoError(t, err)
	addr := listener.Addr().String()

	p := NewDaemon(cfg)
	p.addr = addr
	p.testWrapHandler = func(handler http.Handler) http.Handler {
		if wrap != nil {
			handler = wrap(handler)
		}
		return validateOpenAPIResponses(t, handler)
	}

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		_ = p.serve(ctx, listener)
		close(done)
	}()
	t.Cleanup(func() {
		cancel()
		select {
		case <-done:
		case <-time.After(watchlistShutdownTimeout + 2*time.Second):
		}
		resetWatchlistBackgroundJobTracking()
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
	case <-time.After(watchlistShutdownTimeout + time.Second):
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
		waitForWatchlistBackgroundJobs()
		resetWatchlistBackgroundJobTracking()
	})

	require.True(t, startWatchlistBackgroundJob())
	go func() {
		defer finishWatchlistBackgroundJob()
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
	case <-time.After(watchlistShutdownTimeout + time.Second):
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
	case <-time.After(watchlistShutdownTimeout + time.Second):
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
	resetWatchlistBackgroundJobTracking()
	require.True(t, startWatchlistBackgroundJob())
	defer func() {
		finishWatchlistBackgroundJob()
		waitForWatchlistBackgroundJobs()
		resetWatchlistBackgroundJobTracking()
	}()

	started := time.Now()
	require.False(t, waitForWatchlistBackgroundJobsUntil(started.Add(50*time.Millisecond)))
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

	previousDelay := candidateDelay
	candidateDelay = 0
	t.Cleanup(func() { candidateDelay = previousDelay })

	SaveItem(MediaItem{
		ID:       "tt3000100",
		Type:     MediaTypeTV,
		Title:    "Health Probe",
		TvmazeID: ptr(uint64(990)),
		Status:   ptr(string(mediaStatusRunning)),
		AddedAt:  time.Now().UTC(),
	})

	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	plugin := NewDaemon(cfg)
	plugin.setMasterState(true, daemonStatusMaster)

	// A server error is not a transient provider failure, so the pass counts it.
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusInternalServerError, `{}`)
	})

	ctx := context.Background()
	plugin.runPeriodicProviderChecks(ctx)
	statuses := healthByName(plugin.health.snapshot())
	require.Len(t, statuses, len(backgroundJobs), "every job must be reported, even before it fails")
	require.Equal(t, backgroundStatusRetrying, statuses[jobTVMaze].Status)
	require.Equal(t, backgroundStatusOK, statuses[jobCalendar].Status)

	plugin.runPeriodicProviderChecks(ctx)
	statuses = healthByName(plugin.health.snapshot())
	require.Equal(t, backgroundStatusFailing, statuses[jobTVMaze].Status)
	require.GreaterOrEqual(t, statuses[jobTVMaze].ConsecutiveFailures,
		persistentBackgroundFailureThreshold)
	require.True(t, plugin.health.warning())

	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"id":990,"status":"Running","_embedded":{"seasons":[]}}`)
	})
	plugin.runPeriodicProviderChecks(ctx)
	statuses = healthByName(plugin.health.snapshot())
	require.Equal(t, backgroundStatusOK, statuses[jobTVMaze].Status)
	require.False(t, plugin.health.warning())
}

// A follower still records the calendar result but must not spend provider
// requests; the master's pass is the only one that touches TVMaze or AniList.
func TestRunPeriodicProviderChecksSkipsProvidersOnFollower(t *testing.T) {
	useTestStorage(t, t.TempDir())
	disableCalendarGistForTest(t)

	SaveItem(MediaItem{
		ID: "tt3000101", Type: MediaTypeTV, Title: "Follower Probe",
		TvmazeID: ptr(uint64(991)), Status: ptr(string(mediaStatusRunning)), AddedAt: time.Now().UTC(),
	})

	requests := 0
	stubHTTPClient(t, func(*http.Request) *http.Response {
		requests++
		return jsonResponse(http.StatusOK, `{}`)
	})

	plugin := NewDaemon(&config.Settings{})
	plugin.setMasterState(false, followerDaemonStatus("elsewhere"))
	plugin.runPeriodicProviderChecks(context.Background())

	require.Zero(t, requests, "a follower must not call the providers")
	statuses := healthByName(plugin.health.snapshot())
	require.Equal(t, backgroundStatusOK, statuses[jobTVMaze].Status)
	require.False(t, plugin.health.warning())
}

func TestRunPeriodicProviderChecksRefreshesRelatedTitlesOnFollower(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	disableCalendarGistForTest(t)

	previousSpacing := relatedTitlesRequestSpacing
	relatedTitlesRequestSpacing = 0
	t.Cleanup(func() { relatedTitlesRequestSpacing = previousSpacing })

	SaveItem(MediaItem{
		ID: "tt3000102", Type: MediaTypeTV, Title: "Follower Related",
		AddedAt: time.Now().UTC(),
	})

	requests := 0
	stubHTTPClient(t, func(*http.Request) *http.Response {
		requests++
		return jsonResponse(http.StatusOK, `{"query":{"search":[]}}`)
	})

	client := newWikidataClient(nil)
	client.apiURL = "https://wikidata.test/api.php"
	client.sparqlURLs = []string{"https://qlever.test/sparql"}
	client.baseDelay = 0
	plugin := NewDaemon(&config.Settings{})
	plugin.related = client
	plugin.setMasterState(false, followerDaemonStatus("elsewhere"))
	plugin.runPeriodicProviderChecks(context.Background())

	require.NotZero(t, requests, "a follower must refresh its own related sidecars")
	record, ok := loadRelatedTitles(baseDir, "tt3000102")
	require.True(t, ok)
	require.Empty(t, record.Related)
	require.WithinDuration(t, time.Now(), record.FetchedAt, time.Minute)
}

func healthByName(statuses []backgroundHealthStatus) map[backgroundJob]backgroundHealthStatus {
	byName := make(map[backgroundJob]backgroundHealthStatus, len(statuses))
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
	require.True(t, validNodeID(hostname), "the elected node id must be a valid journal name")

	// A lease from a previous run: the cold-start claim period is already over.
	now := time.Now().UTC()
	require.NoError(t, os.MkdirAll(filepath.Join(seed, leasesDirName), 0o755))
	writeLeaseForTest(t, filepath.Join(seed, leasesDirName), Lease{
		Hostname:       hostname,
		Priority:       100,
		CandidateSince: now.Add(-2 * LeaseClaimPeriod),
		Heartbeat:      now,
		ExpiresAt:      now.Add(LeaseDuration),
	})
	runTestGit(t, seed, "add", leasesDirName)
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
	plugin := NewDaemon(cfg)

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		plugin.runMasterElection(ctx)
		close(done)
	}()
	t.Cleanup(func() {
		cancel()
		<-done
	})

	require.Eventually(t, func() bool { return plugin.isMaster.Load() }, 30*time.Second, 20*time.Millisecond)
	require.True(t, IsMasterNode())
	plugin.mu.Lock()
	status := plugin.status
	plugin.mu.Unlock()
	require.Equal(t, string(daemonStatusMaster), string(status))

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

	require.Nil(t, GetItem("tt4000001"))

	peer, err := NewJSONLStore(baseDir, "peer-node")
	require.NoError(t, err)
	payload, err := itemUpsertEventPayload(nil, MediaItem{
		ID: "tt4000001", Type: MediaTypeTV, Title: "Synced From Peer", AddedAt: time.Now().UTC(),
	})
	require.NoError(t, err)
	_, err = peer.Append(context.Background(), Event{
		Type: EventItemUpsert, ItemID: "tt4000001", Payload: payload,
	})
	require.NoError(t, err)
	require.Nil(t, GetItem("tt4000001"), "the cached state must not see a journal written behind it")

	revisions := GlobalHub.Subscribe()
	t.Cleanup(func() { GlobalHub.Unsubscribe(revisions) })

	RefreshEventStoreFromDisk()

	require.NotNil(t, GetItem("tt4000001"), "the refresh must replay the new journal")
	select {
	case <-revisions:
	case <-time.After(2 * time.Second):
		t.Fatal("a refresh must broadcast the new revision to subscribers")
	}
}
