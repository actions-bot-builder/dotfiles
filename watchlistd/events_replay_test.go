package watchlist

import (
	"testing"

	"github.com/stretchr/testify/require"
)

// replayEventsAllowingSkips is for tests whose input deliberately includes
// unappliable events. Production and tests of valid replay should use
// ReplayEvents, which reports refusals as an error.
func replayEventsAllowingSkips(events []Event) (WatchlistState, uint64) {
	state := emptyWatchlistState()
	skipped := replayEventsIntoState(&state, events)
	return state, skipped
}

func TestReplayEventsReportsUnappliableEvents(t *testing.T) {
	state, err := ReplayEvents([]Event{{
		ID: "orphan-progress", Lamport: 1, Type: EventItemProgressSet,
		ItemID: "tt1234567", Payload: eventPayloadData{},
	}})
	require.ErrorContains(t, err, "replay refused 1 unappliable event")
	require.Empty(t, state.Items)
}
