// Hook points that let lower storage code call feature-layer behavior without importing it.

package storage

import (
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

var watchOrderOwnedSeasonsHook = func(string) func(core.MediaItem) bool {
	return func(core.MediaItem) bool { return false }
}

func SetWatchOrderOwnedSeasonsProvider(fn func(string) func(core.MediaItem) bool) {
	watchOrderOwnedSeasonsHook = fn
}

var pendingLinkedRowMatchesHook = func(PendingLinkedRow, string) (bool, error) { return false, nil }
var clearPendingLinkedRowHook = func(PendingLinkedRow) error { return nil }

func SetLinkedRowHooks(match func(PendingLinkedRow, string) (bool, error), clear func(PendingLinkedRow) error) {
	pendingLinkedRowMatchesHook = match
	clearPendingLinkedRowHook = clear
}
