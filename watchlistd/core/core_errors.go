// Shared sentinel errors for background health and provider coordination.

package core

import "errors"

// errAniListTitleMissing is a per-title outcome, not an AniList outage.
var ErrAniListTitleMissing = errors.New("anilist has no such anime")

// ErrAniListRateLimited means AniList kept answering 429 past the retry budget.
var ErrAniListRateLimited = errors.New("anilist rate limit exceeded")

// ErrCalendarPublishDeferred means the shared repo could not be published safely yet.
var ErrCalendarPublishDeferred = errors.New("watchlist source has uncommitted changes; calendar publish deferred")

// errOperationIDReused marks a PATCH operation id reused with different fields.
var ErrOperationIDReused = errors.New(string(ApiErrorOperationIDReused))
