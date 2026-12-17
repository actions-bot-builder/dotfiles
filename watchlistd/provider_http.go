// The retry policy every metadata provider client shares.

package watchlist

import (
	"context"
	"time"
)

// retryProvider runs attempt until it succeeds, returns a non-retryable error,
// or exhausts attempts, sleeping between tries with exponential backoff. Every
// metadata provider shares this policy; each supplies its own transient test
// because a status means something different per endpoint (a Wikibase rate
// limit is final for that endpoint, a 404 is final for the query).
func retryProvider[T any](ctx context.Context, attempts int, baseDelay time.Duration,
	isTransient func(error) bool, attempt func() (T, error),
) (T, error) {
	var zero T
	var lastErr error
	for try := 0; try < attempts; try++ {
		if try > 0 {
			if err := waitProviderBackoff(ctx, baseDelay<<(try-1)); err != nil {
				return zero, err
			}
		}
		value, err := attempt()
		if err == nil {
			return value, nil
		}
		lastErr = err
		if !isTransient(err) {
			break
		}
	}
	return zero, lastErr
}

// retryProviderErr is retryProvider for an attempt whose only result is its error.
func retryProviderErr(ctx context.Context, attempts int, baseDelay time.Duration,
	isTransient func(error) bool, attempt func() error,
) error {
	_, err := retryProvider(ctx, attempts, baseDelay, isTransient,
		func() (struct{}, error) { return struct{}{}, attempt() })
	return err
}
