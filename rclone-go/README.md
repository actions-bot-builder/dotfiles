# OmniTray Go Workspace

Go 1.27.5 workspace for the Linux OmniTray runtime and plugins.

## Modules
- `mytoolbox`: Tray app composing rclone, Twitch, Telegram filter, L4D2, dotfiles, and utility plugins.
- `omnitray`: Tray host runtime, menu reconciliation, notifications, and widget status.
- `omnitray-plugin-api`: Plugin interface, menu types, and action helpers.
- `omnitray-rclone-plugin`: Rclone bisync watcher, history/cache handling, and plugin.

The MyToolbox Plasma widget that renders this workspace's status lives in
`../plasmoids/com.user.mytoolbox-widget`. The Dolphin integration (overlay icons
and share-link actions) lives in `dolphin-omnitray-rclone-plugin`.
`make -C .. install-plasmoids` (via `scripts/setup_symlinks.py`) installs the widget
into the session and links the top-level `plasmoids/common-ui` to the shared QML module; the
`mytoolbox` component release also bundles this widget for the installer. The
Dolphin plugin has its own `make -C dolphin-omnitray-rclone-plugin install`.

MyToolbox `make install` writes local build provenance beside the installed
binary so the CommonUI installer can distinguish it from a published release.
The marker is outside the app; development builds run the same app logic as
the binary built from that source tree.

## Requirements
- Go 1.27.5+
- Dependencies: `pkg-config`, `libdbus-1-dev`, `libglib2.0-dev` (Debian/Ubuntu) or `pkgconf`, `dbus`, `glib2` (Arch).
- `rclone` for manual sync verification.

## Quick Start

Run these from `rclone-go/`:

```bash
make build
make test
make bench
make lint
make test-one MODULE=omnitray-rclone-plugin TEST=TestRunWaitsForWatcherOnShutdown
```

## Runtime Conventions
- Config and cache follow XDG; ephemeral state uses `/dev/shm`.
- Plugins honor context cancellation in `Run` and invoke update callbacks on state changes.
- Dynamic menu items use stable keys for non-disruptive VDOM reconciliation.
- Platform behavior is isolated behind build tags.

## Local rclone file history

File history is opt-in per synchronization root with `file_history.enabled`.
Its directory defaults to `<root>/.history`; set `file_history.directory` to
store it elsewhere. The path can be absolute or relative to the synchronization
root, and the directory is created when the watcher starts. A host override can
choose a machine-specific disk location:

```yaml
file_history:
  enabled: true
  retention: 7d
host_overrides:
  host-b:
    file_history:
      directory: /mnt/backup-drive/Music.history
```

History directories inside the synchronization root are excluded from rclone
bisync and watcher state. External directories need no rclone exclusion. Since
rclone processes `--include` and `--filter` rules in ways that can override a
plain exclusion, history-enabled roots reject include/filter/file-list options
and `--delete-excluded`; ordinary `--exclude` rules remain supported.

## Shared Internal Utilities

Common low-level operations are centralized so call sites stay short. This
section is the public API reference for those packages; their implementations
do not need to be included as LLM context when working on plugin code.

### `omnitray` file utilities (`omnitray/fsutil.go`)
- `WriteFileAtomic(path, data, perm)`: temp file in the same dir, fsync, rename over `path`, fsync dir; creates parent dirs.
- `WriteJSONFile(path, v, perm)`: `json.MarshalIndent(v, "", "  ")` + `WriteFileAtomic`.
- `ReadJSONFile(path, out)`: read + `json.Unmarshal` into `out`; returns the read error unchanged (use `os.IsNotExist`).
- `WriteFileDurable(path, data, perm)`: in-place write + fsync (no rename).
- `WriteFileExclusive(path, data, perm)`: O_EXCL write + fsync; returns an error wrapping `os.ErrExist` when the file exists (retry with a new name).
- `SyncDir(dir)`: fsync a directory entry.
- `UniquePath(dir, base, ext)`: allocate a not-yet-existing path, suffixing `-1`, `-2`, ... on collisions.
- `QuarantineFile(src, destDir, prefix, ext)`: rename `src` into `destDir` as `<prefix>-<UTC stamp>-<pid><ext>` and fsync both dirs; used to preserve corrupt state files.

### `libs/go-common/filelock`
Cross-process flock of `.watchlist.lock` inside state directories (Linux only; no-op releases elsewhere, so callers need no build tags).
- `Lock(dirs...)`: exclusive, EINTR-retrying flock on each dir in order; returns a release func that unlocks and closes in reverse order.
- `TryLock(dirs...)`: same, non-blocking (fails when any lock is held).

### `libs/go-common/httputil`
HTTP helpers shared by every plugin: always close the response body, map non-2xx to errors, decode JSON.
- `Get(ctx, client, url, ...opts) (body []byte, status int, err error)`.
- `GetJSON(ctx, client, url, out, ...opts) (status int, err error)`: `Get` + JSON decode into `out` (may be `nil`).
- `Do(client, req, ...opts) ([]byte, int, error)` / `DoJSON(client, req, out, ...opts) (int, error)`: same for pre-built requests (POST/PATCH bodies, custom headers).
- Options: `Header(k, v)`, `BearerAuth(token)`.
- Errors: non-2xx yields `*StatusError{StatusCode, Body}` (`Body` capped at 2 KiB); `status == 0` means the request never executed (build/network error).
- `Close(closer, msg, attrs...)`: close while logging a warning on failure.

### `libs/go-common/lanpeer`
UDP message transport shared by the tray app, the watchlist election and watchlistd's peer discovery. The payload format belongs to the caller.
- `Listen(port)` / `Port()` / `Close()`: bind every interface on one port (port 0 binds an ephemeral one).
- `Run(ctx, handle)`: read loop until ctx is cancelled or the bus is closed. The payload aliases the read buffer, so decode it in the handler.
- `Broadcast(payload)` / `SendTo(ip, port, payload)`: send to every LAN broadcast address, or to exactly one peer.

### `libs/go-common/election`
Which node of a small cluster is master. `watchlistd` and this app share the ranking; only the transport differs.
- `Decide(candidates, local, policy, now)`: ranks claims by priority then node ID, drops peers whose heartbeat went stale, and reports `Settled=false` while the winner is still inside its claim period.
- `NewLAN(cfg)` / `Run(ctx)` / `IsMaster()` / `Master()`: LAN transport on UDP 18087. Every node beacons its claim; a node that stops beaconing is replaced after the liveness window.

watchlistd feeds `Decide` from the lease files it shares through Git; the Telegram filter uses `NewLAN` directly.

### `libs/go-common/ghauth`
- `Token()`: GitHub token from `$GH_TOKEN` or `$GITHUB_TOKEN`, then `GH_TOKEN` in `DOTFILES_PRIVATE_REPO/.env`. The CommonUI Apps Installer supplies the repository path to generated launchers. It does not read the app-data checkout or invoke `gh`; basic single- or double-quoted dotenv values are supported.

### Backup plugin (`mytoolbox/backup`)
Watches configured files and copies each one to its destination when the comparison key changes.

### Telegram filter plugin (`mytoolbox/telegramfilter`)
Polls the public preview of each configured channel (`https://t.me/s/<channel>`) and can post keyword matches to a chat using credentials supplied in the user's runtime configuration. Queries are lists of substrings; a post matches when every substring of at least one query appears, case-insensitively.

Only one machine sends messages: the nodes elect a master over the LAN and every other machine stays on standby, so running the plugin on several PCs does not duplicate chat messages. The election is the same ranked-claim scheme `watchlistd` uses (`libs/go-common/election`), carried by UDP 18087 beacons: the node that already holds a live claim keeps mastership, simultaneous claims are broken by node ID, and a machine that disappears is replaced after about a minute. Participating nodes need compatible user-provided configuration. The plugin needs no Telegram account, MTProto session, or channel membership.

```yaml
telegram:
  bot_token: "<bot-token>"
  chat_id: "-123456789"
  filter:
    enabled: true
    polling_interval: 2m
    channels: [samplechannel, samplechanneltwo, examplechannel]
    queries:
      - ["Sample Game"]
```

`mytoolbox telegram-filter` prints the current matches without sending messages or updating state.

### RSS news plugin (`mytoolbox/rss`)
Polls the configured RSS/Atom feeds and keeps only the newest 60 items in
memory. The MyToolbox widget shows their titles newest-first below the rclone
remotes section, and the tray menu's **See RSS feed** action opens a `kdialog`
listing all retained items.

```yaml
rss:
  enabled: true
  polling_interval: 15m
  exclude_words: [muerto, víctima, fallecido, canari]
  highlight_words: [Andalucía, Córdoba, DGT, Hacienda]
  sources:
    - name: Example Feed
      url: https://example.com/feed.xml
    - https://example.org/atom.xml
```

`rss.enabled` defaults to true and the polling interval defaults to 15 minutes.
Each source can be a URL string or a mapping with `name` and `url`; a mapping
without `name` uses the feed title or host. `exclude_words` removes entries
whose titles contain any configured substring, case-insensitively;
each non-empty exclude string is matched literally as written, including
leading/trailing whitespace and symbols.
`highlight_words` marks matching widget titles with the warning accent. The
widget shows five rows at a time and scrolls through the retained list.

### Watcher state accessors (`omnitray-rclone-plugin/watcher`)
- `withRemoteState(localPath, fn)`: runs `fn(*RemoteState)` while holding the watcher write lock.
- `mutateDiskState(localPath, fn)`: read-modify-write of the persisted `RemoteDiskState` (no lock held).
- `emitStatusUpdate()`: recompute statuses, publish the snapshot, and signal the status channel.

## License
Apache License 2.0. See `LICENSE`.
