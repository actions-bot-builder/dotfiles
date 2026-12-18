# Watchers Spotify integration

This directory contains a Spicetify extension and custom app. It includes a
startup extension for listening-history backup and compact Spotify lists, plus
a custom app for followed-artist releases, discographies, and song or artist
radio. Build outputs and runtime configuration are generated locally; this
tree contains no account credentials or personal listening history.

The `watchers` daemon also records plays by itself, from MPRIS
(`watchers/src/music/recorder.rs`). Any player that publishes a Spotify
track URL is recorded after three seconds of playback, using the same
`spotify:<title>::<artist>` key and the same store, so history does not depend on
the extension being loaded: the daemon covers the desktop client, `spotifyd` and
any librespot build. Both producers share one history; the extension remains the
only one that can mark rows inside the client.

A terminal front end reads the same history instead of marking rows: SpotAPI's
`connect` terminal adds `LISTENED` to its search results and its `history`
command lists recent plays (`spotapi/_connect/listened.py` in the SpotAPI
checkout). Both read the daemon's database read-only over the identical
`spotify:<title>::<artist>` key.

The extension keeps a local outbox in Spotify's `localStorage` and sends it to
Watchers' loopback music API. Watchers can publish immutable batches to a
user-configured history endpoint. The custom app asks the same database which
recommended tracks have already been heard and can hide those rows before
rendering them.

## Setup and recovery

From a flattened apps checkout, `make -C watchers install-spotify` builds the
shared library copies and runs the local Spotify setup. It requires a working
Spicetify installation and the user's own Spotify configuration:

```sh
make -C watchers install-spotify
```

The system Spotify install path may require a local permission helper. Follow
the setup instructions for the user's distribution and Spotify installation;
the build itself does not need Spotify credentials.

The Spotify rule grants access only to that fixed helper. It changes only
`/opt/spotify`, skips symlinks, and refuses trees with hard-linked files.
After setup, `make install-spotify` uses it without a password prompt; never
run the Make target with `sudo`.

SpotX-Bash and Spicetify both modify Spotify's installed files, and SpotX's
[FAQ marks using them together unsupported](https://github.com/SpotX-Official/SpotX-Bash/wiki/SpotX%E2%80%90Bash-FAQ).
This target follows the best-effort order SpotX first, Spicetify second; client
updates can still break the combination. It downloads the current SpotX-Bash
script from its official repository. Set `SPOTX_BASH_URL` to use a reviewed
local or pinned copy instead.

After editing the extension or the app, re-apply — Spicetify copies both into
`/opt/spotify/Apps/xpui`, so source edits alone change nothing:

```sh
make -C watchers spotify-apply
```

The Watchers Discovery icon in Spotify's topbar opens releases, discographies
and radio in the center pane, with the playback controls still available.
Click the icon again, choose Close Discovery, or navigate to another Spotify
page to return to Spotify's view. The center pane shares its UI with the
native custom app and works on builds that omit Spicetify's custom-app route.
Apply leaves the running client alone. Restart Spotify to load the updated
extension.

The dotfiles launcher checks for a replaced client before launching. When it
finds a new build or a fresh Spotify archive, it runs `make install-spotify`
while Spotify is stopped. The normal AUR upgrade path stays in place. If setup
fails, the launcher prints the failing step and the retry command.

`make -C watchers spotify-doctor` is a read-only check of the writability of
`/opt/spotify`, the installed build and its backup, both enabled entries, the
symlinks, the SpotX marker, bundle freshness and the local Watchers API.

`make link-spotify` only creates the symlinks. `make spotify-setup` remains an
alias for `make install-spotify`. The target preserves obsolete SpotX backup
files under `/opt/spotify/.spotx-orphaned.*` when the live Spotify binary is
confirmed stock. If SpotX is already active and only its version-matched stock
executable backup remains, it preserves that incomplete backup and skips a
second SpotX run. Other incomplete or unverified backup states are left in
place and require a clean Spotify reinstall.
`make -C watchers spotify-uninstall` disables both Watchers entries,
removes the links and re-applies Spicetify.

The built-in `new-releases` custom app is not enabled. Watchers Discovery
provides a separate followed-artist release view.

In its Spicetify manifest, `subfiles` lists JavaScript files only. Spicetify
loads the app's root `style.css` separately.

## Runtime requirements

- The Watchers user service must be running. It serves the local music API at
  `http://127.0.0.1:8788/api/music` and only accepts requests from the Spotify
  client origins: `https://xpui.app.spotify.com` (desktop) and
  `https://open.spotify.com` (web player).
- The extension stores plays locally while Watchers is unavailable, then retries
  the outbox every 30 seconds. On first connection, allow Spotify desktop to
  access the local network if Chromium asks.
- Desktop Spotify tokens are rate limited to a hard HTTP 429 on
  `api.spotify.com`, so the app does not use the public Web API. Search and
  artist discographies go through the client's own pathfinder GraphQL
  operations (`Spicetify.GraphQL.Definitions`), followed artists come from the
  client's library view, and radio playlists are resolved with
  `Spicetify.Platform.PlaylistAPI`.
- Song and artist radio seed Spotify's internal `inspiredby-mix` endpoint
  through Spicetify's `CosmosAsync`, then read the playlist it returns. Spotify
  can change these private endpoints without notice.

The Followed releases view opens on a 30-day window and loads followed artists'
overviews in parallel; changing the view or window stops leftover workers from
starting more lookups. Artist discographies are cached in `localStorage` for six
hours (`watchers.spotify.artist-cache.v1`), so switching tabs does not re-query
every followed artist. The artist and album caches are loaded once, flushed in
batches, and capped by entry count and serialized size so a full cache cannot
silently stop persisting. Spotify's public `/v1/recommendations` endpoint is
deprecated, so the app does not depend on it.

Listened rows are marked with a tinted background and a green leading bar. Native
playlist and album rows are recognized by their `.main-trackList-*` markup (the
sidebar's `listrow-*` ids belong to library items, not tracks). The extension
marks a row as soon as a play is recorded locally, so the tag appears during
playback instead of only after a client restart; it also announces new history
revisions so the custom app refreshes without a reload. The playback bar gets
the same `LISTENED` tag next to the current track: the now-playing track is
matched like a row, and the tag appears as soon as the play is recorded.

Release rows in the custom app are albums, so their listened state comes from
matching each album's tracklist: a release is tagged `LISTENED` when any of its
tracks is in Watchers history, and the tag's tooltip reports how many tracks
match. Album tracklists are cached in `localStorage` for six hours
(`watchers.spotify.album-cache.v2`).

## Client memory

The client is Chromium, so it settles around 1 GB of resident memory in nine to
ten processes whether or not the extension and the app are loaded; most of the
~1.8 GB that process monitors report is the same 280 MB `libcef.so` counted
once per process. Two dotfiles files cut the real total to ~800 MB in five
processes without touching GPU acceleration, which still renders through ANGLE
on the GPU:

- `~/.config/spotify-flags.conf` raises no memory by itself but caps what can
  grow: `--js-flags=--max-old-space-size=512` holds the renderer heap (V8
  otherwise allows 3586 MB, while the UI settles near 90 MB), `--no-zygote`
  drops the two idle zygote helpers (~40 MB), and
  `--disable-features=AudioServiceOutOfProcess` decodes audio in the browser
  process instead of a separate utility process (~32 MB). The client appends
  its own `--disable-features` list, but Chromium keeps only the last
  occurrence, so the file's entry wins; playback keeps advancing either way.
- `~/.local/bin/spotify` wraps the distro launcher. It sets `MALLOC_ARENA_MAX=2`
  and `MALLOC_TRIM_THRESHOLD_=16384`, because glibc otherwise keeps one
  fragmented malloc arena per renderer thread (398 MB -> 348 MB of renderer PSS
  with the same view open and a forced GC). It also holds the client as a child
  during the first 90 seconds and kills two helpers the client starts but never
  uses: the crash handler (29 MB) and the Widevine DRM broker (102 MB, idle and
  never asked for anything). Playback, seeking, track changes and GPU
  compositing keep working with both gone; if a stream ever does need DRM, the
  browser starts a fresh broker on demand by itself.

Idle after a fresh launch with the same view open:

| configuration | PSS | processes |
|---|---|---|
| defaults | 1016 MB | 10 |
| allocator tuning | 940 MB | 10 |
| + `--no-zygote`, in-process audio | 955 MB | 7 |
| + crash handler and DRM broker trimmed | 794 MB | 5 |

Both files are linked by `setup-symlinks.sh`; the launcher wins because
`~/.local/bin` precedes `/usr/bin` in `PATH`. Launch `/opt/spotify/spotify`
directly and both settings are skipped.
