// Provider status classification and cancellable backoff waits.

package core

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
type ProviderStatusError struct {
	Provider string
	Status   int
}

func (e ProviderStatusError) Error() string {
	return fmt.Sprintf("%s returned HTTP %d", e.Provider, e.Status)
}

// isTransientProviderError retries a failure with no status at all (DNS,
// refused, timeout). A status the provider meant is retried only when it is
// worth retrying.
func IsTransientProviderError(err error) bool {
	var statusErr ProviderStatusError
	if errors.As(err, &statusErr) {
		return IsRetryableProviderStatus(statusErr.Status)
	}
	return true
}

func IsRetryableProviderStatus(status int) bool {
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
