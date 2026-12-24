// Master publication guards tied to the daemon lifecycle.

package app

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"os"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func (p *Daemon) MasterPublicationContext(ctx context.Context) context.Context {
	repo := p.cfg.Watchlist.LeaseRepoPath
	if repo == "" {
		// An embedded daemon can run without Git election.
		return ctx
	}
	ctx = context.WithValue(ctx, core.LocalMasterPublicationKey{}, func() error {
		if !p.IsMaster.Load() {
			return errors.New("watchlist master changed before publication")
		}
		return nil
	})
	return context.WithValue(ctx, core.MasterPublicationKey{}, func(ctx context.Context) error {
		if !p.IsMaster.Load() {
			return errors.New("watchlist master changed before publication")
		}
		host, err := os.Hostname()
		if err != nil {
			return err
		}
		probe, cancel := context.WithTimeout(ctx, 5*time.Second)
		defer cancel()
		files, err := core.UpstreamLeaseFiles(probe, repo)
		if err != nil {
			return fmt.Errorf("verify upstream watchlist election: %w", err)
		}
		now := time.Now().UTC()
		leases := make([]core.Lease, 0, len(files))
		var local core.Lease
		for name, data := range files {
			var lease core.Lease
			if err := json.Unmarshal(data, &lease); err != nil || !core.LeaseRecordUsable(lease, name, now) ||
				now.Sub(lease.Heartbeat) > core.LeaseLivenessWindow {
				continue
			}
			if name == host {
				local = lease
			}
			leases = append(leases, lease)
		}
		if local.Hostname == "" {
			return errors.New("watchlist publisher has no live upstream lease")
		}
		winner, master, err := core.ElectMasterFromLeases(leases, host, local.Priority, now)
		if err != nil {
			return err
		}
		if !master || !p.IsMaster.Load() {
			return fmt.Errorf("watchlist publication refused after election of %q", winner)
		}
		return nil
	})
}
