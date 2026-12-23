// Package lansync coordinates rclone bisync locks between machines on the same
// LAN over UDP broadcasts, so two hosts never run bisync against one remote at
// the same time.
package lansync
