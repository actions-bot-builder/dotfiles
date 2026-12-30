# Browser userscripts

This directory is the source of truth for IMDb Watchlist, Spotify/SoundCloud
Music Stream Saver, Watchers Status, and the YouTube subscriptions tracker. It
owns their source, shared libraries, bundle dependency map and Node tests.
Generated bundles are build outputs and are not source inputs.

## Build and test

Run from the repository root:

```sh
node userscripts/build.mjs
node --test userscripts/tests/*.test.mjs
```

The standalone build writes to `userscripts/dist/`. `make build APP=userscripts`
regenerates the watchlist API client from `watchlistd/openapi.yaml` first and
stages the bundles under `.build/artifacts/<cpu>/userscripts/`; pass another
output directory to `node userscripts/build.mjs [output-dir]` for a direct
build. Building these app-owned scripts directly needs only this directory and
Node.js.

For source-only edits, run `node userscripts/build.mjs [output-dir]` and
`node --test userscripts/tests/*.test.mjs`. Node 22 or newer is required.

## Watchers delivery

`make -C watchers build-userscripts` builds all four standalone scripts and
packages them into the Watchers release ZIP. The Watchers daemon serves files
over loopback at `http://127.0.0.1:8788/`; this is a static HTTP endpoint, not
WebDAV. It checks `WATCHERS_USERSCRIPTS_DIR`, then
`$DOTFILES_SYNC_REPO/userscripts`, then
`$XDG_DATA_HOME/watchers/userscripts` (defaulting to
`~/.local/share/watchers/userscripts`). The installer points the first location
at the installed release bundles, so the daemon does not build scripts itself.

The current release workflow publishes versioned component releases; its
component-test job is non-blocking. Separately,
`.github/workflows/userscripts-release.yml` tests the userscripts and their
Watchers browser libraries, builds all four bundles, and updates the rolling
`userscripts-latest` GitHub Release only when those checks succeed. The script
headers point to that release for updates, so Violentmonkey can fetch new
versions without requiring the `DOTFILES_SYNC_REPO` checkout. Existing
installations may need a one-time update/reinstall to pick up those URLs.
Browser tracker ACK/SEEN state stays in browser-local storage and is not
published with script bundles.

## Watchers and Spicetify

`libs/watchers-music.js` defines the local music protocol and shared request
helpers. Watchers tests compare the copies embedded in the Chrome extension and
the Spicetify custom app. `libs/youtube-tracker.js` owns the shared YouTube
ACK/SEEN format, migration, pruning and status operations; Watchers vendors the
same library into its Chrome extension. The extension's `chrome.storage.local`
is authoritative when available; the userscript bridges to it and keeps a
localStorage fallback for standalone use. Tracker records contain video IDs,
not full URLs, and SEEN entries expire after 30 days. The userscripts supply
their browser-specific storage, event and DOM adapters.
