// ==UserScript==
// @name         Watchers Music Status
// @namespace    https://github.com/actions-bot-builder/dotfiles
// @version      1.0.0
// @description  Shows the local Watchers listening database state on the Spotify web player.
// @match        https://open.spotify.com/*
// @grant        GM_xmlhttpRequest
// @connect      127.0.0.1
// @run-at       document-idle
// ==/UserScript==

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

;
(() => {
  "use strict";

  const REFRESH_MS = 30_000;

  // GM_xmlhttpRequest bypasses the mixed-content and CORS rules that block a
  // direct https -> http://127.0.0.1 fetch from the web player.
  function gmFetch(url, options = {}) {
    return new Promise((resolve, reject) => {
      GM_xmlhttpRequest({
        method: options.method || "GET",
        url,
        headers: options.headers || {},
        data: options.body,
        timeout: options.timeoutMs || 15_000,
        onload: response => resolve({
          ok: response.status >= 200 && response.status < 300,
          status: response.status,
          json: async () => JSON.parse(response.responseText)
        }),
        onerror: () => reject(new Error("Watchers is unreachable")),
        ontimeout: () => reject(new Error("Watchers request timed out"))
      });
    });
  }

  const client = WatchersMusic.createClient({ fetchImpl: gmFetch });

  function mount() {
    const pill = document.createElement("button");
    pill.type = "button";
    pill.id = "watchers-music-status";
    pill.textContent = "Watchers: checking…";
    pill.style.cssText = [
      "position:fixed", "right:16px", "bottom:88px", "z-index:2147483647",
      "padding:6px 10px", "border:1px solid #3a3a3a", "border-radius:999px",
      "background:#181818", "color:#b3b3b3", "font:600 11px/1.4 system-ui,sans-serif",
      "cursor:pointer", "box-shadow:0 4px 14px rgba(0,0,0,.4)"
    ].join(";");
    pill.title = "Click to sync Watchers now";

    let busy = false;
    const render = state => {
      if (state.ok) {
        pill.textContent = `Watchers: ${WatchersMusic.statusSummary(state.status)}`;
        pill.style.color = "#b3b3b3";
        pill.style.borderColor = "#3a3a3a";
      } else {
        pill.textContent = "Watchers: offline";
        pill.style.color = "#ff7777";
        pill.style.borderColor = "#7a3030";
      }
    };

    const refresh = async () => {
      try {
        const result = await client.request("status");
        render({ ok: true, status: result.status || {} });
      } catch (_error) {
        render({ ok: false });
      }
    };

    pill.addEventListener("click", async () => {
      if (busy) return;
      busy = true;
      pill.textContent = "Watchers: syncing…";
      try {
        await client.request("sync_now");
      } catch (_error) {}
      busy = false;
      await refresh();
    });

    document.body.appendChild(pill);
    void refresh();
    setInterval(() => { void refresh(); }, REFRESH_MS);
  }

  if (document.body) mount();
  else document.addEventListener("DOMContentLoaded", mount, { once: true });
})();
