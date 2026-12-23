// Tracks background job outcomes for the health endpoint.

package watchlist

import (
	"context"
	"errors"
	"fmt"
	"sort"
	"strings"
	"time"
)

// backgroundJob names a periodic job so clients can identify a failed provider.
type backgroundJob string

const (
	jobCalendar            backgroundJob = "calendar"
	jobTVMaze              backgroundJob = "tvmaze"
	jobAniList             backgroundJob = "anilist"
	jobWatchOrderCounts    backgroundJob = "watch-order-counts"
	jobLocalAvailability   backgroundJob = "local-availability"
	jobLocalWatchHistory   backgroundJob = "local-watch-history"
	jobJournalReplay       backgroundJob = "journal-replay"
	jobSnapshotIntegrity   backgroundJob = "snapshot-integrity"
	jobMetadataIntegrity   backgroundJob = "metadata-integrity"
	jobLocalStateIntegrity backgroundJob = "local-state-integrity"
	jobPatchRecovery       backgroundJob = "patch-recovery"

	// Provider failures are retried by the next cycle. A data-integrity failure
	// is visible immediately because another pass cannot make the lost data safe.
	persistentBackgroundFailureThreshold = 2
)

// backgroundJobs is the stable set of jobs reported by the health endpoint.
var backgroundJobs = []backgroundJob{
	jobCalendar,
	jobTVMaze,
	jobAniList,
	jobWatchOrderCounts,
	jobLocalAvailability,
	jobLocalWatchHistory,
}

func failsImmediately(job backgroundJob) bool {
	switch job {
	case jobWatchOrderCounts, jobLocalAvailability, jobLocalWatchHistory, jobJournalReplay,
		jobSnapshotIntegrity, jobMetadataIntegrity, jobLocalStateIntegrity,
		jobPatchRecovery:
		return true
	default:
		return false
	}
}

// backgroundJobState records the last non-transient failure and enough history
// to distinguish a one-off from a provider that keeps failing.
type backgroundJobState struct {
	message             string
	consecutiveFailures int
	failingSince        time.Time
}

type backgroundHealthStatus struct {
	Name                backgroundJob
	Status              backgroundStatus
	Message             string
	ConsecutiveFailures int
	FailingSince        *time.Time
}

// errProviderTransient marks a provider failure that is retried next pass (a
// rate limit, a 5xx, a network blip).
var errProviderTransient = errors.New("transient provider failure")

// isBenignBackgroundError reports whether a failure says nothing about the
// daemon being broken: cancellations, a deferred publish, a provider asking to
// back off, or a title AniList does not have.
func isBenignBackgroundError(err error) bool {
	return err == nil ||
		errors.Is(err, context.Canceled) ||
		errors.Is(err, context.DeadlineExceeded) ||
		errors.Is(err, ErrCalendarPublishDeferred) ||
		errors.Is(err, ErrAniListRateLimited) ||
		errors.Is(err, errProviderTransient) ||
		errors.Is(err, errAniListTitleMissing)
}

type backgroundHealth struct {
	mu   watchlistMutex
	jobs map[backgroundJob]backgroundJobState
}

func (h *backgroundHealth) succeed(job backgroundJob) bool {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.jobs == nil {
		h.jobs = make(map[backgroundJob]backgroundJobState)
	}
	state := h.jobs[job]
	changed := state.consecutiveFailures > 0 || state.message != ""
	state.message = ""
	state.consecutiveFailures = 0
	state.failingSince = time.Time{}
	h.jobs[job] = state
	return changed
}

// fail records a non-transient failure and how many passes in a row it has
// persisted. Both methods report whether the visible health state changed; the API reads the snapshot instead.
func (h *backgroundHealth) fail(job backgroundJob, err error) bool {
	if isBenignBackgroundError(err) {
		return false
	}
	message := strings.TrimSpace(err.Error())
	now := time.Now().UTC()
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.jobs == nil {
		h.jobs = make(map[backgroundJob]backgroundJobState)
	}
	state := h.jobs[job]
	changed := state.message != message || state.consecutiveFailures == 0
	state.message = message
	state.consecutiveFailures++
	if state.consecutiveFailures == 1 {
		state.failingSince = now
	}
	h.jobs[job] = state
	return changed
}

func (h *backgroundHealth) warning() bool {
	h.mu.Lock()
	defer h.mu.Unlock()
	for _, state := range h.jobs {
		if state.consecutiveFailures > 0 {
			return true
		}
	}
	return false
}

func (h *backgroundHealth) summary() string {
	h.mu.Lock()
	defer h.mu.Unlock()
	if len(h.jobs) == 0 {
		return ""
	}
	jobs := make([]string, 0, len(h.jobs))
	for job, state := range h.jobs {
		if state.consecutiveFailures > 0 {
			jobs = append(jobs, fmt.Sprintf("%s: %s", job, singleLine(state.message)))
		}
	}
	sort.Strings(jobs)
	return strings.Join(jobs, "; ")
}

// snapshot is the health endpoint's view of every known job. A job that has
// not run yet is reported as ok; data-integrity jobs fail immediately, while
// provider jobs surface after repeated failures.
func (h *backgroundHealth) snapshot() []backgroundHealthStatus {
	h.mu.Lock()
	defer h.mu.Unlock()
	statuses := make([]backgroundHealthStatus, 0, len(backgroundJobs)+len(h.jobs))
	seen := make(map[backgroundJob]bool, len(backgroundJobs))
	add := func(job backgroundJob, state backgroundJobState) {
		status := backgroundStatusOK
		switch {
		case state.consecutiveFailures > 0 && (failsImmediately(job) ||
			state.consecutiveFailures >= persistentBackgroundFailureThreshold):
			status = backgroundStatusFailing
		case state.consecutiveFailures > 0:
			status = backgroundStatusRetrying
		}
		var failingSince *time.Time
		if !state.failingSince.IsZero() {
			since := state.failingSince
			failingSince = &since
		}
		statuses = append(statuses, backgroundHealthStatus{
			Name:                job,
			Status:              status,
			Message:             state.message,
			ConsecutiveFailures: state.consecutiveFailures,
			FailingSince:        failingSince,
		})
	}
	for _, job := range backgroundJobs {
		add(job, h.jobs[job])
		seen[job] = true
	}
	var extra []backgroundJob
	for job := range h.jobs {
		if !seen[job] {
			extra = append(extra, job)
		}
	}
	sort.Slice(extra, func(i, j int) bool { return extra[i] < extra[j] })
	for _, job := range extra {
		add(job, h.jobs[job])
	}
	return statuses
}

func singleLine(text string) string {
	return strings.Join(strings.Fields(strings.TrimSpace(text)), " ")
}
