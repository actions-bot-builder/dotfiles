package watcher

import (
	"context"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestProviderStatusDegraded(t *testing.T) {
	cases := []struct {
		name string
		body string
		want bool
	}{
		{"operational", `{"status":{"indicator":"none","description":"All Systems Operational"}}`, false},
		{"degraded", `{"status":{"indicator":"minor","description":"Partially DEGRADED Service"}}`, true},
		{"outage", `{"status":{"description":"Minor Service Outage"}}`, true},
		{"failure", `{"status":{"description":"Major Service Failure"}}`, true},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
				_, _ = w.Write([]byte(test.body))
			}))
			t.Cleanup(server.Close)
			require.Equal(t, test.want, providerStatusDegraded(context.Background(), server.Client(), server.URL))
		})
	}
}

func TestGetRemoteStatusShowsDegradedProvider(t *testing.T) {
	cfg := makeConfig(0, time.Minute)
	cfg.RcloneWatcher.LockErrorThreshold = 5
	remote := makeRemoteCfg(filepath.Join(t.TempDir(), "dropbox"))
	rs := &RemoteState{ConsecutiveErrors: 2, ProviderDegraded: true}

	status := getRemoteStatus(cfg, remote, rs, RemoteDiskState{})
	require.Contains(t, status.DisplayText, "Failing (2/5)")
	require.Contains(t, status.DisplayText, "(degraded)")
}
