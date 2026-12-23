package omnitray

import (
	"testing"
	"time"
)

func TestExponentialBackoffDelay(t *testing.T) {
	if got := ExponentialBackoffDelay(time.Second, 4); got != 8*time.Second {
		t.Fatalf("ExponentialBackoffDelay(1s, 4) = %v, want 8s", got)
	}
}

func TestExponentialBackoffDelaySaturatesOnOverflow(t *testing.T) {
	const maxDuration = time.Duration(1<<63 - 1)
	if got := ExponentialBackoffDelay(maxDuration, 2); got != maxDuration {
		t.Fatalf("overflowing backoff = %v, want %v", got, maxDuration)
	}
}
