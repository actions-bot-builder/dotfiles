# MyMedia Chrome bookmark integration

## Ownership and synchronization

MyMedia's Bookmarks tab and Watchlist bookmark importer use one application-owned
`BookmarkService`. It owns the bridge client, local outbox, profile binding,
snapshot reconciliation, optimistic display state, batch scheduling and request
recovery. The Bookmarks tab and importer own presentation and import decisions.

Chrome remains the bookmark database. MyMedia reads an authoritative tree from
the Watchers extension and makes changes only through `chrome.bookmarks`. Google
Chrome Sync remains the only cross-device bookmark synchronization mechanism.
MyMedia also records its local operation history in the shared MyMedia config
tree so each machine can show what happened elsewhere. That journal is an audit
and recovery record; remote entries are read only and never replayed on another
machine.

The flow is:

```text
MyMedia BookmarkService
  -> Watchers Unix socket
  -> Watchers media daemon
  -> Chrome Native Messaging host
  -> Watchers extension service worker
  -> chrome.bookmarks API
  -> Chrome Sync
```

Watchers supports one active browser profile connection at a time. The daemon
rejects an additional bridge connection and only forwards requests whose profile
and session match the active bridge.
Large bookmark trees are split into 512 KiB Native Messaging chunks and reassembled
before Watchers publishes a new snapshot. Incomplete or stale chunks never replace
the last complete tree.

## Profile identity and offline reads

The extension creates a UUID in `chrome.storage.local` and includes it with
snapshots, requests and receipts. It is not stored in `chrome.storage.sync`.
Bookmark IDs are scoped to this profile. If extension storage is cleared or the
extension is reinstalled, a new UUID is created; queued work stays bound to its
old UUID and is never assigned to the new identity automatically.

MyMedia saves the last observed UUID in its local XDG data directory. An offline
Chromium bookmark file can be displayed and used for import discovery, but it
does not prove which live extension profile owns those entries. Entries loaded
from a file have no verified live profile and cannot be mutated. An empty live
Chrome tree is a valid authoritative snapshot and is kept distinct from an
uninitialized snapshot or a read-only offline file.

## Shared bookmark event journal

Each machine appends to its own JSONL file at
`$XDG_CONFIG_HOME/mymedia/bookmark-events/<hostname>.jsonl` (normally under
`~/.config/mymedia/bookmark-events/`). This is separate from Watchlistd's
`events/` directory, whose records use a different schema. Keep
`bookmark-events/` in the same config synchronization flow as the Watchlistd
JSONL files to make remote events visible on other machines.

An event records a stable operation ID, origin hostname, per-host sequence,
Lamport clock, timestamp, Chrome profile UUID and the operation's full latest
state. The per-host file is append only. A local cross-process lock serializes
writers, each append is flushed and synced before MyMedia updates its in-memory
view, and a 2 second poll notices files arriving through config synchronization.
The legacy local outbox at `$XDG_DATA_HOME/mymedia/bookmark_outbox.json` is
imported once into the local host journal and retained as a backup.

Only operations whose origin hostname is this machine and whose saved Chrome
profile UUID matches the connected extension can be dispatched. Other machines
display remote operation events as read only history, even if a bookmark ID or
URL happens to match locally. Chrome Sync carries actual bookmark changes.

The event parser validates schema, operation IDs, actions, profile identity,
bookmark identity, timestamps and state transitions. Profile-less legacy entries
are preserved as `needs_review`; they are never rebound to the first browser that
connects. Malformed complete lines are left in place and disable mutations rather
than being silently discarded. An incomplete final line is ignored during
replay; the next local append preserves that fragment in a `.torn-*` recovery
file before repairing the journal tail. Operations and their transition history
are retained; snapshot reconciliation marks an event resolved instead of
deleting its history.

The main operation states are:

| State | Behavior |
| --- | --- |
| Pending | Persisted and eligible only on the originating machine and matching profile. |
| Applying | Persisted before dispatch. Restart makes creates outcome unknown and returns identity-checked deletes to Pending. |
| Applied / Not found | Chrome acknowledged the change or the exact delete target was already absent. |
| Retryable failure | Retried on a new matching bridge session or explicitly by the user. |
| Permanent failure | Invalid or rejected operation; not retried automatically. |
| Conflict | The selected bookmark changed or a newer snapshot contradicts the result. |
| Profile mismatch | Waits for the original profile; it is never rebound. |
| Outcome unknown | Chrome may have acted; creation is never blindly repeated. |
| Needs review | Legacy or ambiguous work requires user action. |
| Cancelled | An unsent operation was cancelled, or an unresolved record was dismissed. |

Batches are delayed 500 ms, contain at most 100 operations, and have a 10 second
response timeout. Individual results are correlated by request ID, profile,
bridge session and operation ID. A late response can resolve an operation after
timeout without clearing a newer batch. Unanswered creates become
`outcome_unknown`; exact-identity deletes can safely be retried because the
extension validates the bookmark ID and full original identity again.

## Creation and deletion safety

Each explicit create receives a fresh operation ID. The extension records a
durable `started` intent before calling Chrome. A confirmed receipt is retained
without age-based expiry. Replaying a completed operation returns its recorded
outcome; if that bookmark was later deleted, the result is `applied_missing` and
Chrome is not called again. If execution began but its result cannot be proven,
the operation remains ambiguous and is not recreated. This avoids silent
resurrection and duplicate creation but does not provide exactly-once execution.

Creation targets the live, writable Other bookmarks folder identified by
`folderType: "other"` and `syncing: true`. There is no hardcoded folder ID or
fallback to a local-only folder. The account-backed folder metadata is available
in Chrome 134 and later, which is the extension's declared minimum version.
`syncing` means account-backed storage membership; it does not confirm that a
remote device has received a change.

Delete requests include profile UUID, Chrome bookmark ID, parent ID, URL, title
and original creation timestamp. The extension checks all of these fields and
managed status immediately before deleting that ID. It never searches for a
replacement by URL or media ID. Chrome does not expose an atomic
compare-and-delete operation, so a small race remains between validation and
the API call. Chrome API rejections and changed identities are reported rather
than converted to success.

## Watchlist import behavior

Candidate grouping uses IMDb IDs only as media identities. Each candidate keeps
the identities of all source Chrome bookmark instances, and the importer lets
the user choose one when multiple bookmarks point to the same title.

Importing into Watchlist leaves the bookmark in Chrome by default. Import and
delete queues deletion of the selected bookmark only after the Watchlist daemon
confirms a successful import. Offline queued imports keep the Chrome bookmark.
The importer also supports explicit deletion without importing and creation
through the shared service. Both interfaces receive the same live snapshots and
optimistic operation state.

## Installation and availability

Load the unpacked extension from `watchers/chrome-media-extension` in
`chrome://extensions`, enable Developer mode, and copy its extension ID. Install
the native host with:

```sh
watchers media install-host <extension-id>
```

Reload the extension after changing its source or manifest. The extension uses
`chrome.storage.local` for profile identity and operation receipts, including
the `unlimitedStorage` permission so completed local receipts do not expire
because of the default storage quota.

Chrome must be running for the extension and native host to operate. A Manifest
V3 service worker can restart while Chrome is open, and its native messaging
connection can keep it alive while the browser process runs. Neither the worker
nor the extension can operate after Chrome exits. Pending MyMedia operations
remain local and wait for Chrome to reconnect. This implementation does not
change Chrome policies or launch Chrome in the background.

## Verification and limits

Automated tests cover extension API behavior with mocks, C++ persistence and
service recovery, Rust protocol correlation, and Chromium JSON parsing. These
tests do not establish live Chrome Sync behavior. Live and cross-device checks
must use disposable bookmarks and should verify create, delete, reconnect,
profile mismatch, remote delete/re-add and stale-operation cases. Chrome Sync
does not expose a complete remote mutation history or a synchronization barrier,
so MyMedia cannot promise global mutation ordering or immediate delivery to
every device.
