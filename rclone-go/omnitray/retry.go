// Exponential backoff and context-aware sleep helpers.

package omnitray

import (
	"context"
	"time"
)

// ExponentialBackoffDelay returns base, 2*base, 4*base, ... for retry numbers
// 1, 2, 3, ... A retry value less than 1 yields zero.
func ExponentialBackoffDelay(base time.Duration, retry int) time.Duration {
	if base <= 0 || retry < 1 {
		return 0
	}
	shift := retry - 1
	const maxDuration = time.Duration(1<<63 - 1)
	if shift >= 63 || base > maxDuration>>shift {
		return maxDuration
	}
	return base << shift
}

func SleepContext(ctx context.Context, delay time.Duration) bool {
	if delay <= 0 {
		return true
	}
	timer := time.NewTimer(delay)
	defer timer.Stop()
	select {
	case <-ctx.Done():
		return false
	case <-timer.C:
		return true
	}
}
