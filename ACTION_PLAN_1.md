# Watchers Userscripts Release Handoff

## Goal and scope

The current change makes the userscript build, release, and Watchers loopback
server discover scripts dynamically. The released `userscripts-manifest.json`
is the runtime source of truth for the script names and SHA-256 hashes. Do not
reintroduce a per-host/XDG userscript config file or a fixed script-name
registry; the user explicitly decided that the release supplies the list.

The user also asked for a handoff that another agent can continue without
guessing. This file records verified state, known incomplete work, and the
constraints below. Items marked "verify" are not assertions that a defect
exists.

## Current pushed state

The `main` branch is pushed through `eba12a2` and was clean before this
handoff file was created.
The three relevant commits are:

- `50e7f56` — dynamic userscript discovery, archive packaging, and Watchers
  release-manifest cache updater.
- `411d6dd` — adds `libfontconfig1-dev` to both CI test dependency lists after
  the first dedicated CI run showed that Rust's `yeslogic-fontconfig-sys`
  could not find `fontconfig.pc`.
- `eba12a2` — fixes two invalid component-release workflow expressions and
  adds regression assertions for them.

The manifest currently records `userscripts-v0.0.62` and `watchers-v0.0.95`.
`make version-auto` reported "Nothing to release" because those bumps were
already present. An earlier `make release-plan` listed them; the latest
`make release-plan` after pushing `eba12a2` reports "Version changes: none"
and "Build in dependency order: none." Do not bump these again without
checking the current plan and `HEAD`.

### CI and published-release state (last queried)

- The dedicated userscripts run for `411d6dd`, run
  [52866355583](https://github.com/actions-bot-builder/dotfiles/actions/runs/52866355583),
  passed both **Test and build userscripts** and **Publish latest passing
  userscripts**.
- The `userscripts-latest` release was not a draft and contained
  `imdb-watchlist.user.js`, `music-stream-saver.user.js`,
  `watchers-status.user.js`, `youtube-subscriptions.user.js`,
  `userscripts-manifest.json`, and `userscripts.zip`. Its release notes named
  source commit `411d6dd49fd599d381d19484a718271dfb4e28fa`.
- At that query, the release's `targetCommitish` was still
  `1ce728864111bc17b28f566c0fff42e6c9b5f71f` even though its notes named
  `411d6dd...`. The updater consumes assets under the rolling tag, not the
  tag's target commit. Verify the manifest/source commit and asset hashes;
  do not infer which script build is served from `targetCommitish`.
- The release workflow run for `eba12a2`,
  [52867107885](https://github.com/actions-bot-builder/dotfiles/actions/runs/52867107885),
  had a successful `plan` job. Its versioned builds and Watchers/userscripts
  tests were still in progress. The **"Release and shell contracts"** job
  failed at **"Run PII pre-push hook contracts"**. A completed-job API query
  identified the failed step but its log was not available while the overall
  run was in progress. The subagent review found that this Ubuntu job installs
  `jq` and Python test dependencies but not `ripgrep`, while the PII contract
  requires `rg`. Other jobs install `ripgrep` in separate environments, which
  does not make it available in this job. Add the Ubuntu `ripgrep` package to
  the release-contract test dependencies, rerun the PII contract, and inspect
  the completed job log for any additional failures. Do not bypass the PII
  check.
- The dedicated userscripts run for `eba12a2`,
  [52867107726](https://github.com/actions-bot-builder/dotfiles/actions/runs/52867107726),
  passed both **Test and build userscripts** and **Publish latest passing
  userscripts**. A follow-up `gh release view userscripts-latest` confirmed an
  undrafted release whose notes name source commit
  `eba12a2a167aa2b7a045e5eef6f81686c6b5a7a1` and whose asset list still
  includes the four current scripts, ZIP, and manifest.
- The running release jobs and release assets can change after this handoff is
  written. Re-query GitHub rather than treating this snapshot as current.

The component workflow had failed with no jobs on commits before `eba12a2`.
`actionlint` identified a job-level `matrix.component` reference (matrix is
not available in `jobs.<job_id>.if`) and a misspelled plan output
(`sdk_package_required` instead of `commonui_sdk_package_required`). Both were
fixed in `eba12a2`; the new run now has jobs and its plan succeeds. There is
also a pre-existing ShellCheck `SC2016` informational warning at
`.github/workflows/release.yml` around the intentionally single-quoted
`bash -c` script. After the expression fixes, that was the only `actionlint`
diagnostic observed.

## What is implemented

- `userscripts/build.mjs` recursively discovers `src/**/*.user.js` and reads
  each script's `@bundle-dependency` metadata. It validates dependency names
  and builds standalone bundles without a fixed filename map.
- The four current script headers declare their build dependencies. Adding a
  script under `userscripts/src/` should make it participate automatically;
  its header still needs normal userscript metadata, including its own
  download/update URLs.
- `scripts/app_build.py` supports the single dynamically populated
  `userscripts.zip` artifact. `release-components.json` no longer enumerates
  per-script artifacts or per-script graph nodes. The userscripts component
  retains `watchers-protocol`, `watchlist-api`, and `mymedia` dependencies at
  component level.
- `watchers/scripts/bundle_userscripts.py` creates the ZIP and checksum
  manifest from discovered bundles and rejects unsafe archive members.
- `watchers/src/userscripts_update.rs` fetches the rolling release manifest,
  validates schema, safe filenames, and hashes, stages a complete snapshot,
  and switches the `current` cache pointer only after validation. A failed
  refresh leaves the prior verified snapshot in place.
- The Watchers loopback server checks the downloaded cache first, then its
  installed/synced/local fallback directories. The runtime list comes from the
  downloaded manifest rather than a local userscript config.
- The dedicated `.github/workflows/userscripts-release.yml` workflow tests,
  builds, and publishes the rolling assets only after its test/build job passes.
  The root app-release workflow separately publishes versioned components;
  success of one workflow must not be mistaken for success of the other.

## Remaining work, in order

### 1. Close out the active GitHub runs

1. Re-query run `52867107885`. Read the logs for the failed
   **PII pre-push hook contracts** step once available. The subagent identified
   a likely missing CI dependency: add Ubuntu's `ripgrep` package to the
   **Install release contract test dependencies** step in
   `.github/workflows/release.yml`, then rerun
   `bash tests/shell/test-pii-pre-push.sh`. Inspect the complete log and do not
   bypass the scanner.
2. Confirm the remaining component-release jobs pass, especially
   `Test watchers@95 (rust)`, `Required userscript library tests`, all four
   `Build userscripts@62 watchers@95` variants, and the final publish jobs.
   If a job fails, inspect its exact log and fix only a failure attributable
   to this change.
3. Run `52867107726` passed test/build and publish, and its release notes were
   verified at source commit `eba12a2`. Recheck the live manifest and asset
   list after any further source change; the release is updated by CI, not by
   this local handoff file.
4. Verify the versioned Watchers `v0.0.95` release exists and contains the
   expected binary/runtime assets. The dynamic endpoint code is not delivered
   to deployed Watchers installations until this versioned release (or a
   later one containing the updater) is actually published.

**Justification:** local builds and tests cannot establish that GitHub
published the artifacts or that CI has all required system packages. The
first CI attempt already found a missing native dependency; publication is a
separate job from testing.

### 2. Decide and test the startup freshness contract

The updater starts a background thread and the HTTP server starts without
waiting for the initial network refresh. It attempts a refresh immediately,
then polls every 60 seconds. If the first request arrives before a successful
refresh, the server can serve its installed/synced/local fallback; therefore
the implementation gives eventual refresh, not a strict guarantee that the
first response after startup is the latest GitHub release.

Existing Rust tests cover a verified latest cache being served and an
unsuccessful refresh preserving the previous verified cache. They do not prove
that a cold-start first request waits for the latest release. Decide whether
the user requires strict latest-before-first-response behavior or accepts
immediate asynchronous refresh with a fallback. If strict behavior is
required, define timeout and offline/fallback behavior first, then add a
focused startup-order test. Do not make network failure silently destructive
or remove the last-known-good snapshot.

**Justification:** making startup wait can delay or block the local service
when GitHub is unavailable; serving fallback immediately can briefly serve
older content. Both are reasonable policies, so the behavior needs an explicit
decision rather than an assumed implementation.

### 3. Resolve the `DOTFILES_SYNC_REPO` userscript fallback

`watchers/src/userscripts.rs` adds `$DOTFILES_SYNC_REPO/userscripts` to its
fallback directories. The `userscripts` command starts the GitHub updater but
does not run the canonical `scripts/dotfiles_sync_gate.py` before serving that
fallback. The repository startup-readiness guidance requires a successful
canonical sync before a consumer reads or writes the shared checkout.

Because the user made the GitHub release manifest authoritative and rejected
separate synced userscript configuration, the simplest likely resolution is
to remove the `DOTFILES_SYNC_REPO/userscripts` fallback and its tests, retaining
the verified remote cache and intended installed/local fallback paths. Confirm
that no supported deployment still depends on synced script files before
removing it. If the fallback must remain, integrate the established readiness
gate, update its live inventory and synthetic sync-before-exec/failure/
coalescing tests, and preserve the documented direct-binary gap. Do not add a
competing `git pull` or readiness marker.

**Justification:** serving from an unsynchronized shared checkout can expose
stale or conflicting files and violates the repository's explicit
multi-machine sync-readiness contract. The release manifest is already the
dynamic catalog, so the synced copy appears unnecessary, but that deployment
assumption must be checked before deleting the fallback.

### 4. Consider a release-to-server integration contract

The local tests exercise packaging, manifest validation, updater behavior,
and loopback serving. CI also builds the rolling release directory and uploads
it. A further synthetic integration test could connect those seams: create a
dynamic archive with an extra synthetic script, publish/mock its manifest,
refresh the cache, and request that newly discovered filename from the
loopback server. Keep it synthetic; do not add real user histories, host
paths, or credentials.

This is a follow-up hardening opportunity, not a claim that the current
individual tests are failing. First inspect the full existing test set to
avoid duplicating its Rust updater and serving coverage.

### 5. Re-run checks only if code changes are made

The following checks passed before the final two workflow-condition edits:

- `make check-generated`
- `make release-plan`
- `CARGO_BUILD_JOBS=12 MAKEFLAGS=-j12 make test-userscripts`
- `make build APP=userscripts CPU=native`
- `CARGO_BUILD_JOBS=12 MAKEFLAGS=-j12 make -C watchers build`
- `python3 -m pytest -q tests/python/test_userscripts_release_workflow.py tests/python/test_app_release_plan.py`
- `python3 tests/python/test_bundle_userscripts.py`
- After the final workflow edits,
  `python3 -m pytest -q tests/python/test_release_workflow.py tests/python/test_userscripts_release_workflow.py`
  passed (73 tests).

The local Watchers optimized build completed successfully. `cargo fmt
--manifest-path watchers/Cargo.toml -- --check` reported formatting diffs in
other pre-existing Watchers files; a targeted search of that output found no
formatting diff for the changed `userscripts_update.rs`, `userscripts.rs`, or
`main.rs`. Avoid formatting the entire crate and creating unrelated churn.

## Repository and implementation guidelines for the next agent

1. **Keep the userscript catalog dynamic.** Discover scripts from
   `userscripts/src/**/*.user.js`; derive bundle, ZIP, and manifest contents
   from that discovery. Do not add a new fixed set of filenames to Rust,
   Python, workflows, release metadata, or config.
2. **The release manifest is the runtime authority.** Do not create or edit a
   `~/.config` userscripts list, `watchers/userscripts.json`, symlink, or
   per-machine config. The user explicitly rejected separate config.
3. **Protect cache integrity.** Validate schema, names, and hashes; stage
   complete releases; atomically switch only after validation; retain the
   previous good snapshot on any download or validation failure.
4. **Respect the shared-repository readiness contract.** The current
   userscript server reads `DOTFILES_SYNC_REPO/userscripts` as a fallback
   without the readiness gate; resolve this explicitly. Prefer removing that
   fallback if no deployment needs it, since the release manifest is the
   runtime catalog. If retained, use `scripts/dotfiles_sync_gate.py` and update
   the readiness inventory/tests. Never add a competing raw `git pull` or
   readiness marker. Watchers has other `DOTFILES_SYNC_REPO` uses, including
   shared music records; do not change those as part of this userscripts task.
5. **Use supported repository commands.** The root `Makefile` is the build
   API. Use `make version-auto`, `make check-generated`, `make release-plan`,
   and `make test-userscripts` as appropriate. Do not edit generated outputs
   by hand; regenerate through their owning source and generator.
6. **Keep tests synthetic and colocated.** Cover dynamic discovery with a
   synthetic script and test failure preservation/manifest rejection without
   personal paths, real histories, credentials, or user config.
7. **Honor resource limits.** The user authorized up to 12 cores for local
   compilation. CI retains `CARGO_BUILD_JOBS=6`; do not increase hosted-runner
   parallelism without a reason.
8. **Keep changes surgical.** Do not "fix" the unrelated PII-hook contract
   failure until its log identifies the cause. Do not reformat unrelated Rust
   files. If making a follow-up commit, include the repository's required
   Copilot co-author trailer.

## Working-tree note

At the last local check, `main` matched `origin/main` at `eba12a2` and the
worktree was clean. This handoff document is the requested new file and will
itself be an uncommitted change until the user or next agent decides to commit
it.
