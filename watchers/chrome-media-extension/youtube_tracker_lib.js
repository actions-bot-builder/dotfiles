(() => {
  const STORAGE_KEY = "yt_subs_tracker_v3";
  const LEGACY_STORAGE_KEY = "yt_subs_tracker_v2";
  const DATA_REVISION = 1;
  const SEEN_RETENTION_MS = 30 * 24 * 60 * 60 * 1000;
  const MAX_REVISION = Number.MAX_SAFE_INTEGER;
  const VIDEO_ID_RE = /^[a-zA-Z0-9_-]{11}$/;
  const BRIDGE_CHANNEL = "watchers-youtube-tracker-v1";
  let nextRequestId = 0;

  function revisionOf(raw) {
    if (!raw || typeof raw !== "object" || !Object.hasOwn(raw, "data_revision")) return 0;
    const revision = raw.data_revision;
    return Number.isSafeInteger(revision) && revision >= 0 ? revision : MAX_REVISION;
  }

  function canWrite(raw) {
    return revisionOf(raw) <= DATA_REVISION;
  }

  function videoIdFrom(value) {
    if (typeof value !== "string") return null;
    if (VIDEO_ID_RE.test(value)) return value;
    try {
      const url = new URL(value, "https://www.youtube.com");
      const host = url.hostname.toLowerCase();
      if (host === "youtu.be") {
        const id = url.pathname.split("/").filter(Boolean)[0];
        return VIDEO_ID_RE.test(id || "") ? id : null;
      }
      if (!["youtube.com", "www.youtube.com", "m.youtube.com", "music.youtube.com"].includes(host)) {
        return null;
      }
      const id = url.pathname === "/watch"
        ? url.searchParams.get("v")
        : url.pathname.match(/^\/(?:shorts|live|embed)\/([^/]+)/)?.[1];
      return VIDEO_ID_RE.test(id || "") ? id : null;
    } catch {
      return null;
    }
  }

  function validTimestamp(value) {
    return Number.isFinite(value) && value > 0;
  }

  function mergeEntries(first, second) {
    const merged = { ...first, ...second };
    for (const field of ["ack", "seen"]) {
      const a = first?.[field];
      const b = second?.[field];
      if (validTimestamp(a) && validTimestamp(b)) merged[field] = Math.min(a, b);
      else if (validTimestamp(a)) merged[field] = a;
      else if (validTimestamp(b)) merged[field] = b;
      else delete merged[field];
    }
    if (merged.seen && !merged.ack) merged.ack = merged.seen;
    return merged;
  }

  function normalize(raw, now = Date.now()) {
    const source = raw && typeof raw === "object" && !Array.isArray(raw) ? raw : {};
    const storedEntries = source.entries && typeof source.entries === "object" && !Array.isArray(source.entries)
      ? source.entries
      : source;
    const entries = {};
    const extras = {};
    const wrapper = storedEntries !== source;

    for (const [key, value] of Object.entries(source)) {
      if (key === "data_revision" || key === "entries") continue;
      if (!wrapper && videoIdFrom(key)) continue;
      extras[key] = value;
    }

    for (const [key, value] of Object.entries(storedEntries)) {
      const videoId = videoIdFrom(key);
      if (!videoId || !value || typeof value !== "object" || Array.isArray(value)) continue;
      const entry = { ...value };
      if (validTimestamp(entry.ack)) {
        // Keep the timestamp.
      } else {
        delete entry.ack;
      }
      if (validTimestamp(entry.seen)) {
        if (now >= entry.seen && now - entry.seen >= SEEN_RETENTION_MS) continue;
      } else {
        delete entry.seen;
      }
      if (entry.seen && !entry.ack) entry.ack = entry.seen;
      if (Object.keys(entry).length === 0) continue;
      entries[videoId] = entries[videoId]
        ? mergeEntries(entries[videoId], entry)
        : entry;
    }

    const revision = revisionOf(source);
    return {
      ...extras,
      data_revision: revision > DATA_REVISION ? revision : DATA_REVISION,
      entries
    };
  }

  function empty() {
    return { data_revision: DATA_REVISION, entries: {} };
  }

  function merge(first, second, now = Date.now()) {
    const a = normalize(first, now);
    const b = normalize(second, now);
    const entries = { ...a.entries };
    for (const [id, entry] of Object.entries(b.entries)) {
      entries[id] = entries[id] ? mergeEntries(entries[id], entry) : entry;
    }
    return {
      ...a,
      ...b,
      data_revision: Math.max(a.data_revision, b.data_revision),
      entries
    };
  }

  function status(raw, value) {
    const videoId = videoIdFrom(value);
    const entry = videoId ? normalize(raw).entries[videoId] : null;
    if (!entry) return "new";
    if (entry.seen) return "seen";
    if (entry.ack) return "ack";
    return "new";
  }

  function mark(raw, value, kind, now = Date.now()) {
    const videoId = videoIdFrom(value);
    if (!videoId || !["ack", "seen"].includes(kind) || !canWrite(raw)) return null;
    const state = normalize(raw, now);
    const entry = state.entries[videoId] || {};
    if (kind === "ack" && (entry.ack || entry.seen)) return null;
    if (kind === "seen" && entry.seen) return null;
    entry[kind] = now;
    if (kind === "seen" && !entry.ack) entry.ack = now;
    state.entries[videoId] = entry;
    return state;
  }

  function reset(raw, value, now = Date.now()) {
    const videoId = videoIdFrom(value);
    if (!videoId || !canWrite(raw)) return null;
    const state = normalize(raw, now);
    if (!Object.hasOwn(state.entries, videoId)) return null;
    delete state.entries[videoId];
    return state;
  }

  function isAcknowledged(raw, value) {
    const videoId = videoIdFrom(value);
    const entry = videoId ? normalize(raw).entries[videoId] : null;
    return Boolean(entry?.ack || entry?.seen);
  }

  function createPageBridge(targetWindow, origin = targetWindow.location.origin, timeoutMs = 2000) {
    function onMessage(event, callback) {
      if (event.source !== targetWindow || event.origin !== origin ||
          event.data?.channel !== BRIDGE_CHANNEL) return;
      callback(event.data);
    }

    return {
      request(operation, videoId, state) {
        const requestId = `${Date.now()}-${++nextRequestId}`;
        return new Promise((resolve) => {
          const finish = (result) => {
            clearTimeout(timer);
            targetWindow.removeEventListener("message", listener);
            resolve(result);
          };
          const listener = (event) => onMessage(event, (message) => {
            if (message.kind === "response" && message.requestId === requestId) finish(message.result);
          });
          const timer = setTimeout(() => finish(null), timeoutMs);
          targetWindow.addEventListener("message", listener);
          targetWindow.postMessage({
            channel: BRIDGE_CHANNEL,
            kind: "request",
            requestId,
            operation,
            videoId,
            state
          }, origin);
        });
      },
      onState(callback) {
        const listener = (event) => onMessage(event, (message) => {
          if (message.kind === "state") callback(normalize(message.state));
        });
        targetWindow.addEventListener("message", listener);
        return () => targetWindow.removeEventListener("message", listener);
      }
    };
  }

  function listenForPageRequests(targetWindow, handler, origin = targetWindow.location.origin) {
    const listener = async (event) => {
      const message = event.data;
      if (event.source !== targetWindow || event.origin !== origin ||
          message?.channel !== BRIDGE_CHANNEL || message.kind !== "request" ||
          typeof message.requestId !== "string") return;
      let result;
      try {
        result = await handler(message);
      } catch (error) {
        result = { ok: false, error: error?.message || "Tracker request failed." };
      }
      targetWindow.postMessage({
        channel: BRIDGE_CHANNEL,
        kind: "response",
        requestId: message.requestId,
        result
      }, origin);
    };
    targetWindow.addEventListener("message", listener);
    return () => targetWindow.removeEventListener("message", listener);
  }

  function publishState(targetWindow, state, origin = targetWindow.location.origin) {
    targetWindow.postMessage({
      channel: BRIDGE_CHANNEL,
      kind: "state",
      state: normalize(state)
    }, origin);
  }

  globalThis.WatchersYouTubeTracker = Object.freeze({
    STORAGE_KEY,
    LEGACY_STORAGE_KEY,
    DATA_REVISION,
    SEEN_RETENTION_MS,
    videoIdFrom,
    revisionOf,
    canWrite,
    normalize,
    empty,
    merge,
    status,
    mark,
    reset,
    isAcknowledged,
    createPageBridge,
    listenForPageRequests,
    publishState
  });
})();
