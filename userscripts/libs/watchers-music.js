// Shared Watchers music client.
//
// This file is the single source of truth for the Watchers music protocol used
// by the Spotify extension, the Watchers Discovery custom app and the
// userscripts in this folder. Keep it dependency-free and free of top-level
// side effects: it is concatenated into single-file userscripts and vendored
// into the Spicetify bundles (`make -C apps/watchers spotify-libs`).
var WatchersMusic = (() => {
  "use strict";

  const DEFAULT_URL = "http://127.0.0.1:8788/api/music";
  const PROTOCOL_VERSION = 1;
  const MATCH_BATCH_SIZE = 300;
  const OUTBOX_LIMIT = 10_000;

  function text(value) {
    return String(value ?? "").trim();
  }

  // Canonical play key shared with the Rust side: spotify:<title>::<artist>.
  function trackKey(name, artist) {
    return `spotify:${text(name).toLowerCase()}::${text(artist).toLowerCase()}`;
  }

  // Integer local calendar day; both ends of a local day map to one value.
  function localDay(timestamp) {
    const date = new Date(timestamp);
    return Math.floor(Date.UTC(date.getFullYear(), date.getMonth(), date.getDate()) / 86_400_000);
  }

  function requestId(prefix = "watchers") {
    return `${prefix}-${Date.now()}-${Math.random().toString(36).slice(2, 10)}`;
  }

  function chunk(values, size = MATCH_BATCH_SIZE) {
    const batches = [];
    const limit = Math.max(1, Number(size) || MATCH_BATCH_SIZE);
    for (let index = 0; index < values.length; index += limit) batches.push(values.slice(index, index + limit));
    return batches;
  }

  function matchRecord(entry, id) {
    return {
      request_id: id,
      kind: "spotify",
      title: text(entry?.title),
      artist: text(entry?.artist)
    };
  }

  function statusSummary(status = {}) {
    return `${status.played_count || 0} listened tracks · ${status.pending_count || 0} pending`;
  }

  // fetchImpl must behave like fetch: (url, init) => { ok, status, json(), text() }.
  function createClient({ url = DEFAULT_URL, fetchImpl, timeoutMs = 15_000 } = {}) {
    if (typeof fetchImpl !== "function") throw new Error("createClient needs a fetch implementation.");

    async function request(action, payload = {}) {
      const body = JSON.stringify({ action, payload });
      let response;
      try {
        response = await fetchImpl(url, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          cache: "no-store",
          body,
          timeoutMs
        });
      } catch (error) {
        throw new Error(`Watchers is unreachable: ${error?.message || error}`);
      }

      let data;
      try {
        data = await response.json();
      } catch (_error) {
        throw new Error(`Watchers returned invalid JSON (${response.status}).`);
      }
      if (!response.ok || data?.success !== true) {
        throw new Error(data?.error || `Watchers returned HTTP ${response.status}.`);
      }
      if (data.version !== undefined && data.version !== PROTOCOL_VERSION) {
        throw new Error(`Watchers protocol ${data.version} is not supported (expected ${PROTOCOL_VERSION}).`);
      }
      return data;
    }

    return { request, url };
  }

  // Bounded localStorage-backed queue. Records are deduplicated by track id and
  // keep the earliest day, matching the Rust importer.
  function createOutbox({ storage, key, limit = OUTBOX_LIMIT } = {}) {
    if (!storage || !key) throw new Error("createOutbox needs storage and key.");

    function read() {
      try {
        const records = JSON.parse(storage.getItem(key) || "[]");
        return Array.isArray(records) ? records : [];
      } catch (_error) {
        return [];
      }
    }

    function write(records) {
      const bounded = (Array.isArray(records) ? records : []).slice(-limit);
      try {
        storage.setItem(key, JSON.stringify(bounded));
      } catch (_error) {}
      return bounded;
    }

    function add(record) {
      const trackId = text(record?.track_id);
      const day = Number(record?.day);
      if (!trackId || !Number.isSafeInteger(day) || day <= 0) {
        throw new Error("Invalid music history record.");
      }
      const records = read();
      const existing = records.find(item => item.track_id === trackId);
      if (existing) existing.day = Math.min(existing.day, day);
      else records.push({ request_id: text(record.request_id) || requestId("play"), track_id: trackId, day });
      return write(records);
    }

    function acknowledge(acks) {
      const accepted = acks instanceof Set ? acks : new Set(Array.isArray(acks) ? acks : []);
      return write(read().filter(record => !accepted.has(record.request_id)));
    }

    return { read, write, add, acknowledge, size: () => read().length };
  }

  // Matches entries by title/artist and returns a boolean[] aligned with the
  // input, batching the requests so the payload stays bounded.
  async function matchEntries(entries, request, { batchSize = MATCH_BATCH_SIZE, prefix = "match" } = {}) {
    const list = Array.isArray(entries) ? entries : [];
    const played = [];
    let offset = 0;

    for (const batch of chunk(list, batchSize)) {
      const records = batch.map((entry, index) => matchRecord(entry, requestId(`${prefix}-${offset + index}`)));
      const response = await request("match", { version: PROTOCOL_VERSION, records });
      const results = new Map((response.results || []).map(result => [result.request_id, result.played === true]));
      for (const record of records) played.push(results.get(record.request_id) === true);
      offset += batch.length;
    }

    return played;
  }

  return {
    DEFAULT_URL,
    MATCH_BATCH_SIZE,
    OUTBOX_LIMIT,
    PROTOCOL_VERSION,
    chunk,
    createClient,
    createOutbox,
    localDay,
    matchEntries,
    requestId,
    statusSummary,
    trackKey
  };
})();
