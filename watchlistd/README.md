# watchlistd

Headless MyMedia backend. This Go module owns the API, storage, tests, and
[`cmd/watchlistd`](cmd/watchlistd) entrypoint. It listens on `127.0.0.1:8787`,
reads its settings from `DOTFILES_SYNC_REPO/config.yaml` when that file exists,
falling back to `~/.config/mytoolbox/config.yaml`, and stores its data in
`~/.config/mymedia`. It does not build or run MyToolbox.

Use `make -C watchlistd test` to run the backend tests. Pass `--config` to
use a different YAML file. Logs are available with
`journalctl --user -u watchlistd`.

## Configuration

The daemon reads `DOTFILES_SYNC_REPO/config.yaml` when configured and present;
otherwise it reads `~/.config/mytoolbox/config.yaml`. A minimal configuration:

```yaml
watchlist:
  # Shared git checkout used for master election/leases (prune-journal uses it too).
  # Defaults to ~/.local/share/watchlistd/leases.
  lease_repo_path: ~/.local/share/watchlistd/leases
  # Optional GitHub API repository URL used to compare the published contract revision.
  # When omitted it is derived from dotfiles_watcher.repo_path's origin remote (GitHub only).
  contract_repo_url: https://api.github.com/repos/your-account/your-repo
dotfiles_watcher:
  repo_path: ~/sync
```

`dotfiles_watcher.repo_path` is the selected checkout. Contract verification
checks its `watchlistd/contract.revision` marker (or the legacy
`apps/watchlistd/contract.revision` marker in a nested checkout) and, for a
clean `main` build, the contract revision at the latest published `watchlistd`
release tag resolved through `release-components.json` at `contract_repo_url`.
Unreleased `main` contract edits therefore do not block installed releases. If
`contract_repo_url` is empty and the checkout has no GitHub origin remote, the
origin comparison is skipped with a warning; the checkout marker check still
runs. A missing or unreachable marker or origin response fails open.

The daemon also checks `X-Contract-Revision` on mutating API requests: a
request stamped for a different contract is rejected with HTTP 426
`CONTRACT_MISMATCH` before validation or storage. Reads remain available, and
legacy clients that omit the header pass through.

OMDb synopsis and metadata lookups require an API key supplied by the user.
The CommonUI Apps Installer supplies `DOTFILES_PRIVATE_REPO` to generated app
launchers and the `watchlistd` user service; MyMedia and `watchlistd` read
`OMDB_API_KEY` from that repository's `.env` file. `watchlistd` also accepts the
key through its process environment, which takes precedence. The OMDb URL
remains a nonsecret setting in MyMedia's synced config and can also be
overridden with `OMDB_API_URL`. Secrets are never read from the synced config
or `DOTFILES_SYNC_REPO`. Without a configured key, OMDb lookups are unavailable.

`watchlist.lease_repo_path` must exist as a Git repository for master election
and lease publication. If it is absent or unreachable, election fails, the
daemon stays a follower, and write paths guarded by master publication are
refused until the lease repository is fixed; the daemon still starts and serves
read/status routes.

A copy of the `watchlistd` module alone does not build: `go.mod` has local
`replace` paths for the sibling modules `libs/go-common`,
`rclone-go/omnitray`, and `rclone-go/omnitray-plugin-api`. Build it from this
repository checkout, where those modules are present.

Install the binary and user service with `make -C watchlistd install`. The
target installs `watchlistd.service`, the shared `dotfiles-sync-gate` helper,
and reconciles the user service. The build consumes the checked-in generated Go
OpenAPI bindings (`api/gen.go`); regenerate them deliberately with
`make -C watchlistd generate-watchlist-api` when their inputs change.

`watchlistd` reads shared configuration/state from the same `dotfiles-sync`
checkout used on the user's other machines. The installed service runs
`dotfiles-sync-gate --app watchlistd` as `ExecStartPre`, and release launchers
use the same gate. It fails closed with the repository path and retry command
when the checkout is missing, unconfigured, locked, in conflict, or fails a
network/authentication sync; it never starts against stale data after a
timeout. Configure `DOTFILES_SYNC_REPO` (installer path or service drop-in) to
an existing absolute Git worktree with an upstream branch and non-interactive
credentials. Directly invoking the binary bypasses the service gate unless the
app-side hook described in `docs/dotfiles-sync-readiness.md` is implemented.

`make -C watchlistd install` writes local build provenance beside the installed binary so
the CommonUI installer can distinguish it from a published release. The marker
is outside the daemon; development builds run the same app logic as the binary
built from that source tree.

The orphaned-journal maintenance command now lives at
`watchlistd prune-journal --node <node>`.

## Protected media folders

`watchlistd` can protect media folders with a FUSE pass-through filesystem so
ordinary deletion, recursive deletion, directory renames and hard-link creation
return `EPERM` regardless of which application attempts them. Protection is
enabled for folders listed in the same MPV marker files the Dolphin overlay
reads (`~/.config/mymedia/marked_folders.json`,
`~/.local/share/mpv-browser/marked_folders.json`, and
`~/.local/share/mymedia/marked_folders.json`), and folders can also be protected
manually.

```yaml
protection:
  # Case-sensitive suffix of qBittorrent incomplete files. Defaults to ".!qB".
  temp_suffix: ".!qB"
```

qBittorrent can delete incomplete files ending in the configured suffix and
rename them to a non-existent completion name. Ordinary media files, subtitle
files and directories remain deletion-protected. Rename exchanges and renames
over an existing destination are denied. Markers are sticky: removing or
rewriting a marker does not unprotect a folder; use the Unprotect action or
`omnitray-protectctl unprotect <folder>`. Nested marker folders inherit an
ancestor's protection and become their own mount when the ancestor is
unprotected.

Marker entries that do not currently exist as ordinary directories are ignored
for FUSE protection; a later reconciliation protects them once they appear.
Folders that are Btrfs subvolumes are supported while they are not separate
mountpoints; their subvolume identity and contents are preserved across
protect/unprotect. If an existing protection record's drive is missing during
reconciliation, it reports `FAILED` and the daemon is degraded until the drive
and hidden backing return, then recovers on reconciliation.

The daemon stores protection state in a versioned registry under
`$XDG_STATE_HOME/watchlistd/protected-folders.json` (`data_revision: 1`) and
keeps each backing tree in a hidden `0700` sibling directory
`.omnitray-protected/<uuid>/backing` on the same filesystem. The original path
is a FUSE mountpoint while protected. This is a fail-closed unprivileged user
service design: stopping or crashing the daemon unmounts FUSE and leaves the
data out of view under the hidden backing directory instead of exposing it; a
restart or reboot verifies the mount and restores protection. Active processes
with open handles inside a folder defer live activation until the folder is
quiescent (`RECOVERY_PENDING`). The service runs as the desktop user because
it mounts without root; unlike a root system service, the same UID can still
reach the hidden backing directory and root can unmount FUSE. It needs
`fusermount3` (`fuse3` on Arch/CachyOS) and `/dev/fuse`. A degraded or failed
mount never silently reports the folder as protected.

Use `omnitray-protectctl` (installed beside `watchlistd`) or the loopback-only
`/api/protection/*` routes for control and recovery:

```sh
omnitray-protectctl status
omnitray-protectctl list
omnitray-protectctl check /mount/linux-data/torrents
omnitray-protectctl protect /path/to/media
omnitray-protectctl unprotect /path/to/media
omnitray-protectctl recover
omnitray-protectctl delete --confirm /path/to/protected/file
```

Confirmed deletion validates every selected path against verified protected
folders before deleting anything, removes only those backing entries, and
never disables protection for the folder. It runs directly inside the daemon
from the native CLI/context-menu confirmation rather than through a per-process
FUSE deletion grant; like the daemon's other loopback maintenance routes, the
`/api/protection/*` endpoints have no additional user authentication. The HTTP
routes are
`GET /api/protection/status`, `GET /api/protection/folders`,
`GET /api/protection/check?path=`, and `POST /api/protection/{protect,unprotect,recover,delete}`.
The Dolphin context-menu plugin uses `omnitray-protectctl` for status and
operations.

Because protected media remains readable, an application-initiated
cross-filesystem move (for example qBittorrent moving a completed torrent) can
write a copy outside the protected folder; the protected source remains in
place because deletion and ordinary rename stay denied. To run the isolated
real-qBittorrent lifecycle integration test (requires `qbittorrent`, `Xvfb`,
`python3-libtorrent`, `python3-requests`, and `ip`/`tc` from iproute2):

```sh
make -C watchlistd build
python3 watchlistd/protection/integration/qbittorrent_lifecycle.py
```

The Btrfs subvolume test runs when `TMPDIR` is on Btrfs and `btrfs` is
installed; the external-drive outage/recovery test runs on any filesystem and
can be exercised on ext4 with a `TMPDIR` on that drive.

## Hidden titles

The IMDb userscript hides titles through `POST /api/hidden/{id}`, unhides
them through `DELETE /api/hidden/{id}`, and reads them from `GET /api/hidden`.
The daemon saves the IDs as a JSON array in `~/.config/mymedia/hidden.json`.
Hiding affects IMDb display independently of watchlist membership and ignore
status. The userscript imports its existing browser-local hidden list when
these routes are available.

## LAN media serving

Nothing names a machine. Each daemon broadcasts an announcement over UDP
port 18085 and hears the others, so a peer's address is taken from the packet
that arrived, never from configuration. MyMedia's **Serve from peers** switch
sends a start/stop request over the same port, and the peer that receives it
reports the TCP port it bound in its next announcement.

Firewalling therefore only needs to admit the LAN, not the LAN's members. If
UFW is enabled, allow UDP 18085 and TCP 18086 from the local subnet that should
reach this daemon. Replace `192.168.1.0/24` with the appropriate LAN range:

```sh
sudo ufw allow from 192.168.1.0/24 to any port 18085 proto udp
sudo ufw allow from 192.168.1.0/24 to any port 18086 proto tcp
```

UFW is optional: without it the daemon still serves, and the ports are simply
already reachable.

These are the default ports. If the media server reports an ephemeral port
because 18086 is busy, free the configured port and toggle serving again. The
server exposes the media inventory and files without authentication, which is
why the rules stay scoped to the LAN.

A successful `POST /api/lan/serving` confirms that the local daemon accepted
the request. Check `curl http://127.0.0.1:8787/api/lan/peers` on the requesting
machine for the host's address, port, and `"serving": true`. If the host logs
that its media server started but is missing from this list, check the
requesting machine's firewall logs for dropped UDP packets on port 18085.

## Building from the checkout

`watchlistd/go.mod` uses `replace` directives pointing at the repository's
sibling modules (`../libs/go-common`, `../rclone-go/omnitray`,
`../rclone-go/omnitray-plugin-api`). Build from this checkout; `go list ./...`
fails if only `watchlistd` is copied elsewhere.

## Torrent streaming

The daemon embeds [`anacrolix/torrent`](https://github.com/anacrolix/torrent), so
mymedia no longer starts or talks to a TorrServer process. Pieces live in a
shared in-memory piece cache (`WATCHLISTD_TORRENT_CACHE_MB`, default 128 MB)
that evicts older completed pieces toward its byte budget. Recently used pieces
are briefly protected, so this is not a hard moment-to-moment memory ceiling.
Media pieces are not written to disk, so streaming does not write the video data
to the SSD. The cache budget covers piece bytes, not total process memory:
torrent metadata and per-piece indexes also use memory, and active torrent
handles are not covered by the idle-handle cap. About twenty seconds after the
last reader closes, the stream's pieces are released while its torrent stays
registered, so its file list keeps working and another episode can download
again. The idle path asks Go to release unused heap; process RSS depends on other
live allocations and may not return to a fixed baseline. An unused torrent is
removed after two hours;
at most eight idle torrent handles are retained, with the least-recently-used
dropped first. Active streams are never removed by this idle cap. When no Go
memory limit is already set, watchlistd sets one to the cache size plus 96 MiB.
That runtime limit is not a cap on process RSS.

Torrent metadata and search routes are defined in `openapi.yaml`. The binary
stream routes stay manual because they use `http.ServeContent` for byte ranges:

```
GET /api/torrents/{hash}/stream/{id}
GET /api/torrents/{hash}/stream/{id}/{name...}
```

The stream accepts HTTP byte ranges and uses 1-based file ids. Metadata is
polled through the status endpoint; file stats remain empty until metadata
arrives. Add returns as soon as the torrent is registered. Route tests exercise
both full-file and partial-content responses through the manual stream routes.

Every added torrent is merged with the public tracker list TorrServer uses
(`ngosang/trackerslist`'s `trackers_best_ip.txt`), so a magnet without trackers
still finds peers. The list is cached for a day under `~/.cache/mymedia/` and
refreshed in the background; `WATCHLISTD_TRACKERS_URL` overrides it.

## Torrent search

The daemon searches four engines in parallel:

- **The Pirate Bay** (`apibay.org` JSON) and **Nyaa** (`nyaa.si` RSS) need no
  configuration and work when a tracker mirror is blocked by the ISP.
- **Jackett** uses its Torznab API across every configured indexer. The URL
  comes from mymedia's synced `config.json` (`jackett_url`, written by the
  Streaming settings tab) or `WATCHLISTD_JACKETT_URL`. Its API key is stored as
  `WATCHLISTD_JACKETT_API_KEY` in the private repo `.env` described above, or
  supplied through the same-named process environment variable. The key is not
  read from synced config or `DOTFILES_SYNC_REPO`.
- **Rutor** scrapes its HTML search page; `rutor_url` selects the mirror.
	`WATCHLISTD_RUTOR_URL` overrides it, and setting that environment variable to
	 an empty value disables Rutor.

Each result carries a magnet, an infohash or a `.torrent` URL that the client
can send straight back to `POST /api/torrents`. A failing engine becomes a
short warning in the response instead of failing the whole search.
