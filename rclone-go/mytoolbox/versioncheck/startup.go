package versioncheck

import (
	"context"
	"fmt"
	"strings"
)

const (
	// ReleaseBranch is the branch whose builds verify against origin on startup.
	ReleaseBranch = "main"
	// DirtySuffix marks development builds from an uncommitted git tree.
	DirtySuffix = "-dirty"
)

type Build struct {
	Commit string
	Branch string
}

// StartupVerdict describes whether the tray build is behind its published source.
type StartupVerdict struct {
	Run          bool
	Order        CommitOrder
	LocalCommit  string
	RemoteCommit string
	Reason       string
	Notice       string
}

// VerifyStartup checks the toolbox commit, failing open when origin is unreachable.
func (c *Client) VerifyStartup(ctx context.Context, repoPath string, build Build) StartupVerdict {
	verdict := StartupVerdict{Run: true, LocalCommit: build.Commit}

	if strings.HasSuffix(build.Commit, DirtySuffix) {
		verdict.Notice = "dirty checkout"
		return verdict
	}
	if build.Branch != "" && build.Branch != ReleaseBranch {
		verdict.Notice = "branch " + build.Branch
		return verdict
	}

	matches, remoteSHA := c.WaitForMatch(ctx, build.Commit, repoPath)
	verdict.RemoteCommit = remoteSHA
	if matches {
		return verdict
	}

	// A different SHA alone does not mean origin is newer; compare decides.
	switch order := c.Compare(ctx, build.Commit, remoteSHA, repoPath); order {
	case LocalAhead, Unverified:
		verdict.Order = order
		verdict.Notice = fmt.Sprintf("local build is not behind origin (%s)", order)
		return verdict
	default:
		verdict.Run = false
		verdict.Order = order
		verdict.Reason = fmt.Sprintf(
			"origin has newer mytoolbox code than this build (%s). Pull the latest dotfiles commit and rebuild.", order)
		return verdict
	}
}
