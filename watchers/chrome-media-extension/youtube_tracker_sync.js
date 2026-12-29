(() => {
  const STORAGE_KEY = "yt_subs_tracker_v2";
  const VIDEO_ID_RE = /^[a-zA-Z0-9_-]{11}$/;

  let syncing = false;

  function sanitizeMap(raw) {
    const out = {};
    if (!raw || typeof raw !== "object" || Array.isArray(raw)) return out;
    for (const [id, entry] of Object.entries(raw)) {
      if (!VIDEO_ID_RE.test(id) || !entry || typeof entry !== "object" || Array.isArray(entry)) {
        continue;
      }
      const clean = {};
      if (Number.isFinite(entry.ack) && entry.ack > 0) clean.ack = entry.ack;
      if (Number.isFinite(entry.seen) && entry.seen > 0) clean.seen = entry.seen;
      if (clean.seen && !clean.ack) clean.ack = clean.seen;
      if (clean.ack || clean.seen) out[id] = clean;
    }
    return out;
  }

  function mergeMaps(localMap, extMap) {
    const merged = {};
    let changedLocal = false;
    let changedExt = false;
    const ids = new Set([...Object.keys(localMap), ...Object.keys(extMap)]);
    for (const id of ids) {
      const a = localMap[id];
      const b = extMap[id];
      const next = {};
      if (a?.ack && b?.ack) next.ack = Math.min(a.ack, b.ack);
      else if (a?.ack || b?.ack) next.ack = a?.ack || b?.ack;
      if (a?.seen && b?.seen) next.seen = Math.min(a.seen, b.seen);
      else if (a?.seen || b?.seen) next.seen = a?.seen || b?.seen;
      if (next.seen && !next.ack) next.ack = next.seen;
      merged[id] = next;
      if ((a?.ack || 0) !== (next.ack || 0) || (a?.seen || 0) !== (next.seen || 0)) {
        changedLocal = true;
      }
      if ((b?.ack || 0) !== (next.ack || 0) || (b?.seen || 0) !== (next.seen || 0)) {
        changedExt = true;
      }
    }
    return { merged, changedLocal, changedExt };
  }

  function readLocal() {
    try {
      const raw = localStorage.getItem(STORAGE_KEY);
      return sanitizeMap(raw ? JSON.parse(raw) : {});
    } catch {
      return {};
    }
  }

  async function syncNow() {
    if (syncing) return { ok: true, skipped: true };
    syncing = true;
    try {
      const localMap = readLocal();
      const stored = await chrome.storage.local.get(STORAGE_KEY);
      const extMap = sanitizeMap(stored?.[STORAGE_KEY]);
      const { merged, changedLocal, changedExt } = mergeMaps(localMap, extMap);
      if (changedLocal) {
        try {
          localStorage.setItem(STORAGE_KEY, JSON.stringify(merged));
        } catch {}
      }
      let finalMerged = merged;
      let finalChangedLocal = changedLocal;
      let finalChangedExt = changedExt;
      if (changedExt) {
        // Re-read storage before writing so ACKs saved from the popup between
        // our first read and this write are merged instead of overwritten.
        const latestStored = await chrome.storage.local.get(STORAGE_KEY);
        const latestExtMap = sanitizeMap(latestStored?.[STORAGE_KEY]);
        const final = mergeMaps(merged, latestExtMap);
        finalMerged = final.merged;
        finalChangedLocal = changedLocal || final.changedLocal;
        finalChangedExt = final.changedExt;
        if (final.changedLocal) {
          try {
            localStorage.setItem(STORAGE_KEY, JSON.stringify(final.merged));
          } catch {}
        }
        if (final.changedExt) {
          await chrome.storage.local.set({ [STORAGE_KEY]: final.merged });
        }
      }
      return {
        ok: true,
        count: Object.keys(finalMerged).length,
        changedLocal: finalChangedLocal,
        changedExt: finalChangedExt
      };
    } finally {
      syncing = false;
    }
  }

  // Only sync on explicit request from the popup so YouTube tab state is never
  // silently imported or overwritten in the background.
  chrome.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
    if (msg?.type === "yt_tracker_pull") {
      syncNow().then(
        (result) => sendResponse(result),
        (err) => sendResponse({ ok: false, error: err?.message || "Sync failed." })
      );
      return true;
    }
  });
})();
