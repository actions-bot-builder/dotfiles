// Package rclone implements the OmniTray plugin for rclone bisync management.
//
// [RclonePlugin] satisfies [pluginapi.TrayPlugin] and exposes per-remote
// bisync controls (trigger, pause, resume, resync, force-stop, fix-lock)
// via the tray menu. It delegates all sync orchestration to the
// [watcher.Watcher] and renders live status, sync history, and storage quota
// in dynamically-constructed submenus. Latest lsjson snapshots for all
// remotes are exposed through the PySide6 status overview window, which is
// loaded from disk on every launch so it can be edited without a rebuild.
package rclone
