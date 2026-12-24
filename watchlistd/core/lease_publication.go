// Checks the upstream lease tree before this host publishes as master.

package core

import (
	"context"
	"errors"
	"fmt"
	"strings"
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

func UpstreamLeaseFiles(ctx context.Context, repo string) (map[string][]byte, error) {
	unlock, err := LockLeaseRepository(ctx, repo)
	if err != nil {
		return nil, fmt.Errorf("lock lease repository for upstream read: %w", err)
	}
	defer unlock()

	tip, err := upstreamLeaseTree(ctx, repo)
	if err != nil {
		return nil, err
	}
	output, err := runLeaseGit(ctx, repo, "ls-tree", "-z", "--name-only", tip+":"+LeasesDirName)
	if err != nil {
		// A missing directory and a damaged object must not look alike.
		root, rootErr := runLeaseGit(ctx, repo, "ls-tree", "--name-only", tip, "--", LeasesDirName)
		if rootErr == nil && strings.TrimSpace(root) == "" {
			return map[string][]byte{}, nil
		}
		return nil, err
	}
	files := make(map[string][]byte)
	for name := range strings.SplitSeq(output, "\x00") {
		node, ok := strings.CutSuffix(name, ".json")
		if !ok || !ValidNodeID(node) {
			continue
		}
		blob, err := runLeaseGit(ctx, repo, "show", tip+":"+LeasesDirName+"/"+name)
		if err != nil {
			return nil, err
		}
		files[node] = []byte(blob)
	}
	return files, nil
}

type MasterPublicationKey struct{}
type LocalMasterPublicationKey struct{}

func CheckMasterPublication(ctx context.Context) error {
	if check, ok := ctx.Value(MasterPublicationKey{}).(func(context.Context) error); ok {
		return check(ctx)
	}
	return ctx.Err()
}

func CheckLocalMasterPublication(ctx context.Context) error {
	if check, ok := ctx.Value(LocalMasterPublicationKey{}).(func() error); ok {
		return check()
	}
	return ctx.Err()
}
