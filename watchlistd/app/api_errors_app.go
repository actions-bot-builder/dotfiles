// Maps item write errors onto generated 404/500 contract responses.

package app

import (
	"errors"

	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
)

// itemMutationResult answers a failed item write: 404 when the item is gone, 500
// for any other cause. Both response objects are built at the call site because
// each generated operation declares its own response types.
func itemMutationResult[Response any](err error, notFound, saveFailed Response) Response {
	if errors.Is(err, storage.ErrItemNotFound) {
		return notFound
	}
	return saveFailed
}
