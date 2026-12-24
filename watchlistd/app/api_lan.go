// HTTP handlers for LAN discovery and untracked-media status.

package app

import (
	"context"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lanpkg "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *WatchlistServer) GetLANPeers(_ context.Context, _ watchlistapi.GetLANPeersRequestObject) (watchlistapi.GetLANPeersResponseObject, error) {
	peers := make([]watchlistapi.LANPeer, 0)
	if server.Lan != nil {
		for _, peer := range server.Lan.Peers() {
			peers = append(peers, watchlistapi.LANPeer{
				Hostname: peer.Hostname,
				Address:  peer.Address,
				Port:     int64(peer.Port),
				Serving:  peer.Serving,
				LastSeen: peer.LastSeen,
			})
		}
		// Include this host if it's serving, since it doesn't announce itself to its own peer list.
		status := server.Lan.Status()
		if status.Serving {
			peers = append(peers, watchlistapi.LANPeer{
				Hostname: status.Hostname,
				Address:  lanpkg.AdvertiseAddress(),
				Port:     int64(status.Port),
				Serving:  true,
				LastSeen: time.Now(),
			})
		}
	}
	return watchlistapi.GetLANPeers200JSONResponse(peers), nil
}

func (server *WatchlistServer) GetLANStatus(_ context.Context, _ watchlistapi.GetLANStatusRequestObject) (watchlistapi.GetLANStatusResponseObject, error) {
	status := lanpkg.LANStatus{}
	if server.Lan != nil {
		status = server.Lan.Status()
	}
	return watchlistapi.GetLANStatus200JSONResponse(lanpkg.ApiLANStatus(status)), nil
}

func (server *WatchlistServer) SetLANServing(_ context.Context, request watchlistapi.SetLANServingRequestObject) (watchlistapi.SetLANServingResponseObject, error) {
	if request.Body == nil {
		return watchlistapi.SetLANServing400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidLanRequest, `expected {"enabled": true|false}`)}, nil
	}
	if server.Lan == nil {
		return watchlistapi.SetLANServing400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorLanUnavailable, "LAN discovery is not running")}, nil
	}
	if request.Body.Enabled {
		// Only remote peers start serving; this host keeps its server off.
		server.Lan.RequestPeersServing(true)
	} else {
		// Turning the shared switch off also releases this host if a peer had
		// asked it to serve earlier.
		server.Lan.Stop()
		server.Lan.RequestPeersServing(false)
	}
	return watchlistapi.SetLANServing200JSONResponse(lanpkg.ApiLANStatus(server.Lan.Status())), nil
}

func (server *WatchlistServer) ListUntrackedMedia(ctx context.Context, _ watchlistapi.ListUntrackedMediaRequestObject) (watchlistapi.ListUntrackedMediaResponseObject, error) {
	if core.CurrentEventStore() == nil {
		return watchlistapi.ListUntrackedMedia503JSONResponse{ServiceUnavailableJSONResponse: core.NewServiceUnavailable(core.ApiErrorWatchlistUnavailable, "event store is not configured")}, nil
	}
	items, err := lanpkg.UntrackedMedia(ctx, core.GetBaseDir())
	if err != nil {
		return watchlistapi.ListUntrackedMedia500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorMediaScanFailed, err.Error())}, nil
	}
	return watchlistapi.ListUntrackedMedia200JSONResponse(items), nil
}
