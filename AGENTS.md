# Contributor guidance

This tree is a standalone application repository. In the private development
checkout it lives under `apps/`; after migration it will be the repository root.
Paths in this file and in app documentation are relative to this tree.

## Build and test

The root `Makefile` is the supported build API:

```sh
make list
make build APP=mymedia CPU=native
make test APP=mymedia CPU=native
make version APP=common-qt VERSION=v0.0.1
make release-plan BASE=<git-ref>
```

When this tree is nested in the development checkout, prefix root API commands
with `make -C apps`. Component-local Make targets are available for
development; use `make -C <component> help` to list them. Existing app READMEs
and Makefiles document component-specific dependencies, configuration, and
installation notes. The complete per-app dependency matrix remains a release
readiness task; the release workflow's Arch package list is the known-good
superset for the full tree. Builds must not rely on private checkout paths or
credentials.

Run the app integration contracts with `make test-app-integration`. Native C++
tests are registered with CTest; use their Make targets such as
`make -C mymedia test-matching R='watchlist|contract'`, which preserve the
configured test environment. Do not invoke Qt test binaries directly. Run Go
tests from the module with `go test ./...`, and Rust tests from the workspace
with `cargo test` or the owning Make target.

## Ownership

| Area | Responsibility |
|---|---|
| `mymedia/` | Qt watchlist and media browser |
| `watchlistd/` | Go backend and watchlist API |
| `musicplayer/` | Qt music library and player |
| `watchers/` | Rust desktop watchers and Spicetify integration |
| `userscripts/` | IMDb, music-stream, and Watchers Status userscripts plus shared browser libraries |
| `rclone-go/` | Go OmniTray apps and plugins, Plasma widgets, and Dolphin plugin |
| `libs/` | Shared Qt, Go, token, schema, and build libraries |
| `scripts/`, `make/`, `cmake/` | App-owned generators, build helpers, and integration support |
| `tests/` | App-owned build, API, packaging, and cross-component regression tests |

Keep application tests and fixtures beside the app behavior they protect. Test
fixtures must be synthetic and must not contain personal histories, machine
names, private paths, credentials, or real user configuration.

## Shared Qt UI

Qt apps use the shared `QProxyStyle` in `libs/common-qt/src/ui/style/`. Put
shared style behavior there and cover it with Qt Test. The `qcommonuistyle`
plugin and PySide6 bindings are in `libs/common-qt/`; the `CommonUi` QML module
is in `libs/common-qt-qml/`. Use `style-debugger/` and `style-debugger-py/` for
visual review. See `libs/common-qt/API.md` and the app-specific API shards for
shared component contracts.

Generated outputs must be changed through their owning sources. Common sources
and commands include `scripts/gen-design-tokens.sh`,
`scripts/gen-repo-map.py`, and `scripts/gen-cpp-json-fields.py`; run each
generator's `--check` mode where available before submitting changes.
