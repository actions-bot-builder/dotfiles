# Musicplayer

Musicplayer is a Qt 6 music player and library for Linux. It supports local
playback, play queues and session recovery, XSPF and M3U playlists, A–B
looping, an equalizer, and MPRIS media controls.

## Build and install

Build the integrated app and its CommonQt dependencies from the repository root:

```sh
make build APP=musicplayer
make test APP=musicplayer
```

Install a C++23 compiler, CMake 3.20 or newer, Ninja, pkg-config, Qt 6, LuaJIT,
libmpv, and TagLib for embedded-tag metadata. On Arch Linux or CachyOS, these
packages are `base-devel`, `cmake`, `ninja`, `pkgconf`, `qt6-base`, `luajit`,
`mpv`, and `taglib`. Because `make build` uses the shared C++ superbuild that
also configures the other native apps, install the package baseline in
[`docs/build-dependencies.md`](../docs/build-dependencies.md) on a clean tree.
The build stages the binary under `.build/artifacts/<cpu>/musicplayer/`. Its
release version is tracked in `musicplayer/VERSION`; run
`make version APP=musicplayer` to bump it and its transitive release dependents
together.

If your desktop requires a manual refresh of its launcher database, run
`update-desktop-database "$HOME/.local/share/applications"` after installing.

## Plasma widgets

Both Plasma widgets mirror and control the running Music Player window over
D-Bus. They receive live playback and track-table updates from that process;
there is no separate backend or runtime status file. If the player is closed,
the taskbar widget's empty icon and either panel's Play button start the normal
application minimized. The taskbar popup opens while the window stays minimized.

Enable **Settings → Desktop → Autostart on login** to launch the regular
application window at login.

The Plasma packages live in the repository's top-level `plasmoids/` directory
and share one panel: `plasmoids/common/MusicPlayerPanel.qml` holds the whole
layout (album art, the app's
transport group, song, timestamps, settings and seekable waveform, then the
playlist pane beside the track table). Both packages only provide their compact
representation and render that same file, so there is never a second panel to
keep in sync.

- `org.commonui.musicplayer-taskbar` is the album-art panel control; add it
  from the panel's **Enter Edit Mode → Add Widgets** chooser, not the desktop
  widget chooser. Click it to open the shared panel; when the player is closed,
  the app starts minimized. Middle-click to play or pause and scroll the art to
  seek.
- `org.commonui.musicplayer-control` is the desktop control; its expanded view
  is the same shared panel.

Use the release binary for the selected CPU target, then install the packages
from the repository's `plasmoids/` directory with KDE's Plasma package tools.
In this checkout, `make install-plasmoids` or the installer's **Install/update
apps and plasmoids** action links them into the user's Plasma widget directory
and repairs the shared `common-ui` link. The `musicplayer` component release also carries
these packages and their shared panel as a versioned plasmoid bundle, which the
installer prefers when linking the installed app.

## Online integrations

Musicplayer starts and plays local files without service credentials. To enable
Omkar Cloud fallback, set `OMKAR_CLOUD_API_KEY` in the environment that launches
Musicplayer. To enable ListenBrainz scrobbling, copy your user token from
[ListenBrainz settings](https://listenbrainz.org/settings/) into Musicplayer’s
**Settings → Scrobbling** tab and connect the account. No API keys or
environment variables are required.

Spotify search is unofficial and relies on undocumented web-player endpoints
and data extracted from Spotify’s deployed JavaScript bundles. Spotify can
change or block it at any time. Review Spotify’s service terms before enabling
or distributing builds that use this feature.

Scanning the library does not search Spotify. Use **Auto-link Missing Artists**
or **Reindex All Artists** in Settings to start those searches. Network request
and update-check details are hidden by default; launch with `-d` or `--debug`
to show them.

Linked artist circles get an accent-red outline when the Spotify account does
not follow that artist. This status loads at startup and requires `uv` and
`SPOTIFY_COOKIE` in Musicplayer’s environment; `uv` is also checked in
`~/.local/bin` for desktop launches.

## Tests

Install the Qt Test development component, `ffmpeg`, and `ffprobe` for full
coverage. CTest runs offscreen with isolated application state and the
test audio backend.

```sh
make test APP=musicplayer CPU=native
```

## License

Musicplayer is licensed under GPL-3.0-or-later. See [LICENSE](LICENSE) and
[third-party notices](THIRD_PARTY_NOTICES.md).
