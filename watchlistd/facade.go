// Package watchlist is the headless MyMedia backend entry surface.

package watchlist

import (
	"context"

	"github.com/actions-bot-builder/dotfiles/watchlistd/app"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	"github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	"github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
)

type Daemon = app.Daemon

func NewDaemon(cfg *config.Settings) *Daemon { return app.NewDaemon(cfg) }

func ConfigureTorrentHeapLimit() { streaming.ConfigureTorrentHeapLimit() }

func PruneJournal(ctx context.Context, rootDir, nodeID, leaseRepoDir string, retired bool) error {
	return storage.PruneJournal(ctx, rootDir, nodeID, leaseRepoDir, retired)
}

type EpisodeRef = watchorder.EpisodeRef

func ParseSeasonEpisode(filePath string) EpisodeRef { return watchorder.ParseSeasonEpisode(filePath) }
