package watchlist

import (
	"context"
	"fmt"
	"net/http"
	"os"
	"testing"
	"time"

	related "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist/related"
	"github.com/stretchr/testify/require"
)

func TestIMDbRatingsCacheReadsItsDiskCopyAfterARestart(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	calls := 0
	stubOMDb(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"7.4","imdbVotes":"2,100"}`)
	})

	first := related.NewIMDbRatingsCacheAt(related.RelatedRatingsPath())
	score, ok := first.Get(context.Background(), "tt5000001")
	require.True(t, ok)
	require.Equal(t, 1, calls)
	require.InDelta(t, 7.4, float64(score.Rating), 0.001)
	require.FileExists(t, related.RelatedRatingsPath())

	restarted := related.NewIMDbRatingsCacheAt(related.RelatedRatingsPath())
	score, ok = restarted.Get(context.Background(), "tt5000001")
	require.True(t, ok, "the stored score must survive a daemon restart")
	require.Equal(t, 1, calls, "a restart must not spend the quota again")
	require.InDelta(t, 7.4, float64(score.Rating), 0.001)
	require.Equal(t, 2100, score.Votes)
}

func TestIMDbRatingsCacheRefreshesAfterTwoWeeks(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	calls := 0
	stubOMDb(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"9.0","imdbVotes":"3,000"}`)
	})
	stale := time.Now().UTC().Add(-(related.RelatedRatingsMaxAge + 24*time.Hour)).Format(time.RFC3339Nano)
	stored := fmt.Sprintf(`{"version":1,"entries":{"tt5000002":{"rating":6.1,"votes":500,"fetched_at":%q}}}`, stale)
	require.NoError(t, os.WriteFile(related.RelatedRatingsPath(), []byte(stored), 0o644))

	score, ok := related.NewIMDbRatingsCacheAt(related.RelatedRatingsPath()).Get(context.Background(), "tt5000002")

	require.True(t, ok)
	require.Equal(t, 1, calls, "an expired score is asked for again")
	require.InDelta(t, 9.0, float64(score.Rating), 0.001)
}
