// Package watchlist is the headless MyMedia backend.
//
// Rules the code does not state:
//
//   - api/gen.go comes from openapi.yaml, anilist/generated.go from the GraphQL
//     schema; edit those and regenerate.
//   - Never drop what a persisted document holds but this build does not model:
//     watch_orders, library_state and tvmaze_metadata overlay unknown members,
//     and a snapshot carrying one is not rewritten (jsonStructFieldsFor guards
//     the field names). hidden.json and playlist files keep no such guard.
//   - The journal is append-only truth; replay must stay idempotent and
//     order-independent across nodes. Compaction may drop journal bytes only
//     where the snapshot already covers them, and must never change the
//     replayed state. Machine-local values (paths, poster choice, reading
//     dates) are not journaled; playlists and hidden ids live in their sidecars
//     alone. The legacy ITEM_PLAYBACK_SET event still replays but nothing
//     appends it.
//   - Sidecars are written through sidecar.go; the journal appends its own file
//     under its own lock. An item mutation holds the storage lock.
//   - A JSON document written to disk is encoded with json.Deterministic(true):
//     json/v2 iterates maps in random order, and the watchlist revision hashes
//     watch_orders.json and library_state.json byte for byte. writeJSONSidecar
//     and saveLocalState already do; a new writer must too.
//   - Tests run in the sandbox TestMain creates (/dev/shm when available); even
//     a test without useTestStorage must not touch the real config or cache.
package watchlist
