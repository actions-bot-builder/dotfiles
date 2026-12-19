# dolphin-omnitray-rclone-plugin

Licensed under GPL-3.0-or-later. See [`LICENSE`](LICENSE).

KDE Plasma 6 / Dolphin plugin that shows sync status for files managed by [omnitray-rclone-plugin](https://github.com/actions-bot-builder/dotfiles/tree/main/rclone-go/dolphin-omnitray-rclone-plugin) and shares tracked files through `rclone link`.

## How it works

1. The host app (using omnitray-rclone-plugin) writes `~/.cache/omnitray-rclone-plugin/dolphin_roots.json` on startup, containing the list of sync roots and their exclude patterns.
2. This Dolphin plugin reads that JSON file and watches it for changes.
3. For every file/directory visible in Dolphin, `getOverlays()` is called:
   - Inside a sync root and **not** excluded → green checkmark (`omnitray-rclone-emblem-tracked`)
   - Inside a sync root but **matches** an exclude pattern → grey minus (`omnitray-rclone-emblem-excluded`)
   - Has a duplicate/conflict → conflict icon (`omnitray-rclone-emblem-conflict`)
   - Has a recorded share link → red paperclip (`omnitray-rclone-emblem-shared`),
     always in the bottom-left slot
   - Outside all sync roots → no overlay

## Share links

Right-clicking a tracked file or folder offers **Share `<remote>` link** when
that remote's backend implements `rclone link`. The action is hidden for
backends without public-link support, so it never appears as an action that
only fails when clicked. For one or more selected paths, **Ignore selected
for `<remote>`** adds file exclusions or recursive folder exclusions to that
remote's `rclone_watcher.remotes[].args` in the same `config.yaml` MyToolbox
loaded. **Unignore selected for `<remote>`** removes matching direct per-remote
rules. It does not remove common or broader matching exclusions. The YAML is
edited in place while preserving unrelated comments and formatting; restart
MyToolbox for changes to take effect.

The share dialog accepts an optional expiry, runs
`rclone link [--expire <duration>] <remote>:<path>`, copies the returned URL to
the clipboard, and shows it in a read-only field. Machines share the record
through the user's configured shared repository (`rclone-links/`, one JSON file
per link), so it can be unlinked from another configured machine. When a record already exists, the menu becomes
a submenu:

- **Copy link** copies the recorded URL without contacting the remote.
- **Unlink** runs `rclone link --unlink` and removes the record. Only shown for
  backends that honour `--unlink` (Jottacloud in rclone v1.73).
- **Unlink in browser** opens the file's web location when the backend's URLs are
  path-addressable (Dropbox, Jottacloud), otherwise the remote `url` from
  `config.yaml`.

A shared file keeps its paperclip emblem while its record exists. After every
successful sync the watcher probes the URL of each record belonging to that
remote and deletes the record when the provider answers 404/410, which is what
revoking or expiring a link in its web UI produces. Other answers keep the
record: a link that cannot be verified is not a link that was revoked.

The MyToolbox plasmoid lists every record from `rclone-links/` in its
**Shared Links** table: target, remote and expiry. Clicking a row opens the
provider page, where the link can be edited or revoked.

Link support is resolved from each remote's rclone config file. rclone v1.73
capabilities used here:

| Backend | Link | Expiry | Unlink |
|---|---|---|---|
| Box | yes | no | no |
| Dropbox | yes | yes | no |
| Jottacloud | yes | no | yes |
| Mega | yes | no | no |
| OneDrive | yes | yes | no |
| pCloud | yes | no | no |

`rclone` must be on `PATH`; `OMNITRAY_RCLONE_BIN` overrides the binary (tests use
it with a stub). The context-menu plugin installs as
`rclonelinkactionplugin.so` in `kf6/kfileitemaction`, alongside the overlay
plugin in `kf6/overlayicon`.

## Dependencies

- Qt 6.5+
- KDE Frameworks 6 (KIO and KBookmarks)
- ECM (Extra CMake Modules)
- rclone on `PATH` for share links
- Papirus icon theme for Places badges

On Arch Linux:
```bash
sudo pacman -S --needed extra-cmake-modules kio qt6-base cmake
```

## Build & Install

```bash
make build
make test
make install        # use the active user plugin path, or install system-wide
make install-user   # install under ~/.local without sudo
make install-system # explicitly install into /usr
```

When `QT_PLUGIN_PATH` includes `~/.local/lib/qt6/plugins`, Dolphin can load the plugin from there. A copy in the user plugin path takes precedence over a module with the same name under `/usr`. The system installer provides the `/usr` copy for sessions that use the default Qt plugin path.

Then restart Dolphin:
```bash
kquitapp6 dolphin && dolphin &
```

## Live badges in Places

The plugin updates the saved icon for existing local bookmarks that point directly at configured sync roots. It generates scalable SVGs under `$XDG_DATA_HOME/omnitray-rclone-plugin/places-icons/` from the installed Papirus folder icons. Generic folders use `folder-blue`, and supported custom Papirus folder icons keep their design. The original icon is saved with the bookmark and restored when the root is removed from the configuration.

Green means tracked. An amber pause badge means syncing is paused for that remote. A red cross means OmniTray reported a hard failure, such as a retry threshold, an expired login, a missing marker, or the delete limit. Syncing and transient failures keep the previous settled sync badge. Build both this plugin and MyToolbox from this checkout to populate pause and failure status.

Places listed in `~/.config/mymedia/marked_folders.json` also get the purple MPV play badge. It appears on the left when placed alongside an rclone badge. A missing file is treated as an empty list.

## Uninstall

```bash
make uninstall
```

## Shared checkout readiness

Share records under `rclone-links/` live in the shared `dotfiles-sync` checkout.
The supported MyToolbox/service/desktop launch paths gate startup on a successful
`dotfiles-sync` sync (`docs/dotfiles-sync-readiness.md`). This Dolphin host
plugin is loaded by Dolphin and is not itself gated by those launch wrappers;
the document records that direct-plugin gap and the proposed shared app-side
readiness hook.

## Host app responsibilities

This plugin is a generic companion to omnitray-rclone-plugin. The consuming host app is responsible for:
- Choosing app name, D-Bus identity, service unit name, and desktop file
- Writing `dolphin_roots.json` to `~/.cache/omnitray-rclone-plugin/`
- Deciding when to start/stop the daemon

## JSON Schema

The host app writes `~/.cache/omnitray-rclone-plugin/dolphin_roots.json`:
```json
{
  "config_path": "/home/testuser/dotfiles-sync/config.yaml",
  "links_dir": "/home/testuser/sync-root/shared-config/rclone-links",
  "roots": [
    {
      "path": "/home/testuser/sync-root",
      "config_index": 0,
      "config_local_path": "~/SyncRoot",
      "config_remote_path": "remote:sync/",
      "excludes": ["*.blend1", ".git/**", "node_modules/**", ".dropbox", "*.bak"],
      "common_excludes": ["*.blend1", ".git/**"],
      "conflicts": ["path/to/conflicting-file.txt"],
      "places_badge": "tracked",
      "remote": "dropbox",
      "remote_root": "dropbox:sync/",
      "backend": "dropbox",
      "web_url": "https://www.dropbox.com/home/sync/",
      "rclone_config": "/home/user/.config/rclone/configs/~_Dropbox_sync.conf",
      "link": {"supported": true, "expire": true}
    }
  ]
}
```

`config_path`, `links_dir`, and the `remote*`/`link` fields are optional.
`config_path` is the exact config loaded by MyToolbox; `config_index` and the
unoverridden `config_local_path`/`config_remote_path` identify and verify the
corresponding entry in `rclone_watcher.remotes`. Older/other hosts may omit
`config_path`, in which case the plugin checks `DOTFILES_SYNC_REPO/config.yaml`
and then `$XDG_CONFIG_HOME/mytoolbox/config.yaml`. Without a writable config,
ignore actions stay hidden. Without `links_dir` the share action stays hidden;
without a `link` object the root is ignored by the share action. Each recorded
link is `<links_dir>/<sha256>.json`:
```json
{
  "remote": "dropbox",
  "remote_root": "dropbox:sync/",
  "remote_path": "Photos/a.jpg",
  "target": "dropbox:sync/Photos/a.jpg",
  "backend": "dropbox",
  "hostname": "host-a",
  "local_path": "/home/user/Dropbox/sync/Photos/a.jpg",
  "url": "https://www.dropbox.com/scl/fi/...",
  "created_at": "2026-12-03T12:00:00Z",
  "expire": "7d"
}
```


## IPC Contract

The Go rclone watcher publishes sync root metadata for the Dolphin C++/Qt plugin through a shared JSON file:

| Property | Value |
|---|---|
| **Path** | `~/.cache/omnitray-rclone-plugin/dolphin_roots.json` |
| **Writer** | The Go rclone watcher (`exportDolphinRoots`) |
| **Reader** | This Dolphin overlay plugin via `QFileSystemWatcher` |
| **Update trigger** | `inotify` (Linux) file-change notification on the JSON path |

### Versioning

The JSON schema is currently unversioned. Future breaking changes should add a `"version"` key at the top level.
