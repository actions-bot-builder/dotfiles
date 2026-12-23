// Daemon-wide tracking of in-flight background jobs, so shutdown can drain
// them and a job started after shutdown began is refused. The calendar, the
// related-title refresh, the metadata refresh and maintenance all share it.

package watchlist

import (
	"time"
)

var (
	watchlistBackgroundJobsMu      watchlistMutex
	watchlistBackgroundJobsRunning int
	watchlistBackgroundJobsIdle    = closedWatchlistJobsChannel()
	watchlistBackgroundJobsClosing bool
)

func closedWatchlistJobsChannel() chan struct{} {
	ch := make(chan struct{})
	close(ch)
	return ch
}

func startWatchlistBackgroundJob() bool {
	watchlistBackgroundJobsMu.Lock()
	defer watchlistBackgroundJobsMu.Unlock()
	if watchlistBackgroundJobsClosing {
		return false
	}
	if watchlistBackgroundJobsRunning == 0 {
		watchlistBackgroundJobsIdle = make(chan struct{})
	}
	watchlistBackgroundJobsRunning++
	return true
}

func finishWatchlistBackgroundJob() {
	watchlistBackgroundJobsMu.Lock()
	defer watchlistBackgroundJobsMu.Unlock()
	watchlistBackgroundJobsRunning--
	if watchlistBackgroundJobsRunning == 0 {
		close(watchlistBackgroundJobsIdle)
	}
}

func resetWatchlistBackgroundJobTracking() {
	watchlistBackgroundJobsMu.Lock()
	watchlistBackgroundJobsClosing = false
	watchlistBackgroundJobsMu.Unlock()
}

func waitForWatchlistBackgroundJobs() {
	for {
		watchlistBackgroundJobsMu.Lock()
		running := watchlistBackgroundJobsRunning
		idle := watchlistBackgroundJobsIdle
		watchlistBackgroundJobsMu.Unlock()
		if running == 0 {
			return
		}
		<-idle
	}
}

// waitForWatchlistBackgroundJobsUntil blocks new jobs and drains running ones;
// returns false if the deadline elapses first.
func waitForWatchlistBackgroundJobsUntil(deadline time.Time) bool {
	watchlistBackgroundJobsMu.Lock()
	watchlistBackgroundJobsClosing = true
	running := watchlistBackgroundJobsRunning
	idle := watchlistBackgroundJobsIdle
	watchlistBackgroundJobsMu.Unlock()

	if running == 0 {
		return true
	}

	remaining := time.Until(deadline)
	if remaining <= 0 {
		return false
	}

	timer := time.NewTimer(remaining)
	defer timer.Stop()
	select {
	case <-idle:
		return true
	case <-timer.C:
		return false
	}
}
