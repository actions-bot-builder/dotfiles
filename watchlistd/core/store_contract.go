// The WatchlistStore contract shared by core and storage packages.

package core

import "context"

type WatchlistStore interface {
	Append(context.Context, Event) (Event, error)
	Load(context.Context) ([]Event, error)
	LoadState(context.Context) (WatchlistState, error)
	LoadStateAndRevision(context.Context) (WatchlistState, string, error)
	Revision(context.Context) (string, error)
	ViewState(context.Context, func(WatchlistState, string)) error
	LoadItem(context.Context, string) (*MediaItem, bool, error)
	LoadTrashItem(context.Context, string) (*MediaItem, bool, error)
	IsIgnored(context.Context, string) (bool, error)
	SaveDerivedMetadata(context.Context, MediaItem) error
	DeleteDerivedMetadata(context.Context, string) error
	HasDerivedMetadata(context.Context, string) (bool, error)
	TagOverrides(context.Context, string) ([]string, error)
	TagOverridesAfter(context.Context, string, *[]string, *[]string) ([]string, error)
	SetTagOverrides(context.Context, string, []string) error
	SkippedEventCount() uint64
	// Unexported: reserve journal space before an intent is written ahead.
	ValidatePendingEventSize(Event) error
	Compact(context.Context, bool, int) (bool, error)
}
