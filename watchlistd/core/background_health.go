// Tracks background job outcomes for the health endpoint.

package core

import (
	"context"
	"errors"
	"fmt"
	"sort"
	"strings"
	"time"
)

// backgroundJob names a periodic job so clients can identify a failed provider.
type BackgroundJob string

const (
	JobCalendar            BackgroundJob = "calendar"
	JobTVMaze              BackgroundJob = "tvmaze"
	JobAniList             BackgroundJob = "anilist"
	JobWatchOrderCounts    BackgroundJob = "watch-order-counts"
	JobLocalAvailability   BackgroundJob = "local-availability"
	JobLocalWatchHistory   BackgroundJob = "local-watch-history"
	JobJournalReplay       BackgroundJob = "journal-replay"
	JobSnapshotIntegrity   BackgroundJob = "snapshot-integrity"
	JobMetadataIntegrity   BackgroundJob = "metadata-integrity"
	JobLocalStateIntegrity BackgroundJob = "local-state-integrity"
	JobPatchRecovery       BackgroundJob = "patch-recovery"

	// Provider failures are retried by the next cycle. A data-integrity failure
	// is visible immediately because another pass cannot make the lost data safe.
	PersistentBackgroundFailureThreshold = 2
)

// backgroundJobs is the stable set of jobs reported by the health endpoint.
var BackgroundJobs = []BackgroundJob{
	JobCalendar,
	JobTVMaze,
	JobAniList,
	JobWatchOrderCounts,
	JobLocalAvailability,
	JobLocalWatchHistory,
}

func failsImmediately(job BackgroundJob) bool {
	switch job {
	case JobWatchOrderCounts, JobLocalAvailability, JobLocalWatchHistory, JobJournalReplay,
		JobSnapshotIntegrity, JobMetadataIntegrity, JobLocalStateIntegrity,
		JobPatchRecovery:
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

type BackgroundHealthStatus struct {
	Name                BackgroundJob
	Status              backgroundStatus
	Message             string
	ConsecutiveFailures int
	FailingSince        *time.Time
}

// errProviderTransient marks a provider failure that is retried next pass (a
// rate limit, a 5xx, a network blip).
var ErrProviderTransient = errors.New("transient provider failure")

// isBenignBackgroundError reports whether a failure says nothing about the
// daemon being broken: cancellations, a deferred publish, a provider asking to
// back off, or a title AniList does not have.
func IsBenignBackgroundError(err error) bool {
	return err == nil ||
		errors.Is(err, context.Canceled) ||
		errors.Is(err, context.DeadlineExceeded) ||
		errors.Is(err, ErrCalendarPublishDeferred) ||
		errors.Is(err, ErrAniListRateLimited) ||
		errors.Is(err, ErrProviderTransient) ||
		errors.Is(err, ErrAniListTitleMissing)
}

type BackgroundHealth struct {
	mu   WatchlistMutex
	jobs map[BackgroundJob]backgroundJobState
}

func (h *BackgroundHealth) Succeed(job BackgroundJob) bool {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.jobs == nil {
		h.jobs = make(map[BackgroundJob]backgroundJobState)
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
func (h *BackgroundHealth) Fail(job BackgroundJob, err error) bool {
	if IsBenignBackgroundError(err) {
		return false
	}
	message := strings.TrimSpace(err.Error())
	now := time.Now().UTC()
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.jobs == nil {
		h.jobs = make(map[BackgroundJob]backgroundJobState)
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

func (h *BackgroundHealth) Warning() bool {
	h.mu.Lock()
	defer h.mu.Unlock()
	for _, state := range h.jobs {
		if state.consecutiveFailures > 0 {
			return true
		}
	}
	return false
}

func (h *BackgroundHealth) Summary() string {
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
func (h *BackgroundHealth) Snapshot() []BackgroundHealthStatus {
	h.mu.Lock()
	defer h.mu.Unlock()
	statuses := make([]BackgroundHealthStatus, 0, len(BackgroundJobs)+len(h.jobs))
	seen := make(map[BackgroundJob]bool, len(BackgroundJobs))
	add := func(job BackgroundJob, state backgroundJobState) {
		status := BackgroundStatusOK
		switch {
		case state.consecutiveFailures > 0 && (failsImmediately(job) ||
			state.consecutiveFailures >= PersistentBackgroundFailureThreshold):
			status = BackgroundStatusFailing
		case state.consecutiveFailures > 0:
			status = BackgroundStatusRetrying
		}
		var failingSince *time.Time
		if !state.failingSince.IsZero() {
			since := state.failingSince
			failingSince = &since
		}
		statuses = append(statuses, BackgroundHealthStatus{
			Name:                job,
			Status:              status,
			Message:             state.message,
			ConsecutiveFailures: state.consecutiveFailures,
			FailingSince:        failingSince,
		})
	}
	for _, job := range BackgroundJobs {
		add(job, h.jobs[job])
		seen[job] = true
	}
	var extra []BackgroundJob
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
