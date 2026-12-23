package omnitray

import (
	"context"
	"testing"
	"time"
)

func TestEveryStopsOnCancel(t *testing.T) {
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	ticks := make(chan struct{}, 4)

	go func() {
		Every(ctx, 5*time.Millisecond, func() { ticks <- struct{}{} })
		close(done)
	}()

	<-ticks
	cancel()
	select {
	case <-done:
	case <-time.After(time.Second):
		t.Fatal("Every did not return after cancellation")
	}
}

func TestDebounceTriggerFiresAfterQuietPeriod(t *testing.T) {
	debounce := NewDebounce(20*time.Millisecond, 0)

	debounce.Trigger(time.Now())
	debounce.Trigger(time.Now())
	select {
	case <-debounce.C():
	case <-time.After(time.Second):
		t.Fatal("debounce timer never fired")
	}
	if !debounce.Due(time.Now()) {
		t.Fatal("expected the open burst to be due once the timer fired")
	}

	debounce.Reset()
	select {
	case <-debounce.C():
		t.Fatal("a reset debounce must not fire again")
	case <-time.After(50 * time.Millisecond):
	}
}

func TestDebounceMaxWaitBoundsQuietPeriod(t *testing.T) {
	start := time.Now()
	debounce := NewDebounce(time.Hour, time.Minute)
	debounce.RecordChange(start)

	if remaining := debounce.Remaining(start.Add(59 * time.Second)); remaining != time.Second {
		t.Fatalf("expected the maximum wait to cap the quiet period, got %v", remaining)
	}
}
