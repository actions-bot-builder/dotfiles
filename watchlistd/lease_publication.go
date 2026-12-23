// Checks the upstream lease tree before this host publishes as master.

package watchlist

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"os"
	"strings"
	"time"
)

// upstreamLeaseTree pins the advertised upstream commit without changing the
// checkout or sharing FETCH_HEAD with the election loop.
func upstreamLeaseTree(ctx context.Context, repo string) (string, error) {
	branch, err := runLeaseGit(ctx, repo, "symbolic-ref", "--short", "HEAD")
	if err != nil {
		return "", err
	}
	key := "branch." + strings.TrimSpace(branch) + "."
	remote, err := runLeaseGit(ctx, repo, "config", "--get", key+"remote")
	if err != nil {
		return "", err
	}
	ref, err := runLeaseGit(ctx, repo, "config", "--get", key+"merge")
	if err != nil {
		return "", err
	}
	remote, ref = strings.TrimSpace(remote), strings.TrimSpace(ref)
	if remote == "" || remote == "." || !strings.HasPrefix(ref, "refs/heads/") {
		return "", errors.New("lease branch has no remote upstream")
	}
	output, err := runLeaseGit(ctx, repo, "ls-remote", "--exit-code", "--refs", "--", remote, ref)
	if err != nil {
		return "", err
	}
	fields := strings.Fields(output)
	if len(fields) != 2 || fields[1] != ref {
		return "", errors.New("could not determine upstream lease branch tip")
	}
	tip := fields[0]
	if _, err := runLeaseGit(ctx, repo, "cat-file", "-e", tip+"^{commit}"); err != nil {
		if _, err := runLeaseGit(ctx, repo, "fetch", "--no-tags", "--no-write-fetch-head", "--", remote, tip); err != nil {
			return "", err
		}
	}
	return tip, nil
}

func upstreamLeaseFiles(ctx context.Context, repo string) (map[string][]byte, error) {
	unlock, err := lockLeaseRepository(ctx, repo)
	if err != nil {
		return nil, fmt.Errorf("lock lease repository for upstream read: %w", err)
	}
	defer unlock()

	tip, err := upstreamLeaseTree(ctx, repo)
	if err != nil {
		return nil, err
	}
	output, err := runLeaseGit(ctx, repo, "ls-tree", "-z", "--name-only", tip+":"+leasesDirName)
	if err != nil {
		// A missing directory and a damaged object must not look alike.
		root, rootErr := runLeaseGit(ctx, repo, "ls-tree", "--name-only", tip, "--", leasesDirName)
		if rootErr == nil && strings.TrimSpace(root) == "" {
			return map[string][]byte{}, nil
		}
		return nil, err
	}
	files := make(map[string][]byte)
	for name := range strings.SplitSeq(output, "\x00") {
		node, ok := strings.CutSuffix(name, ".json")
		if !ok || !validNodeID(node) {
			continue
		}
		blob, err := runLeaseGit(ctx, repo, "show", tip+":"+leasesDirName+"/"+name)
		if err != nil {
			return nil, err
		}
		files[node] = []byte(blob)
	}
	return files, nil
}

type masterPublicationKey struct{}
type localMasterPublicationKey struct{}

func checkMasterPublication(ctx context.Context) error {
	if check, ok := ctx.Value(masterPublicationKey{}).(func(context.Context) error); ok {
		return check(ctx)
	}
	return ctx.Err()
}

func checkLocalMasterPublication(ctx context.Context) error {
	if check, ok := ctx.Value(localMasterPublicationKey{}).(func() error); ok {
		return check()
	}
	return ctx.Err()
}

func (p *Daemon) masterPublicationContext(ctx context.Context) context.Context {
	repo := p.cfg.Watchlist.LeaseRepoPath
	if repo == "" {
		// An embedded daemon can run without Git election.
		return ctx
	}
	ctx = context.WithValue(ctx, localMasterPublicationKey{}, func() error {
		if !p.isMaster.Load() {
			return errors.New("watchlist master changed before publication")
		}
		return nil
	})
	return context.WithValue(ctx, masterPublicationKey{}, func(ctx context.Context) error {
		if !p.isMaster.Load() {
			return errors.New("watchlist master changed before publication")
		}
		host, err := os.Hostname()
		if err != nil {
			return err
		}
		probe, cancel := context.WithTimeout(ctx, 5*time.Second)
		defer cancel()
		files, err := upstreamLeaseFiles(probe, repo)
		if err != nil {
			return fmt.Errorf("verify upstream watchlist election: %w", err)
		}
		now := time.Now().UTC()
		leases := make([]Lease, 0, len(files))
		var local Lease
		for name, data := range files {
			var lease Lease
			if err := json.Unmarshal(data, &lease); err != nil || !leaseRecordUsable(lease, name, now) ||
				now.Sub(lease.Heartbeat) > LeaseLivenessWindow {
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
		winner, master, err := electMasterFromLeases(leases, host, local.Priority, now)
		if err != nil {
			return err
		}
		if !master || !p.isMaster.Load() {
			return fmt.Errorf("watchlist publication refused after election of %q", winner)
		}
		return nil
	})
}
