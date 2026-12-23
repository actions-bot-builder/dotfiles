// Small domain enums and status values shared across packages.

package watchlist

type mediaStatus string

type backgroundStatus string

type daemonStatus string

// posterStatusClearValue is the API command that removes a host-local choice.
const posterStatusClearValue = "none"

const (
	mediaStatusRunning  mediaStatus = "Running"
	mediaStatusEnded    mediaStatus = "Ended"
	mediaStatusAiring   mediaStatus = "Airing"
	mediaStatusUpcoming mediaStatus = "Upcoming"

	backgroundStatusOK       backgroundStatus = "ok"
	backgroundStatusRetrying backgroundStatus = "retrying"
	backgroundStatusFailing  backgroundStatus = "failing"
	backgroundStatusDegraded backgroundStatus = "degraded"

	daemonStatusRunning                        daemonStatus = "Running"
	daemonStatusMasterLeaseSyncPending         daemonStatus = "Master (lease sync pending)"
	daemonStatusElectionDegraded               daemonStatus = "Election degraded"
	daemonStatusElectionPendingLeaseSyncFailed daemonStatus = "Election pending (lease sync unavailable)"
	daemonStatusEventStoreUnavailable          daemonStatus = "Event store unavailable"
	daemonStatusFollowerLocalProcess           daemonStatus = "Follower: local process"
	daemonStatusElectionUnavailable            daemonStatus = "Election unavailable"
	daemonStatusMaster                         daemonStatus = "Master"
	daemonStatusMasterCandidate                daemonStatus = "Master candidate"
)

func followerDaemonStatus(winner string) daemonStatus {
	return daemonStatus("Follower: " + winner)
}
