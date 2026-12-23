// Debounce helper for coalescing rapid events.

package omnitray

import (
	"context"
	"time"
)

// Every calls fn on every tick of interval until ctx is cancelled.
func Every(ctx context.Context, interval time.Duration, fn func()) {
	ticker := time.NewTicker(interval)
	defer ticker.Stop()

	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			fn()
		}
	}
}

// SendOrDone sends value on ch, reporting false when ctx is cancelled first.
func SendOrDone[T any](ctx context.Context, ch chan<- T, value T) bool {
	select {
	case ch <- value:
		return true
	case <-ctx.Done():
		return false
	}
}

// RecvOrDone receives a value from ch, reporting false when ctx is cancelled first.
func RecvOrDone[T any](ctx context.Context, ch <-chan T) (T, bool) {
	select {
	case value := <-ch:
		return value, true
	case <-ctx.Done():
		var zero T
		return zero, false
	}
}

// TrySend sends value on ch when it has room, reporting false when it is full.
// A false result is expected: the receiver already has a pending wake-up.
func TrySend[T any](ch chan<- T, value T) bool {
	select {
	case ch <- value:
		return true
	default:
		return false
	}
}

// Signal wakes up the goroutine reading ch unless a wake-up is already pending.
func Signal(ch chan<- struct{}) { TrySend(ch, struct{}{}) }

// StopTimer stops t and drains a pending tick so a later Reset starts clean.
func StopTimer(t *time.Timer) {
	if !t.Stop() {
		select {
		case <-t.C:
		default:
		}
	}
}

// Debounce coalesces a burst of activity into a single deadline. Activity while
// a burst is open extends the quiet period; MaxWait bounds how long a
// continuous burst may defer the deadline (zero means unbounded).
type Debounce struct {
	Quiet   time.Duration
	MaxWait time.Duration

	startedAt   time.Time
	lastChanged time.Time
	timer       *time.Timer
}

// NewDebounce creates a Debounce; its timer starts on the first Trigger.
func NewDebounce(quiet, maxWait time.Duration) *Debounce {
	return &Debounce{Quiet: quiet, MaxWait: maxWait}
}

// RecordChange registers activity at now, opening a burst if none is open.
func (d *Debounce) RecordChange(now time.Time) {
	if d.startedAt.IsZero() {
		d.startedAt = now
	}
	d.lastChanged = now
}

// Remaining reports how much longer the open burst waits at now.
func (d *Debounce) Remaining(now time.Time) time.Duration {
	deadline := d.lastChanged.Add(d.Quiet)
	if d.MaxWait > 0 {
		if maxDeadline := d.startedAt.Add(d.MaxWait); maxDeadline.Before(deadline) {
			deadline = maxDeadline
		}
	}
	return max(deadline.Sub(now), 0)
}

// Due reports whether the open burst reached its deadline at now.
func (d *Debounce) Due(now time.Time) bool {
	return !d.startedAt.IsZero() && d.Remaining(now) == 0
}

// Reset closes the open burst.
func (d *Debounce) Reset() {
	d.startedAt = time.Time{}
	d.lastChanged = time.Time{}
}

// Trigger records activity at now and re-arms C for the remaining wait.
func (d *Debounce) Trigger(now time.Time) {
	d.RecordChange(now)
	if d.timer == nil {
		d.timer = time.NewTimer(d.Remaining(now))
		return
	}
	StopTimer(d.timer)
	d.timer.Reset(d.Remaining(now))
}

// C reports when the open burst reaches its deadline.
func (d *Debounce) C() <-chan time.Time {
	if d.timer == nil {
		return nil
	}
	return d.timer.C
}

// Stop releases the underlying timer.
func (d *Debounce) Stop() {
	if d.timer != nil {
		d.timer.Stop()
	}
}
