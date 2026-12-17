// Provider status classification and cancellable backoff waits.

package watchlist

import (
	"context"
	"errors"
	"fmt"
	"net/http"
	"time"
)

// providerStatusError is a non-2xx answer from a provider that classifies
// retries by status code. httputil.StatusError keeps a body snippet for the
// message; this one keeps the provider name and drops the body.
type providerStatusError struct {
	provider string
	status   int
}

func (e providerStatusError) Error() string {
	return fmt.Sprintf("%s returned HTTP %d", e.provider, e.status)
}

// isTransientProviderError retries a failure with no status at all (DNS,
// refused, timeout). A status the provider meant is retried only when it is
// worth retrying.
func isTransientProviderError(err error) bool {
	var statusErr providerStatusError
	if errors.As(err, &statusErr) {
		return isRetryableProviderStatus(statusErr.status)
	}
	return true
}

func isRetryableProviderStatus(status int) bool {
	return status == http.StatusRequestTimeout || status == http.StatusTooEarly ||
		status == http.StatusTooManyRequests || status >= 500 && status < 600
}

func waitProviderBackoff(ctx context.Context, delay time.Duration) error {
	timer := time.NewTimer(delay)
	defer timer.Stop()
	select {
	case <-ctx.Done():
		return ctx.Err()
	case <-timer.C:
		return nil
	}
}
