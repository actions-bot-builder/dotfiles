import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { test } from "node:test";
import { runInNewContext } from "node:vm";
import { fileURLToPath } from "node:url";

const root = dirname(dirname(fileURLToPath(import.meta.url)));
const source = readFileSync(join(root, "libs", "watchers-music.js"), "utf8");

function load() {
  const context = {};
  runInNewContext(source, context, { filename: "watchers-music.js" });
  return context.WatchersMusic;
}

function memoryStorage(initial = {}) {
  const values = new Map(Object.entries(initial));
  return {
    values,
    getItem: key => (values.has(key) ? values.get(key) : null),
    setItem: (key, value) => values.set(key, String(value))
  };
}

function response(body, status = 200) {
  return { ok: status >= 200 && status < 300, status, json: async () => body };
}

test("trackKey matches the Rust canonical key and localDay is one value per local day", () => {
  const music = load();
  assert.equal(music.trackKey(" Sample Track ", "Example Artist"), "spotify:sample track::example artist");
  assert.equal(music.trackKey("Song", "A, B"), "spotify:song::a, b");

  const early = new Date(2026, 4, 6, 0, 5);
  const late = new Date(2026, 4, 6, 23, 55);
  const next = new Date(2026, 4, 7, 0, 5);
  assert.equal(music.localDay(early.getTime()), music.localDay(late.getTime()));
  assert.equal(music.localDay(next.getTime()) - music.localDay(early.getTime()), 1);
});

test("the outbox dedupes by track with the earliest day, bounds itself and honours acks", () => {
  const music = load();
  const storage = memoryStorage();
  const outbox = music.createOutbox({ storage, key: "outbox", limit: 3 });

  outbox.add({ track_id: "spotify:a::b", day: 20 });
  outbox.add({ request_id: "second", track_id: "spotify:c::d", day: 10 });
  outbox.add({ track_id: "spotify:a::b", day: 12 });

  const [merged, untouched] = JSON.parse(JSON.stringify(outbox.read()));
  assert.equal(merged.track_id, "spotify:a::b");
  assert.equal(merged.day, 12, "earliest day wins");
  assert.equal(typeof merged.request_id, "string");
  assert.equal(untouched.request_id, "second");

  outbox.add({ track_id: "spotify:e::f", day: 5 });
  outbox.add({ track_id: "spotify:g::h", day: 4 });
  assert.equal(outbox.read().length, 3, "limit keeps the newest three records");
  assert.equal(outbox.read().at(-1).track_id, "spotify:g::h");

  outbox.add({ track_id: "spotify:i::j", day: 3 });
  const [first] = outbox.read();
  outbox.acknowledge([first.request_id]);
  assert.equal(outbox.read().some(record => record.request_id === first.request_id), false);

  assert.throws(() => outbox.add({ track_id: "", day: 1 }), /Invalid music history record/);
  assert.throws(() => outbox.add({ track_id: "spotify:x::y", day: 1.5 }), /Invalid music history record/);
  assert.throws(() => outbox.add({ track_id: "spotify:x::y", day: 0 }), /Invalid music history record/);
});

test("the client validates transport, JSON, server errors and protocol version", async () => {
  const music = load();

  const posted = [];
  const ok = music.createClient({
    fetchImpl: async (url, options) => {
      posted.push({ url, options });
      return response({ success: true, version: 1, status: { played_count: 2 } });
    }
  });
  const status = await ok.request("status", {});
  assert.equal(status.status.played_count, 2);
  assert.equal(posted[0].url, music.DEFAULT_URL);
  assert.equal(posted[0].options.method, "POST");
  assert.equal(posted[0].options.body, JSON.stringify({ action: "status", payload: {} }));

  const brokenJson = music.createClient({ fetchImpl: async () => ({ ok: true, status: 200, json: async () => { throw new SyntaxError("nope"); } }) });
  await assert.rejects(() => brokenJson.request("status"), /invalid JSON \(200\)/);

  const serverError = music.createClient({ fetchImpl: async () => response({ success: false, error: "store exploded" }, 500) });
  await assert.rejects(() => serverError.request("status"), /store exploded/);

  const unreachable = music.createClient({ fetchImpl: async () => { throw new Error("connection refused"); } });
  await assert.rejects(() => unreachable.request("status"), /Watchers is unreachable: connection refused/);

  const wrongVersion = music.createClient({ fetchImpl: async () => response({ success: true, version: 2 }) });
  await assert.rejects(() => wrongVersion.request("status"), /protocol 2 is not supported/);

  assert.throws(() => music.createClient({}), /needs a fetch implementation/);
});

test("matchEntries batches by 300 and returns results aligned with the input", async () => {
  const music = load();
  const bodies = [];
  const entries = Array.from({ length: 301 }, (_, index) => ({ title: `Track ${index}`, artist: "Artist" }));

  const played = await music.matchEntries(entries, async (action, payload) => {
    bodies.push({ action, payload });
    return {
      results: payload.records.map(record => ({
        request_id: record.request_id,
        played: record.title === "Track 7" || record.title === "Track 250"
      }))
    };
  }, { prefix: "app-match" });

  assert.equal(bodies.length, 2);
  assert.equal(bodies[0].action, "match");
  assert.equal(bodies[0].payload.version, 1);
  assert.equal(bodies[0].payload.records.length, 300);
  assert.equal(bodies[1].payload.records.length, 1);
  assert.ok(bodies[0].payload.records.every(record => record.kind === "spotify"));
  assert.ok(bodies[0].payload.records.every(record => record.request_id.length <= 128));
  assert.equal(played.filter(Boolean).length, 2);
  assert.equal(played[7], true);
  assert.equal(played[250], true);
  assert.equal(played[0], false);

  const none = await music.matchEntries([], async () => { throw new Error("must not be called"); });
  assert.equal(none.length, 0);
});

test("statusSummary renders the counts shown by every consumer", () => {
  const music = load();
  assert.equal(music.statusSummary({ played_count: 12, pending_count: 3 }), "12 listened tracks · 3 pending");
  assert.equal(music.statusSummary({}), "0 listened tracks · 0 pending");
  assert.equal(music.statusSummary(), "0 listened tracks · 0 pending");
});
