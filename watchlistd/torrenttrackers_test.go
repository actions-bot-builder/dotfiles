package watchlist

import (
	"context"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func TestParseTrackerLinesSkipsBlanksCommentsAndDuplicates(t *testing.T) {
	trackers := parseTrackerLines([]byte(`
# comment
udp://tracker.opentrackr.org:1337/announce

UDP://TRACKER.OPENTRACKR.ORG:1337/ANNOUNCE
http://tracker.example.test:80/announce
not a tracker
`))
	assert.Equal(t, []string{
		"udp://tracker.opentrackr.org:1337/announce",
		"http://tracker.example.test:80/announce",
	}, trackers)
}

func TestTrackerListMergesTorrentTrackersFirst(t *testing.T) {
	list := &trackerList{trackers: []string{
		"udp://tracker.opentrackr.org:1337/announce",
		"udp://open.stealth.si:80/announce",
	}}

	merged := list.merge([][]string{
		{"udp://own.example.test:1337/announce", "UDP://TRACKER.OPENTRACKR.ORG:1337/ANNOUNCE"},
		{},
	})
	// The duplicate of a shared tracker stays out of the torrent's tier and
	// is not appended a second time from the shared list.
	require.Len(t, merged, 2)
	assert.Equal(t, []string{
		"udp://own.example.test:1337/announce",
		"UDP://TRACKER.OPENTRACKR.ORG:1337/ANNOUNCE",
	}, merged[0])
	assert.Equal(t, []string{"udp://open.stealth.si:80/announce"}, merged[1])
}

func TestTrackerListRefreshesAndCaches(t *testing.T) {
	var requests int
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		requests++
		_, _ = w.Write([]byte("udp://tracker.opentrackr.org:1337/announce\n" +
			"udp://open.stealth.si:80/announce\n"))
	}))
	defer server.Close()

	cachePath := filepath.Join(t.TempDir(), "trackers_best_ip.txt")
	list := newTrackerList(trackerListConfig{
		URL:       server.URL,
		CachePath: cachePath,
		Logger:    discardLogger(),
	})

	require.NoError(t, list.refresh(context.Background()))
	assert.Equal(t, 1, requests)
	assert.Equal(t, []string{
		"udp://tracker.opentrackr.org:1337/announce",
		"udp://open.stealth.si:80/announce",
	}, list.all())

	cached, err := os.ReadFile(cachePath)
	require.NoError(t, err)
	assert.Contains(t, string(cached), "udp://open.stealth.si:80/announce")

	// A fresh cache is loaded without another request.
	fresh := newTrackerList(trackerListConfig{
		URL:       server.URL,
		CachePath: cachePath,
		Logger:    discardLogger(),
	})
	assert.Equal(t, list.all(), fresh.all())
	assert.False(t, fresh.stale(time.Now()))
	assert.Equal(t, 1, requests)
}

func TestTrackerListKeepsFallbackWhenTheFetchFails(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		http.Error(w, "down", http.StatusBadGateway)
	}))
	defer server.Close()

	list := newTrackerList(trackerListConfig{
		URL:       server.URL,
		CachePath: filepath.Join(t.TempDir(), "trackers.txt"),
		Logger:    discardLogger(),
	})
	require.Error(t, list.refresh(context.Background()))
	assert.Equal(t, fallbackTrackers, list.all())
}

func TestTrackerListStaleCacheIsUsedUntilRefresh(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write([]byte("udp://fresh.example.test:1337/announce\n"))
	}))
	defer server.Close()

	cachePath := filepath.Join(t.TempDir(), "trackers.txt")
	require.NoError(t, os.WriteFile(cachePath, []byte("udp://cached.example.test:1337/announce\n"), 0o644))
	old := time.Now().Add(-2 * trackerListTTL)
	require.NoError(t, os.Chtimes(cachePath, old, old))

	list := newTrackerList(trackerListConfig{
		URL:       server.URL,
		CachePath: cachePath,
		Logger:    discardLogger(),
	})
	assert.Equal(t, []string{"udp://cached.example.test:1337/announce"}, list.all())
	assert.True(t, list.stale(time.Now()))
}
