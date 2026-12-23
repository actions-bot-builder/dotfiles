// What this host serves to peers over the LAN.

package watchlist

import (
	"context"
	"encoding/json/v2"
	"log/slog"
	"net"
	"net/http"
	"strings"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func advertiseAddress() string {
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
func (s *LANService) inventory() []LocalShowAvailability {
	now := s.now()
	s.invMu.RLock()
	if !s.invAt.IsZero() && now.Sub(s.invAt) < lanInventoryTTL {
		items := s.invItems
		s.invMu.RUnlock()
		return items
	}
	s.invMu.RUnlock()

	s.invMu.Lock()
	now = s.now()
	if !s.invAt.IsZero() && now.Sub(s.invAt) < lanInventoryTTL {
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

	items, err := collectLocalAvailability(context.Background(), s.baseDir)
	if err != nil {
		slog.Warn("LAN media: failed to collect local availability", "error", err)
	}

	s.invMu.Lock()
	if err == nil {
		s.invItems = items
		s.invAt = s.now()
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
		Hostname:  s.hostname,
		Serving:   true,
		Port:      s.Port(),
		ItemCount: len(s.inventory()),
	})
}

func (s *LANService) handleServerItems(w http.ResponseWriter, _ *http.Request) {
	items := s.inventory()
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
	for _, item := range s.inventory() {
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
		writeAPIError(w, http.StatusInternalServerError, apiErrorLanEncodeFailed, err.Error())
		return
	}
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_, _ = w.Write(append(data, '\n'))
}

func apiLANStatus(status LANStatus) watchlistapi.LANStatus {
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

func (server *watchlistServer) GetLANPeers(_ context.Context, _ watchlistapi.GetLANPeersRequestObject) (watchlistapi.GetLANPeersResponseObject, error) {
	peers := make([]watchlistapi.LANPeer, 0)
	if server.lan != nil {
		for _, peer := range server.lan.Peers() {
			peers = append(peers, watchlistapi.LANPeer{
				Hostname: peer.Hostname,
				Address:  peer.Address,
				Port:     int64(peer.Port),
				Serving:  peer.Serving,
				LastSeen: peer.LastSeen,
			})
		}
		// Include this host if it's serving, since it doesn't announce itself to its own peer list.
		status := server.lan.Status()
		if status.Serving {
			peers = append(peers, watchlistapi.LANPeer{
				Hostname: status.Hostname,
				Address:  advertiseAddress(),
				Port:     int64(status.Port),
				Serving:  true,
				LastSeen: time.Now(),
			})
		}
	}
	return watchlistapi.GetLANPeers200JSONResponse(peers), nil
}

func (server *watchlistServer) GetLANStatus(_ context.Context, _ watchlistapi.GetLANStatusRequestObject) (watchlistapi.GetLANStatusResponseObject, error) {
	status := LANStatus{}
	if server.lan != nil {
		status = server.lan.Status()
	}
	return watchlistapi.GetLANStatus200JSONResponse(apiLANStatus(status)), nil
}

func (server *watchlistServer) SetLANServing(_ context.Context, request watchlistapi.SetLANServingRequestObject) (watchlistapi.SetLANServingResponseObject, error) {
	if request.Body == nil {
		return watchlistapi.SetLANServing400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidLanRequest, `expected {"enabled": true|false}`)}, nil
	}
	if server.lan == nil {
		return watchlistapi.SetLANServing400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorLanUnavailable, "LAN discovery is not running")}, nil
	}
	if request.Body.Enabled {
		// Only remote peers start serving; this host keeps its server off.
		server.lan.RequestPeersServing(true)
	} else {
		// Turning the shared switch off also releases this host if a peer had
		// asked it to serve earlier.
		server.lan.Stop()
		server.lan.RequestPeersServing(false)
	}
	return watchlistapi.SetLANServing200JSONResponse(apiLANStatus(server.lan.Status())), nil
}
