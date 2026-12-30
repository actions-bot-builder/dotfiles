(() => {
  const Tracker = WatchersYouTubeTracker;
  const STORAGE_KEY = Tracker.STORAGE_KEY;
  const LEGACY_STORAGE_KEY = Tracker.LEGACY_STORAGE_KEY;

  function readLocalState() {
    const currentRaw = localStorage.getItem(STORAGE_KEY);
    const legacyRaw = localStorage.getItem(LEGACY_STORAGE_KEY);
    const current = currentRaw ? JSON.parse(currentRaw) : Tracker.empty();
    const legacy = legacyRaw ? JSON.parse(legacyRaw) : null;
    return legacy ? Tracker.merge(current, legacy) : Tracker.normalize(current);
  }

  function writeLocalState(state) {
    if (!Tracker.canWrite(state)) return false;
    const currentRaw = localStorage.getItem(STORAGE_KEY);
    if (currentRaw) {
      try {
        if (!Tracker.canWrite(JSON.parse(currentRaw))) return false;
      } catch {
        return false;
      }
    }
    const normalized = Tracker.normalize(state);
    localStorage.setItem(STORAGE_KEY, JSON.stringify(normalized));
    localStorage.removeItem(LEGACY_STORAGE_KEY);
    return true;
  }

  async function sendOperation(operation, videoId, state) {
    return chrome.runtime.sendMessage({
      type: "youtube_tracker_operation",
      operation,
      videoId,
      state
    });
  }

  async function syncNow() {
    const state = readLocalState();
    const result = await sendOperation("merge", null, state);
    if (!result?.ok || !result.state) {
      throw new Error(result?.error || "Could not synchronize YouTube tracker state.");
    }
    writeLocalState(result.state);
    Tracker.publishState(window, result.state);
    return { ok: true, count: Object.keys(result.state.entries).length, state: result.state };
  }

  Tracker.listenForPageRequests(window, async (message) => {
    if (!["get", "merge", "ack", "seen"].includes(message.operation)) {
      return { ok: false, error: "Unsupported tracker operation." };
    }
    if (message.operation === "merge" &&
        (!message.state || typeof message.state !== "object" || Array.isArray(message.state))) {
      return { ok: false, error: "Invalid tracker state." };
    }
    const result = await sendOperation(message.operation, message.videoId, message.state);
    if (result?.ok && result.state) {
      writeLocalState(result.state);
      Tracker.publishState(window, result.state);
    }
    return result;
  });

  chrome.storage.onChanged.addListener((changes, areaName) => {
    if (areaName !== "local" || !changes[STORAGE_KEY]?.newValue) return;
    const state = Tracker.normalize(changes[STORAGE_KEY].newValue);
    try {
      writeLocalState(state);
    } catch (error) {
      console.warn("[Watchers] Could not update YouTube page tracker cache.", error);
    }
    Tracker.publishState(window, state);
  });

  chrome.runtime.onMessage.addListener((message, _sender, sendResponse) => {
    if (message?.type !== "yt_tracker_pull") return;
    syncNow().then(
      sendResponse,
      (error) => sendResponse({ ok: false, error: error?.message || "Tracker sync failed." })
    );
    return true;
  });

  syncNow().catch((error) => {
    console.warn("[Watchers] Initial YouTube tracker sync failed.", error);
  });
})();
