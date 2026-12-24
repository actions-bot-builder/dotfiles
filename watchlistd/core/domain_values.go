// Small domain enums and status values shared across packages.

package core

type MediaStatus string

type backgroundStatus string

type DaemonStatus string

// posterStatusClearValue is the API command that removes a host-local choice.
const PosterStatusClearValue = "none"

const (
	MediaStatusRunning  MediaStatus = "Running"
	MediaStatusEnded    MediaStatus = "Ended"
	MediaStatusAiring   MediaStatus = "Airing"
	MediaStatusUpcoming MediaStatus = "Upcoming"

	BackgroundStatusOK       backgroundStatus = "ok"
	BackgroundStatusRetrying backgroundStatus = "retrying"
	BackgroundStatusFailing  backgroundStatus = "failing"
	BackgroundStatusDegraded backgroundStatus = "degraded"

	DaemonStatusRunning                        DaemonStatus = "Running"
	DaemonStatusMasterLeaseSyncPending         DaemonStatus = "Master (lease sync pending)"
	DaemonStatusElectionDegraded               DaemonStatus = "Election degraded"
	DaemonStatusElectionPendingLeaseSyncFailed DaemonStatus = "Election pending (lease sync unavailable)"
	DaemonStatusEventStoreUnavailable          DaemonStatus = "Event store unavailable"
	DaemonStatusFollowerLocalProcess           DaemonStatus = "Follower: local process"
	DaemonStatusElectionUnavailable            DaemonStatus = "Election unavailable"
	DaemonStatusMaster                         DaemonStatus = "Master"
	DaemonStatusMasterCandidate                DaemonStatus = "Master candidate"
)

func FollowerDaemonStatus(winner string) DaemonStatus {
	return DaemonStatus("Follower: " + winner)
}
