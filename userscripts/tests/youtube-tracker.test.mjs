import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { runInNewContext } from "node:vm";
import { readFile } from "node:fs/promises";
import { test } from "node:test";

const source = readFileSync(new URL("../libs/youtube-tracker.js", import.meta.url), "utf8");

function loadTracker() {
  const context = { URL, Date, Object, Number, Math, Set, Promise, setTimeout, clearTimeout };
  runInNewContext(source, context, { filename: "youtube-tracker.js" });
  return context.WatchersYouTubeTracker;
}

function plain(value) {
  return JSON.parse(JSON.stringify(value));
}

test("legacy URL-keyed tracker entries migrate to canonical video IDs", () => {
  const tracker = loadTracker();
  const result = tracker.normalize({
    "https://www.youtube.com/watch?v=aaaaaaaaaaa": { seen: 1 },
    "https://youtu.be/bbbbbbbbbbb": { ack: 2 },
    "bad-id": { ack: 3 }
  }, 1000);

  assert.deepEqual(plain(result.entries), {
    aaaaaaaaaaa: { seen: 1, ack: 1 },
    bbbbbbbbbbb: { ack: 2 }
  });
  assert.deepEqual(Object.keys(result.entries).every((id) => /^[\w-]{11}$/.test(id)), true);
  assert.equal(Object.keys(result).some((key) => key.includes("youtube.com") || key.includes("youtu.be")), false);
});

test("seen records expire after 30 days while ACK-only records remain", () => {
  const tracker = loadTracker();
  const now = 40 * 24 * 60 * 60 * 1000;
  const state = tracker.normalize({
    data_revision: 1,
    entries: {
      aaaaaaaaaaa: { ack: 1, seen: 1 },
      bbbbbbbbbbb: { ack: 1 },
      ccccccccccc: { seen: now - tracker.SEEN_RETENTION_MS + 1 },
      ddddddddddd: { seen: now + 1000 }
    }
  }, now);

  assert.deepEqual(Object.keys(state.entries).sort(), [
    "bbbbbbbbbbb",
    "ccccccccccc",
    "ddddddddddd"
  ]);
  assert.equal(state.entries.bbbbbbbbbbb.ack, 1);
});

test("shared merges retain ACK and SEEN information without storing full URLs", () => {
  const tracker = loadTracker();
  const merged = tracker.merge(
    { data_revision: 1, entries: { aaaaaaaaaaa: { ack: 50, local_extra: true } } },
    { data_revision: 1, entries: { aaaaaaaaaaa: { seen: 80 }, bbbbbbbbbbb: { ack: 90 } } },
    100
  );

  assert.deepEqual(plain(merged.entries), {
    aaaaaaaaaaa: { ack: 50, seen: 80, local_extra: true },
    bbbbbbbbbbb: { ack: 90 }
  });
});

test("future and corrupt revisions preserve unknown data and refuse mutations", () => {
  const tracker = loadTracker();
  for (const data_revision of [2, -1, 1.5, true, "1"]) {
    const raw = {
      data_revision,
      future_field: { preserved: true },
      entries: { aaaaaaaaaaa: { ack: 100, future_status: "kept" } }
    };
    const normalized = tracker.normalize(raw, 200);
    assert.equal(tracker.canWrite(raw), false);
    assert.equal(tracker.mark(raw, "bbbbbbbbbbb", "seen", 200), null);
    assert.deepEqual(plain(normalized.future_field), raw.future_field);
    assert.equal(normalized.entries.aaaaaaaaaaa.future_status, "kept");
  }
});

test("the browser build declares the canonical tracker library as a userscript dependency", async () => {
  const { scriptDependencies } = await import("../build.mjs");
  const source = await readFile(new URL("../src/youtube-subscriptions.user.js", import.meta.url), "utf8");
  assert.deepEqual(scriptDependencies(source), ["libs/youtube-tracker.js"]);
});
