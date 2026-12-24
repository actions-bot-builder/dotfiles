package watchlist

import (
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/stretchr/testify/require"
)

// replayEventsAllowingSkips is for tests whose input deliberately includes
// unappliable events. Production and tests of valid replay should use
// ReplayEvents, which reports refusals as an error.
func replayEventsAllowingSkips(events []core.Event) (core.WatchlistState, uint64) {
	state := core.EmptyWatchlistState()
	skipped := core.ReplayEventsIntoState(&state, events)
	return state, skipped
}

func TestReplayEventsReportsUnappliableEvents(t *testing.T) {
	state, err := core.ReplayEvents([]core.Event{{
		ID: "orphan-progress", Lamport: 1, Type: core.EventItemProgressSet,
		ItemID: "tt1234567", Payload: core.EventPayloadData{},
	}})
	require.ErrorContains(t, err, "replay refused 1 unappliable event")
	require.Empty(t, state.Items)
}
