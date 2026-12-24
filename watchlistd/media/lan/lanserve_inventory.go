// What this host serves to peers over the LAN.

package lan

import (
	"context"
	"encoding/json/v2"
	"log/slog"
	"net"
	"net/http"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func AdvertiseAddress() string {
	conn, err := net.DialUDP("udp", nil, &net.UDPAddr{IP: net.ParseIP("255.255.255.255"), Port: LANDiscoveryPort})
	if err != nil {
		return "127.0.0.1"
	}
	defer func() { _ = conn.Close() }()
	if local, ok := conn.LocalAddr().(*net.UDPAddr); ok && local.IP != nil && !local.IP.IsUnspecified() {
		return local.IP.String()
	}
	return "127.0.0.1"
}

// inventory returns the availability list, cached briefly so listings do not
// rescan the disk per request.
func (s *LANService) Inventory() []LocalShowAvailability {
	now := s.Now()
	s.invMu.RLock()
	if !s.invAt.IsZero() && now.Sub(s.invAt) < LanInventoryTTL {
		items := s.invItems
		s.invMu.RUnlock()
		return items
	}
	s.invMu.RUnlock()

	s.invMu.Lock()
	now = s.Now()
	if !s.invAt.IsZero() && now.Sub(s.invAt) < LanInventoryTTL {
		items := s.invItems
		s.invMu.Unlock()
		return items
	}
	if s.invRefreshing {
		ready := s.invReady
		items := s.invItems
		initialized := !s.invAt.IsZero()
		s.invMu.Unlock()
		// Once a snapshot exists, let concurrent requests use it while one
		// request refreshes the disk index. The first-ever request waits so an
		// empty response does not race initial inventory construction.
		if initialized {
			return items
		}
		if ready != nil {
			<-ready
		}
		s.invMu.RLock()
		items = s.invItems
		s.invMu.RUnlock()
		return items
	}
	s.invRefreshing = true
	ready := make(chan struct{})
	s.invReady = ready
	s.invMu.Unlock()

	items, err := CollectLocalAvailability(context.Background(), s.baseDir)
	if err != nil {
		slog.Warn("LAN media: failed to collect local availability", "error", err)
	}

	s.invMu.Lock()
	if err == nil {
		s.invItems = items
		s.invAt = s.Now()
	}
	items = s.invItems
	s.invRefreshing = false
	s.invReady = nil
	close(ready)
	s.invMu.Unlock()
	return items
}

func (s *LANService) handleServerStatus(w http.ResponseWriter, _ *http.Request) {
	writeLANJSON(w, http.StatusOK, LANServerStatus{
		Hostname:  s.Hostname,
		Serving:   true,
		Port:      s.Port(),
		ItemCount: len(s.Inventory()),
	})
}

func (s *LANService) handleServerItems(w http.ResponseWriter, _ *http.Request) {
	items := s.Inventory()
	if items == nil {
		items = []LocalShowAvailability{}
	}
	writeLANJSON(w, http.StatusOK, items)
}

// handleServerItem answers with this host's path for one item; a peer resuming a
// title needs that alone, not the whole inventory.
func (s *LANService) handleServerItem(w http.ResponseWriter, r *http.Request) {
	id := strings.Trim(strings.TrimPrefix(r.URL.Path, "/api/items/"), "/")
	if id == "" {
		s.handleServerItems(w, r)
		return
	}
	for _, item := range s.Inventory() {
		if strings.EqualFold(item.ID, id) {
			writeLANJSON(w, http.StatusOK, item)
			return
		}
	}
	http.NotFound(w, r)
}

func writeLANJSON(w http.ResponseWriter, status int, value any) {
	data, err := json.Marshal(value)
	if err != nil {
		core.WriteAPIError(w, http.StatusInternalServerError, core.ApiErrorLanEncodeFailed, err.Error())
		return
	}
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_, _ = w.Write(append(data, '\n'))
}

func ApiLANStatus(status LANStatus) watchlistapi.LANStatus {
	converted := watchlistapi.LANStatus{
		Hostname:  status.Hostname,
		Serving:   status.Serving,
		Port:      int64(status.Port),
		PeerCount: int64(status.PeerCount),
	}
	if status.BaseURL != "" {
		converted.BaseUrl = &status.BaseURL
	}
	return converted
}
