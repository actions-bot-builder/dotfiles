// Reports storage integrity failures through the store's background health.

package storage

import (
	"context"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func reportCurrentStorageIssue(ctx context.Context, job core.BackgroundJob, err error) {
	store, ok := core.CurrentEventStore().(*JSONLStore)
	if !ok {
		return
	}
	store.reportStorageIssue(ctx, job, err)
}

func (store *JSONLStore) reportStorageIssue(ctx context.Context, job core.BackgroundJob, err error) {
	if store == nil || store.health == nil {
		return
	}
	core.ReportOperationalIssue(ctx, store.health, job, "MyMedia watchlist data needs attention", err)
}
