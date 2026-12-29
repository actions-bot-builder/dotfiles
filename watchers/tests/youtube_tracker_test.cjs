const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");
const {
  extensionDir,
  eventHook,
  createStorageArea,
  flush,
  waitFor
} = require("./extension_harness.cjs");

const trackerPath = join(extensionDir, "youtube_tracker_sync.js");
const STORAGE_KEY = "yt_subs_tracker_v2";

test("the YouTube tracker syncs local and extension ACK state and answers pull requests", async () => {
  const localMap = new Map([
    [STORAGE_KEY, JSON.stringify({
      aaaaaaaaaaa: { seen: 200, ack: 300 },
      "bad-id": { ack: 50 },
      ccccccccccc: { seen: "not-a-timestamp" }
    })]
  ]);
  const storage = createStorageArea({
    [STORAGE_KEY]: {
      aaaaaaaaaaa: { ack: 100 },
      bbbbbbbbbbb: { seen: 500 }
    }
  });
  const runtimeMessage = eventHook();

  const context = {
    chrome: {
      storage,
      runtime: { onMessage: runtimeMessage }
    },
    localStorage: {
      getItem: (key) => localMap.has(key) ? localMap.get(key) : null,
      setItem: (key, value) => localMap.set(key, String(value)),
      removeItem: (key) => localMap.delete(key)
    },
    console,
    JSON,
    Date,
    Set,
    Promise
  };

  runInNewContext(readFileSync(trackerPath, "utf8"), context, { filename: trackerPath });
  await waitFor(() => {
    const local = JSON.parse(localMap.get(STORAGE_KEY) || "{}");
    return storage.data[STORAGE_KEY]?.aaaaaaaaaaa?.ack === 100 &&
      local.bbbbbbbbbbb?.seen === 500;
  });

  const expected = {
    aaaaaaaaaaa: { ack: 100, seen: 200 },
    bbbbbbbbbbb: { ack: 500, seen: 500 }
  };
  assert.deepEqual(JSON.parse(localMap.get(STORAGE_KEY)), expected);
  assert.deepEqual(storage.data[STORAGE_KEY], expected);
  assert.equal(Object.hasOwn(storage.data[STORAGE_KEY], "bad-id"), false);
  assert.equal(Object.hasOwn(storage.data[STORAGE_KEY], "ccccccccccc"), false);

  localMap.set(STORAGE_KEY, JSON.stringify({
    ddddddddddd: { ack: 700, seen: 700 }
  }));
  const response = await new Promise((resolve) => {
    runtimeMessage.first()({ type: "yt_tracker_pull" }, {}, resolve);
  });
  assert.deepEqual(JSON.parse(JSON.stringify(response)), { ok: true });
  await waitFor(() => storage.data[STORAGE_KEY]?.ddddddddddd?.ack === 700);
  assert.deepEqual(JSON.parse(localMap.get(STORAGE_KEY)), {
    aaaaaaaaaaa: { ack: 100, seen: 200 },
    bbbbbbbbbbb: { ack: 500, seen: 500 },
    ddddddddddd: { ack: 700, seen: 700 }
  });
  await flush(2);
});

test("the YouTube tracker preserves ACKs added while a sync write is in flight", async () => {
  const localMap = new Map([
    [STORAGE_KEY, JSON.stringify({ bbbbbbbbbbb: { ack: 200, seen: 200 } })]
  ]);
  const baseStorage = createStorageArea({});
  let injected = false;
  const storage = {
    onChanged: baseStorage.onChanged,
    local: {
      get: async (keys) => {
        const result = await baseStorage.local.get(keys);
        if (!injected) {
          injected = true;
          await baseStorage.local.set({ [STORAGE_KEY]: { aaaaaaaaaaa: { ack: 100 } } });
        }
        return result;
      },
      set: (values) => baseStorage.local.set(values)
    }
  };
  const runtimeMessage = eventHook();
  const context = {
    chrome: {
      storage,
      runtime: { onMessage: runtimeMessage }
    },
    localStorage: {
      getItem: (key) => localMap.has(key) ? localMap.get(key) : null,
      setItem: (key, value) => localMap.set(key, String(value)),
      removeItem: (key) => localMap.delete(key)
    },
    console,
    JSON,
    Date,
    Set,
    Promise
  };

  runInNewContext(readFileSync(trackerPath, "utf8"), context, { filename: trackerPath });
  await waitFor(() =>
    baseStorage.data[STORAGE_KEY]?.aaaaaaaaaaa?.ack === 100 &&
    baseStorage.data[STORAGE_KEY]?.bbbbbbbbbbb?.ack === 200
  );

  const expected = {
    aaaaaaaaaaa: { ack: 100 },
    bbbbbbbbbbb: { ack: 200, seen: 200 }
  };
  await waitFor(() => {
    const local = JSON.parse(localMap.get(STORAGE_KEY) || "{}");
    return local.aaaaaaaaaaa?.ack === 100 &&
      local.bbbbbbbbbbb?.ack === 200 && local.bbbbbbbbbbb?.seen === 200;
  });
  assert.deepEqual(JSON.parse(localMap.get(STORAGE_KEY)), expected);
  assert.deepEqual(baseStorage.data[STORAGE_KEY], expected);
  assert.equal(injected, true);
});
