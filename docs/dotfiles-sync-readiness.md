# `dotfiles-sync` startup readiness

`dotfiles-sync` is one live shared application-data checkout across machines.
Apps do not copy it into per-machine data directories, and its storage or
migration policy is not changed by this gate. Before an app that reads or
writes that checkout starts normal work, its launch path must pass
`scripts/dotfiles_sync_gate.py`.

## Coordinator and lock design

The gate is a standalone stdlib-only helper. It does not require MyToolbox or
another consumer to be running, so MyToolbox can use it without deadlocking on
itself.

- Host-local state lives under
  `${XDG_STATE_HOME:-~/.local/state}/commonui-apps-launcher/`:
  - `dotfiles-sync-coordination.lock` serializes concurrent gate invocations;
  - `dotfiles-sync-ready.json` records the current readiness result;
  - `dotfiles-sync-gate.log` records success/failure attempts;
  - `dotfiles-sync-rebase.log` records rebase/push recovery output.
  None of these files are stored in the shared repository.
- Repository mutations use the existing canonical writer lock
  `<repo>/.git/dotfiles-sync.lock`, the same lock used by MyToolbox and the
  rclone plugin. The gate also holds the watchlist
  storage locks (`.config/mymedia/.watchlist.lock` and the events journal lock
  when present) while staging, committing, and rebasing.
- Concurrent launches coalesce: the first launcher performs the sync while
  other launchers wait on the coordination lock. Waiters reuse the same
  success or failure result when it is for the same canonical repository, boot
  ID (`/proc/sys/kernel/random/boot_id`), session (`XDG_SESSION_ID`), and was
  completed after they requested the gate. A newer failed attempt blocks; a
  stale marker, a marker from another repository/boot, a `running` marker, or
  an invalid marker never counts as success.
- Boot-scoped success latch: after one verified sync succeeds for a repository,
  later launches during the same boot reuse that readiness marker after a
  local, lock-protected check that the repository is still launchable (not in
  an active rebase/merge/cherry-pick/revert/bisect, not detached, no
  unresolved conflicts, no locked index, upstream configured). This fast path
  does not fetch, rebase, push, or require a clean tree or `ahead 0 / behind 0`,
  so later transient GitHub/network errors, unstaged local changes, or local
  auto-commits cannot turn an already-ready boot into a launch failure. The
  session ID is intentionally not part of the boot latch. Background watcher
  sync failures never revoke the latch; a successful refresh overwrites the
  marker with the new revision, and a failed refresh preserves the existing
  boot success. If the repository is locally unsafe (for example an
  unresolved conflict), the gate still fails closed until it is repaired.

The canonical update protocol mirrors MyToolbox's `doSync` flow:

1. Clear a stale `index.lock` only when it is older than 60 seconds and no
   live `git` process is working in the repository.
2. Recover an interrupted rebase only when `.git/dotfiles-sync.rebase` marks it
   as one this protocol started. A manual/unmarked rebase is never destroyed.
3. Refuse active merge, rebase, cherry-pick, revert, bisect, detached HEAD,
   unresolved conflict, missing upstream, or non-writable repository state.
4. Fetch with bounded non-interactive Git operations (`GIT_TERMINAL_PROMPT=0`
   and the canonical batch-mode SSH command). Authentication, network, and
   timeout errors are reported with the repository path and retry instruction.
5. Stage all local edits (`git add -A`), refuse staged conflict markers, commit
   as `Auto-sync from <hostname>` when dirty, then rebase onto `@{u}`. A rebase
   failure or conflict is aborted so local edits and commits are preserved; the
   repository is left without an in-progress rebase.
6. Push only when ahead of upstream; a rejected push refetches and retries up
   to three times.
7. Verify the checked-out full revision and branch, no active Git operation or
   unresolved conflict, and `ahead 0 / behind 0` before recording success.

The gate never resets, cleans, stashes, force-pushes, deletes local data, or
commits readiness markers. On interruption it terminates child Git processes,
releases the locks, leaves a retryable repository, and records a failure marker
unless a boot-scoped success latch is already present (that latch is preserved).

## Failure and retry behavior

A timeout, lock failure, auth/network error, Git conflict, missing/unconfigured
`DOTFILES_SYNC_REPO`, missing gate helper, or failed verification returns a
nonzero status and prevents the app/command from starting. The gate prints:

```text
dotfiles-sync-gate: synchronization failed for mymedia: <error>
Repository: /path/to/dotfiles-sync
Retry: dotfiles-sync-gate --app mymedia --repo /path/to/dotfiles-sync
```

and writes the same failure to the host-local log and marker. The launch
wrapper does not fall through after a timer expires. There is no default
offline/stale-data bypass; any future override must be explicit, visible, and
separately reviewed. The failure marker means waiting launchers from the same
attempt observe the same failure instead of starting a second concurrent sync.
After the user fixes connectivity/auth or resolves the conflict, the next
launch starts a new attempt. Once a boot-scoped success latch exists, a later
failed refresh or interruption does not replace it, so later launches continue
passing the local safety check; only a locally unsafe repository or an
invalid/future-schema marker fails closed.

First-run/configuration requirements:

- Set `DOTFILES_SYNC_REPO` to the shared checkout in CommonUI Apps Installer
  (or pass it in the launch environment / service drop-in). The path must be an
  existing absolute Git worktree with a tracked upstream branch and configured
  non-interactive credentials.
- Install or update the gate helper. The installer copies it for generated
  launchers, `make install` targets for `mymedia`, `watchlistd`, `watchers`,
  and `mytoolbox` install `~/.local/bin/dotfiles-sync-gate`, and
  `app_release.py` installs it for gated release components.
- If the helper or configured repo is missing, gated launches fail closed with
  instructions rather than starting against stale data.

## Supported launch paths and consumer inventory

Gated consumers are the components that declare `DOTFILES_SYNC_REPO` in
`release-components.json` or are the `watchlistd` backend fallback: `mymedia`,
`watchlistd`, `watchers`, and `mytoolbox`. Unrelated apps such as
`musicplayer`, `zettelkasten-app`, `everything-search-gui`, and `cliphist-gui`
are not delayed by this gate.

| Launch path | Coverage |
|---|---|
| CommonUI installer generated wrappers and desktop entries | `commonui-installer launch-app --require-sync` runs the shared gate before exec'ing the app; allowed sync components get `--require-sync`, others do not. |
| Tracked `mymedia/*.desktop` templates (`make install`, dev symlinks) | `Exec=dotfiles-sync-gate --app mymedia -- mymedia ...`; release installer generation unwraps the prefix and gates through its wrapper. |
| Tracked `watchers/watchers.desktop` template (`make install`, dev symlinks) | `Exec=dotfiles-sync-gate --app watchers -- watchers gmail view` for the cached-mail viewer and notification app identity; release installer generation wraps and gates it. |
| Systemd user units `watchlistd.service`, `watchers.service`, `mytoolbox.service` | `ExecStartPre=%h/.local/bin/dotfiles-sync-gate --app <id>`; installer drop-ins set `DOTFILES_SYNC_REPO` for services. |
| `make -C mymedia run`, `make -C rclone-go/mytoolbox run`, `make -C rclone-go/mytoolbox dev` | Invoke the gate before the built binary. |
| Root `make run APP=...` (`scripts/app_build.py run_component`) | Gates components detected from the manifest before launching the staged binary. |
| MyToolbox direct startup | `main.go` calls `SyncRequired`, which honors a same-boot gate readiness marker and otherwise performs the mandatory sync and exits on error instead of warning and continuing. |
| Release/dev install targets | `app_release.py`, `make install` for gated apps, and MyToolbox `install.sh` install the helper into the user bin directory. |

### Direct-binary launch gap

Launching a gated binary directly (without the installer wrapper, desktop
entry, service unit, or `make run` target) bypasses these orchestration hooks:
for example `~/.local/bin/mymedia`, `~/.local/bin/watchlistd`,
`~/.local/bin/watchers`, or a direct MyToolbox config with watcher disabled.
The Dolphin/OmniTray plugin integration that reads `rclone-links/` in the
shared checkout is also a separate host-plugin process and is not gated by
these launch paths. MyToolbox's own startup is mandatory when its dotfiles
watcher is enabled and configured, unless the launch gate already recorded a
same-boot readiness success for the same repository.

The smallest uniform app-side hook for a later reviewed change is a shared
startup readiness check called at each native app entrypoint before reading
`DOTFILES_SYNC_REPO` (invoking the same helper/gate or an in-process
equivalent using the same marker/repository lock contract). Until that hook
exists, this document explicitly does not claim direct binary launches or the
Dolphin plugin are protected; use the supported launchers/services above.

## Synthetic regression tests

`tests/python/test_dotfiles_sync_gate.py` covers success before exec,
concurrent launcher coalescing, same-boot success reuse after network failure
and dirty/ahead local edits, auth/network/timeout failure blocking,
stale/mismatched/future/invalid markers, repository lock contention,
merge/rebase conflict preservation, interruption/lock release/retry, missing
repo policy, and desktop/service/dev wiring using only temporary synthetic Git
repositories. `installer-rs/tests/desktop_and_sync_gate.rs` covers wrapper
gating, desktop template unwrapping, fail-closed missing helper behavior, gate
helper copying, and sync-gate path resolution. `tests/python/test_app_release_plan.py` covers root run
gating, and the Go dotfiles watcher tests cover `SyncRequired` plus the
same-boot gate-readiness skip that prevents MyToolbox's startup from running a
second mandatory network sync after `ExecStartPre` passed.
