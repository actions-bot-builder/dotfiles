# Architecture

## Overview
OmniTray is a Go 1.27 workspace split into four modules: tray host (`omnitray`), shared contract (`omnitray-plugin-api`), rclone sync engine (`omnitray-rclone-plugin`), and orchestrator (`mytoolbox`). Built around unidirectional data flow, lock-free watcher snapshots, and VDOM-like menu reconciliation.

The system is designed around **unidirectional data flow**, **lock-free watcher snapshot reads**, and **repeatable menu rendering**. These choices reduce lock contention and unnecessary DBus menu replacement during frequent background updates.

## Module Boundaries
- `omnitray-plugin-api`: Plugin contract, menu items, actions, widget payloads, and lifecycle types.
- `omnitray`: Tray host managing DBus SNI, notifications, and FIFO IPC.
- `omnitray-rclone-plugin`: Rclone subprocess orchestration, file tracking, state caching, and sync queues.
- `mytoolbox`: Composition layer loading YAML config, peer-to-peer UDP LAN sync, and mounting plugins.

## System Context & IPC
- KDE Plasma / SNI: DBus for tray menus and notifications.
- KDE Dolphin: Atomic JSON state (`dolphin_roots.json`, `dolphin_pending_state.json`) in `XDG_CACHE_HOME` for overlay emblems and share-link capabilities; public-link records in the user's configured shared repository under `rclone-links/`. The plugin exports those records as widget data so the MyToolbox plasmoid shows every share. A successful sync sweeps that remote's records and deletes the ones whose share URL answers 404/410 (`links.Sweep`), so revoking a link in the provider's web UI also drops the Dolphin emblem.
- Peer-to-Peer UDP (Port 18080): Best-effort LAN broadcast after successful sync triggers peer syncs.
- Master election UDP (Port 18087): Claims from every machine on the link, ranked by `libs/go-common/election`; the winner is the only node running elected work such as Telegram delivery.
- Shell Scripts (FIFO): `/dev/shm/omnitray.fifo` triggers immediate UI reconciliation from CLI.

## State Management & UI Flow
1. State Mutations: Processed in dedicated plugin `Run()` goroutines.
2. Notification: Invoke `NotifyUpdate()` (via embedded `pluginapi.BasePlugin`) to queue host refreshes.
3. Menu Rendering: `MenuItems()` acquires a read-lock and returns fresh `[]pluginapi.MenuItem` with stable `Key` fields.
4. VDOM Reconciliation: `omnitray/reconcile.go` diffs menus by `Key`. Structural changes allocate new DBus IDs; property changes retain IDs to prevent collapsing open submenus in KDE Plasma.

## Concurrency & Platform Strategy
- Subprocesses serialized via typed command channels (`CmdBisync`, `CmdAbout`, `CmdLsjson`).
- Atomic snapshots (`atomic.Pointer`) allow lock-free UI reads against busy worker threads.
- Graceful shutdown waits up to the plugin budget (`ShutdownBudget`).
- Config in `XDG_CONFIG_HOME`, caches in `XDG_CACHE_HOME`/`XDG_DATA_HOME`, volatile state in `/dev/shm`.
- Linux-only target: systemd user services, Wayland clipboard and terminal launching, D-Bus tray, `/dev/shm` IPC.
