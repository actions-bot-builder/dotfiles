package omnitray

import (
	"context"
	"sync"
	"testing"
	"time"
)

func TestShutdownDrainCancelsPluginsWithoutBlockingTheCaller(t *testing.T) {
	t.Parallel()

	drain := newShutdownDrain(time.Minute)
	if drain.Begun() {
		t.Fatal("drain reports begun before begin")
	}
	if drain.Done() != nil || drain.Deadline() != nil {
		t.Fatal("channels must stay nil until begin so the event loop select cannot fire")
	}

	canceled := make(chan struct{})
	cancel := func() { close(canceled) }
	var wg sync.WaitGroup
	wg.Add(1)

	began := make(chan struct{})
	go func() {
		drain.begin(cancel, &wg)
		close(began)
	}()

	// begin must return while the plugin is still draining: a blocking begin
	// is what used to freeze the tray (and "Follow live log") during a stop.
	select {
	case <-began:
	case <-time.After(time.Second):
		t.Fatal("begin blocked on the plugins instead of draining them in the background")
	}
	select {
	case <-canceled:
	default:
		t.Fatal("begin must cancel the plugin context so they stop taking new work")
	}

	select {
	case <-drain.Done():
		t.Fatal("Done fired while a plugin is still running")
	case <-time.After(50 * time.Millisecond):
	}

	wg.Done()
	select {
	case <-drain.Done():
	case <-time.After(2 * time.Second):
		t.Fatal("Done did not fire after the last plugin returned")
	}
}

func TestShutdownDrainDeadlineFiresWhenPluginsOverrunTheBudget(t *testing.T) {
	t.Parallel()

	drain := newShutdownDrain(30 * time.Millisecond)
	var wg sync.WaitGroup
	wg.Add(1) // never released: a plugin stuck in an in-flight sync
	defer wg.Done()

	drain.begin(func() {}, &wg)

	select {
	case <-drain.Deadline():
	case <-time.After(2 * time.Second):
		t.Fatal("deadline never fired; shutdown would hang forever")
	}
	select {
	case <-drain.Done():
		t.Fatal("Done must not fire while a plugin is still stuck")
	default:
	}
}

func TestShutdownDrainBeginIsIdempotent(t *testing.T) {
	t.Parallel()

	drain := newShutdownDrain(time.Minute)
	var cancels int
	cancel := func() { cancels++ }

	var wg sync.WaitGroup
	wg.Add(1)
	go func() {
		defer wg.Done()
		time.Sleep(20 * time.Millisecond)
	}()

	drain.begin(cancel, &wg)
	drain.begin(cancel, &wg) // a second Quit click must not close Done twice

	if cancels != 1 {
		t.Fatalf("cancel called %d times, want 1", cancels)
	}
	select {
	case <-drain.Done():
	case <-time.After(2 * time.Second):
		t.Fatal("Done did not fire after the plugin returned")
	}
}

func TestShutdownDrainUsesTheContextCancel(t *testing.T) {
	t.Parallel()

	ctx, cancel := context.WithCancel(context.Background())
	drain := newShutdownDrain(time.Minute)
	drain.begin(cancel, &sync.WaitGroup{})

	select {
	case <-ctx.Done():
	default:
		t.Fatal("the app context must be canceled so plugins stop taking new work")
	}
	select {
	case <-drain.Done():
	case <-time.After(2 * time.Second):
		t.Fatal("Done did not fire for an empty plugin set")
	}
}
