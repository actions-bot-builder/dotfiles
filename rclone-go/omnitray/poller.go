// Periodic polling scheduler with pause and self-heal controls.

package omnitray

import (
	"context"
	"log/slog"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"time"
)

// Standard status strings emitted by [Poller].
const (
	PollerStatusDisabled     = "Disabled"
	PollerStatusInitializing = "Initializing..."
	PollerStatusOK           = "OK"
)

type PollerConfig[T any] struct {
	Name             string
	GetMarkerFile    func() string
	Interval         time.Duration
	GetInterval      func() time.Duration
	IsConfigEnabled  func() bool
	OnInit           func()
	OnCheck          func(ctx context.Context)
	OnDisable        func()
	SelfHealInterval time.Duration
	OnSelfHeal       func(ctx context.Context)
}

// Poller coordinates status emission, background polling, self-heal tickers,
// and marker-file-based enable/disable toggling.
type Poller[T any] struct {
	cfg PollerConfig[T]

	mu            sync.RWMutex
	currentStatus string
	lastCheckTime *time.Time
	data          T

	isChecking atomic.Bool
	StatusCh   chan struct{}

	// wakeCh re-evaluates the marker file as soon as the tray menu toggles the
	// poller, instead of waiting for the next poll tick.
	wakeCh chan struct{}
}

func NewPoller[T any](cfg PollerConfig[T]) *Poller[T] {
	return &Poller[T]{
		cfg:      cfg,
		StatusCh: make(chan struct{}, 1),
		wakeCh:   make(chan struct{}, 1),
	}
}

func (p *Poller[T]) markerFile() string {
	if p.cfg.GetMarkerFile != nil {
		return p.cfg.GetMarkerFile()
	}
	return ""
}

func (p *Poller[T]) Enabled() bool {
	marker := p.markerFile()
	if marker == "" {
		return false
	}
	_, err := os.Stat(marker)
	return err == nil
}

func (p *Poller[T]) CurrentStatus() string {
	p.mu.RLock()
	defer p.mu.RUnlock()
	return p.currentStatus
}

func (p *Poller[T]) LastCheckTime() *time.Time {
	p.mu.RLock()
	defer p.mu.RUnlock()
	return p.lastCheckTime
}

// EmitStatus records status and last check time, sending a non-blocking coalesced ping on StatusCh.
func (p *Poller[T]) EmitStatus(status string, lastCheck *time.Time) {
	p.mu.Lock()
	p.currentStatus = status
	p.lastCheckTime = lastCheck
	p.mu.Unlock()

	Signal(p.StatusCh)
}

func (p *Poller[T]) Data() T {
	p.mu.RLock()
	defer p.mu.RUnlock()
	return p.data
}

func (p *Poller[T]) SetData(data T) {
	p.mu.Lock()
	p.data = data
	p.mu.Unlock()
}

func (p *Poller[T]) StartCheck() bool {
	return p.isChecking.CompareAndSwap(false, true)
}

func (p *Poller[T]) FinishCheck() {
	p.isChecking.Store(false)
}

func (p *Poller[T]) IsChecking() bool {
	return p.isChecking.Load()
}

func (p *Poller[T]) Toggle(ctx context.Context) {
	if p.Enabled() {
		marker := p.markerFile()
		if marker != "" {
			if err := os.Remove(marker); err != nil && !os.IsNotExist(err) {
				slog.Warn("Poller: failed to remove marker file", "name", p.cfg.Name, "path", marker, "error", err)
			}
		}
		if p.cfg.OnDisable != nil {
			p.cfg.OnDisable()
		}
		slog.Debug("Poller: Disabled", "name", p.cfg.Name)
		p.EmitStatus(PollerStatusDisabled, nil)
		Signal(p.wakeCh)
	} else {
		marker := p.markerFile()
		if marker != "" {
			parent := filepath.Dir(marker)
			if err := os.MkdirAll(parent, 0o750); err != nil {
				slog.Error("Poller: failed to create marker directory", "name", p.cfg.Name, "path", parent, "error", err)
				return
			}
			if err := os.WriteFile(marker, []byte{}, 0o600); err != nil {
				slog.Error("Poller: failed to create marker file", "name", p.cfg.Name, "path", marker, "error", err)
				return
			}
		}
		slog.Debug("Poller: Enabled", "name", p.cfg.Name)
		p.EmitStatus(PollerStatusInitializing, nil)
		if p.cfg.OnCheck != nil {
			p.cfg.OnCheck(ctx)
		}
		Signal(p.wakeCh)
	}
}

func (p *Poller[T]) interval() time.Duration {
	if p.cfg.GetInterval != nil {
		if d := p.cfg.GetInterval(); d > 0 {
			return d
		}
	}
	if p.cfg.Interval > 0 {
		return p.cfg.Interval
	}
	return 600 * time.Second
}

func (p *Poller[T]) Run(ctx context.Context) {
	if p.cfg.IsConfigEnabled != nil && !p.cfg.IsConfigEnabled() {
		slog.Info("Poller disabled in config", "name", p.cfg.Name)
		p.EmitStatus(PollerStatusDisabled, nil)
		<-ctx.Done()
		return
	}

	if p.cfg.OnInit != nil {
		p.cfg.OnInit()
	}

	enabled := p.Enabled()
	if enabled {
		p.EmitStatus(PollerStatusInitializing, nil)
		if p.cfg.OnCheck != nil {
			p.cfg.OnCheck(ctx)
		}
	} else {
		p.EmitStatus(PollerStatusDisabled, nil)
	}

	pollTicker := time.NewTicker(p.interval())
	defer pollTicker.Stop()

	var selfHealTicker *time.Ticker
	var selfHealC <-chan time.Time
	if p.cfg.SelfHealInterval > 0 && p.cfg.OnSelfHeal != nil {
		selfHealTicker = time.NewTicker(p.cfg.SelfHealInterval)
		defer selfHealTicker.Stop()
		if enabled {
			selfHealC = selfHealTicker.C
		} else {
			// A disabled poller has nothing to heal. Parking the ticker drops one
			// wake-up per self-heal interval from an idle app; the poll tick below
			// re-arms it as soon as the marker file appears.
			selfHealTicker.Stop()
		}
	}

	setEnabled := func(now bool) {
		if now == enabled {
			return
		}
		enabled = now
		if !now && p.CurrentStatus() != PollerStatusDisabled {
			if p.cfg.OnDisable != nil {
				p.cfg.OnDisable()
			}
			p.EmitStatus(PollerStatusDisabled, nil)
		}
		if selfHealTicker == nil {
			return
		}
		if enabled {
			selfHealTicker.Reset(p.cfg.SelfHealInterval)
			selfHealC = selfHealTicker.C
			return
		}
		selfHealTicker.Stop()
		selfHealC = nil
	}

	for {
		select {
		case <-ctx.Done():
			return
		case <-p.wakeCh:
			setEnabled(p.Enabled())
		case <-pollTicker.C:
			nowEnabled := p.Enabled()
			setEnabled(nowEnabled)
			if nowEnabled && p.cfg.OnCheck != nil {
				p.cfg.OnCheck(ctx)
			}
		case <-selfHealC:
			if p.Enabled() && p.cfg.OnSelfHeal != nil {
				p.cfg.OnSelfHeal(ctx)
			}
		}
	}
}
