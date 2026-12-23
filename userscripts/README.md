# Browser userscripts

This directory is the source of truth for IMDb Watchlist, Spotify/SoundCloud
Music Stream Saver and Watchers Status. It owns their source, shared libraries,
bundle dependency map and Node tests. Generated bundles are build outputs and
are not source inputs.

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

## Watchers and Spicetify

`libs/watchers-music.js` defines the local music protocol and shared request
helpers. Watchers tests compare the copies embedded in the Chrome extension and
the Spicetify custom app. The userscripts supply their browser-specific storage,
event and DOM adapters.
