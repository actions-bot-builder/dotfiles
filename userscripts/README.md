# Browser userscripts

This directory is the source of truth for browser userscripts. It owns their
source, shared libraries, per-script bundle dependency metadata, and Node tests.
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

`make -C watchers build-userscripts` discovers every `src/**/*.user.js` script,
embeds the dependencies declared by its `@bundle-dependency` header entries,
and packages the resulting bundles into the Watchers release ZIP. The Watchers
daemon serves files over loopback at `http://127.0.0.1:8788/`; this is a static HTTP endpoint, not
WebDAV. A `GET /` returns a generated YAML index of the userscripts currently served
(`name`, `path`, and `url`), including fallback local bundles from the configured directories. At startup and at the configured interval it fetches the published
`userscripts-manifest.json`, verifies the SHA-256 hashes of every script listed
in the manifest, and atomically switches its host-local cache to the complete
verified bundle. The release download base URL, poll interval, and loopback
address can be overridden with `WATCHERS_USERSCRIPTS_RELEASE_URL`,
`WATCHERS_USERSCRIPTS_UPDATE_INTERVAL_MS`, and `WATCHERS_USERSCRIPTS_ADDRESS`
(the defaults are the rolling GitHub release URL, 60 seconds, and
`127.0.0.1:8788`).
The cache lives under `$XDG_CACHE_HOME/watchers/userscripts` (defaulting to
`~/.cache/watchers/userscripts`) and is not part of `DOTFILES_SYNC_REPO`.

The daemon serves that verified cache first, then checks
`WATCHERS_USERSCRIPTS_DIR` and
`$XDG_DATA_HOME/watchers/userscripts` (defaulting to
`~/.local/share/watchers/userscripts`). It never reads the shared
`DOTFILES_SYNC_REPO` checkout, so serving scripts cannot race an unsynchronized
checkout. If a remote refresh fails, it logs the failure and keeps serving the
last verified cache; before the first successful refresh, it can still serve
the configured local bundles. The installer points `WATCHERS_USERSCRIPTS_DIR`
at installed release bundles for that fallback.

There is no local script-name allowlist or per-host userscript config. The
published release manifest is authoritative: the updater validates its asset
names and checksums, then refreshes the complete listed set. Adding or removing
a script in the release changes the served set without rebuilding Watchers.

The current release workflow publishes versioned component releases; its
component-test job is non-blocking. Separately,
`.github/workflows/userscripts-release.yml` tests the userscripts, their
Watchers browser libraries, and the local updater; it builds all discovered
bundles and their dynamic checksum manifest, then updates the rolling `userscripts-latest`
GitHub Release only when those checks succeed. The local Watchers endpoint
refreshes from that release, and script headers point to it for Violentmonkey
updates too. Neither path requires the `DOTFILES_SYNC_REPO` checkout. Existing
installations may need a one-time update/reinstall to pick up the GitHub URLs.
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
