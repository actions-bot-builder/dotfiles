// Action identifiers dispatched by the rclone plugin menu.

package rclone

// Plugin action identifiers dispatched via [pluginapi.PluginAction].
const (
	ActionConnectAccount    = "connect_account"
	ActionApproveDeletes    = "approve_deletes"
	ActionFetchInfo         = "fetch_info"
	ActionFixLock           = "fix_lock"
	ActionFollowLog         = "follow_log"
	ActionForceStop         = "force_stop"
	ActionGenerateMarker    = "generate_marker"
	ActionOpenConfigBackups = "open_config_backups"
	ActionOpenLog           = "open_log"
	ActionPause             = "pause"
	ActionReconnect         = "reconnect"
	ActionResume            = "resume"
	ActionResync            = "resync"
	ActionTrigger           = "trigger"
	ActionTriggerAll        = "trigger_all"
	ActionViewLSJSON        = "view_lsjson"
)
