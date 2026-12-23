// Coordinates plugin shutdown draining with a deadline.

package omnitray

import (
	"context"
	"sync"
	"time"
)

// shutdownDrain sequences plugin shutdown without blocking the caller's event
// loop. begin cancels the plugins so they stop taking new work and finish what
// they already started (an rclone bisync can run for minutes on a slow remote);
// the caller keeps servicing the tray meanwhile and stops when Done fires or the
// budget elapses.
type shutdownDrain struct {
	budget   time.Duration
	done     chan struct{}
	deadline <-chan time.Time
	once     sync.Once
}

func newShutdownDrain(budget time.Duration) *shutdownDrain {
	return &shutdownDrain{budget: budget}
}

// begin cancels the plugin context and starts waiting for the plugins in the
// background. Repeated calls are no-ops, so clicking Quit again while the drain
// runs cannot start a second one or close the channel twice.
func (d *shutdownDrain) begin(cancel context.CancelFunc, wg *sync.WaitGroup) {
	d.once.Do(func() {
		cancel()
		d.done = make(chan struct{})
		d.deadline = time.After(d.budget)
		go func() {
			wg.Wait()
			close(d.done)
		}()
	})
}

// Done is closed once every plugin returned. It is nil until begin, which the
// event loop relies on to keep the select from firing before shutdown starts.
func (d *shutdownDrain) Done() <-chan struct{} { return d.done }

// Deadline fires once the shutdown budget elapsed. Nil until begin.
func (d *shutdownDrain) Deadline() <-chan time.Time { return d.deadline }

// Begun reports whether the drain started.
func (d *shutdownDrain) Begun() bool { return d.done != nil }
