package omnitray

import (
	"context"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"testing"
	"testing/synctest"
	"time"
)

func TestPollerStatusEmission(t *testing.T) {
	p := NewPoller(PollerConfig[string]{Name: "Test"})

	var wg sync.WaitGroup
	for i := 0; i < 30; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			p.EmitStatus("Pending", nil)
		}()
	}
	wg.Wait()

	now := time.Now().UTC()
	p.EmitStatus(PollerStatusOK, &now)

	select {
	case <-p.StatusCh:
	default:
		t.Fatal("expected pending ping in StatusCh")
	}

	if got := p.CurrentStatus(); got != PollerStatusOK {
		t.Errorf("expected status 'OK', got %q", got)
	}
	if got := p.LastCheckTime(); got == nil || !got.Equal(now) {
		t.Errorf("expected lastCheckTime %v, got %v", now, got)
	}

	select {
	case <-p.StatusCh:
		t.Fatal("StatusCh should be empty after draining")
	default:
	}
}

func TestPollerParksSelfHealWhileDisabled(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		marker := filepath.Join(t.TempDir(), "marker")
		var markerReads, checks, heals atomic.Int32

		p := NewPoller(PollerConfig[string]{
			Name:             "TestIdle",
			GetMarkerFile:    func() string { markerReads.Add(1); return marker },
			Interval:         2 * time.Minute,
			SelfHealInterval: time.Minute,
			OnCheck:          func(context.Context) { checks.Add(1) },
			OnSelfHeal:       func(context.Context) { heals.Add(1) },
		})

		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan struct{})
		go func() {
			defer close(done)
			p.Run(ctx)
		}()
		// Stop the loop before the bubble ends even when an assertion fails, so
		// the failure reports the assertion rather than a lingering goroutine.
		defer func() {
			cancel()
			<-done
		}()
		synctest.Wait()

		time.Sleep(10 * time.Minute)
		synctest.Wait()

		if got := checks.Load(); got != 0 {
			t.Fatalf("disabled poller ran %d checks", got)
		}
		if got := heals.Load(); got != 0 {
			t.Fatalf("disabled poller ran %d self-heals", got)
		}
		// Startup plus one marker read per 2-minute poll tick. The 1-minute
		// self-heal ticker must stay parked: waking to read a marker that cannot
		// enable anything is the idle cost this guards against.
		if got := markerReads.Load(); got > 7 {
			t.Fatalf("disabled poller read the marker %d times in 10m, want <= 7", got)
		}

		if err := os.WriteFile(marker, nil, 0o600); err != nil {
			t.Fatalf("create marker: %v", err)
		}
		time.Sleep(2 * time.Minute)
		synctest.Wait()
		if got := checks.Load(); got == 0 {
			t.Fatal("expected checks to resume once the marker exists")
		}
	})
}

func TestPollerDisablesWhenMarkerRemovedExternally(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		marker := filepath.Join(t.TempDir(), "marker")
		if err := os.WriteFile(marker, nil, 0o600); err != nil {
			t.Fatalf("create marker: %v", err)
		}
		var checks, disables atomic.Int32
		p := NewPoller(PollerConfig[string]{
			Name:          "TestExternalDisable",
			GetMarkerFile: func() string { return marker },
			Interval:      time.Minute,
			OnCheck:       func(context.Context) { checks.Add(1) },
			OnDisable:     func() { disables.Add(1) },
		})
		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan struct{})
		go func() {
			defer close(done)
			p.Run(ctx)
		}()
		defer func() {
			cancel()
			<-done
		}()
		synctest.Wait()
		initialChecks := checks.Load()

		if err := os.Remove(marker); err != nil {
			t.Fatalf("remove marker: %v", err)
		}
		time.Sleep(time.Minute)
		synctest.Wait()

		if got := disables.Load(); got != 1 {
			t.Fatalf("OnDisable calls = %d, want 1", got)
		}
		if got := p.CurrentStatus(); got != PollerStatusDisabled {
			t.Fatalf("status = %q, want %q", got, PollerStatusDisabled)
		}
		if got := checks.Load(); got != initialChecks {
			t.Fatalf("checks after external disable = %d, want %d", got, initialChecks)
		}
	})
}

func TestPollerEnabledAndToggle(t *testing.T) {
	marker := filepath.Join(t.TempDir(), "marker")
	disabledCalled := false
	checkCalled := 0

	p := NewPoller(PollerConfig[string]{
		Name:          "TestToggle",
		GetMarkerFile: func() string { return marker },
		OnCheck: func(_ context.Context) {
			checkCalled++
		},
		OnDisable: func() {
			disabledCalled = true
		},
	})

	if p.Enabled() {
		t.Fatal("expected poller to be disabled initially")
	}

	p.Toggle(context.Background())
	if !p.Enabled() {
		t.Fatal("expected poller to be enabled after first toggle")
	}
	if checkCalled != 1 {
		t.Errorf("expected OnCheck called once, got %d", checkCalled)
	}

	p.Toggle(context.Background())
	if p.Enabled() {
		t.Fatal("expected poller to be disabled after second toggle")
	}
	if !disabledCalled {
		t.Fatal("expected OnDisable to be called when toggled off")
	}
	if p.CurrentStatus() != PollerStatusDisabled {
		t.Errorf("expected status %q, got %q", PollerStatusDisabled, p.CurrentStatus())
	}
}

func TestPollerRunLifecycle(t *testing.T) {
	marker := filepath.Join(t.TempDir(), "marker")
	if err := os.WriteFile(marker, []byte{}, 0o644); err != nil {
		t.Fatal(err)
	}

	var checks atomic.Int32
	var heals atomic.Int32
	initCalled := false

	p := NewPoller(PollerConfig[string]{
		Name:             "TestRun",
		GetMarkerFile:    func() string { return marker },
		Interval:         20 * time.Millisecond,
		SelfHealInterval: 20 * time.Millisecond,
		OnInit: func() {
			initCalled = true
		},
		OnCheck: func(_ context.Context) {
			checks.Add(1)
		},
		OnSelfHeal: func(_ context.Context) {
			heals.Add(1)
		},
	})

	ctx, cancel := context.WithTimeout(context.Background(), 100*time.Millisecond)
	defer cancel()

	p.Run(ctx)

	if !initCalled {
		t.Error("expected OnInit to be called")
	}
	if checks.Load() == 0 {
		t.Error("expected OnCheck to be called during Run")
	}
	if heals.Load() == 0 {
		t.Error("expected OnSelfHeal to be called during Run")
	}
}

func TestPollerCheckGuard(t *testing.T) {
	p := NewPoller(PollerConfig[string]{Name: "TestGuard"})
	if !p.StartCheck() {
		t.Fatal("first StartCheck should succeed")
	}
	if p.StartCheck() {
		t.Fatal("second StartCheck should fail while check is active")
	}
	if !p.IsChecking() {
		t.Fatal("IsChecking should be true")
	}
	p.FinishCheck()
	if p.IsChecking() {
		t.Fatal("IsChecking should be false after FinishCheck")
	}
	if !p.StartCheck() {
		t.Fatal("StartCheck should succeed again after FinishCheck")
	}
}
