const slider = document.getElementById("volume");
const valueLabel = document.getElementById("volume-value");
const siteLabel = document.getElementById("site");
const statusLabel = document.getElementById("status");
const resetButton = document.getElementById("reset");
const spotifyDownloadButton = document.getElementById("spotify-download");
const spotifyDownloadStatus = document.getElementById("spotify-download-status");
const keyjumpActivationShortcut = document.getElementById("keyjump-activation-shortcut");
const keyjumpNewTabShortcut = document.getElementById("keyjump-new-tab-shortcut");
const keyjumpAutoTrigger = document.getElementById("keyjump-auto-trigger");
const keyjumpActivateNewTab = document.getElementById("keyjump-activate-new-tab");
const keyjumpIgnoreWhileInputFocused = document.getElementById("keyjump-ignore-while-input-focused");
const keyjumpConfigStatus = document.getElementById("keyjump-config-status");
const ytList = document.getElementById("yt-subs-list");
const ytStatus = document.getElementById("yt-subs-status");
const ytRefreshBtn = document.getElementById("yt-refresh");
const ytSyncBtn = document.getElementById("yt-sync");
const ytCounts = document.getElementById("yt-counts");
const popoutBtn = document.getElementById("popout-btn");

const popupParams = new URLSearchParams(location.search);
const isPopout = popupParams.get("popout") === "1";
const rawPopoutTabId = popupParams.get("tabId");
const popoutTabId = rawPopoutTabId !== null && /^\d+$/.test(rawPopoutTabId) ? Number(rawPopoutTabId) : null;
if (isPopout) document.documentElement.classList.add("is-popout");

const Tracker = WatchersYouTubeTracker;
const YT_TRACKER_STORAGE_KEY = Tracker.STORAGE_KEY;
const YT_HOVER_ACK_MS = 400;
let ytStateMap = {};
let ytStateLoadPromise = null;
let ytSaveChain = Promise.resolve();
let ytHoverTimer = null;
let ytHoverVideoId = null;
let ytRenderedSignature = "";
let ytLoadGen = 0;
let ytPointerVideoId = null;

let activeTabId = null;
let activeHostname = null;

let applyTimer = null;
let applyInFlight = false;
let pendingVolume = null;
let applyErrorShown = false;
let applyGeneration = 0;

const QUIET_MS = 400;
let quietTimer = null;
let pendingApplyError = null;

function setStatus(message, isError = false) {
  if (!isError) {
    statusLabel.textContent = "";
    statusLabel.dataset.error = "false";
    return;
  }
  statusLabel.textContent = message;
  statusLabel.dataset.error = "true";
}

async function sendVolumeMessage(type, volume) {
  return chrome.runtime.sendMessage({
    type,
    hostname: activeHostname,
    tab_id: activeTabId,
    volume
  });
}

function displayVolume(volume) {
  slider.value = String(volume);
  valueLabel.textContent = `${volume}%`;
}

// Show the clear button only for a saved override that isn't the 100% default.
function updateResetVisibility(volume) {
  resetButton.hidden = !(volume !== null && volume !== 100);
}

function setSpotifyDownloadStatus(message, isError = false) {
  if (!isError) {
    spotifyDownloadStatus.textContent = "";
    spotifyDownloadStatus.dataset.error = "false";
    return;
  }
  spotifyDownloadStatus.textContent = message;
  spotifyDownloadStatus.dataset.error = "true";
}

function setKeyjumpConfigStatus(message, isError = false) {
  if (!isError) {
    keyjumpConfigStatus.textContent = "";
    keyjumpConfigStatus.dataset.error = "false";
    return;
  }
  keyjumpConfigStatus.textContent = message;
  keyjumpConfigStatus.dataset.error = "true";
}

function setYtStatus(message, isError = false) {
  if (!isError) {
    ytStatus.textContent = "";
    ytStatus.dataset.error = "false";
    return;
  }
  ytStatus.textContent = message;
  ytStatus.dataset.error = "true";
}

function formatShortcut(shortcut) {
  const parts = [];
  const platform = (navigator.platform || "").toLowerCase();
  if (shortcut.metaKey) {
    parts.push(platform.includes("mac") ? "Command" : platform.includes("win") ? "Win" : "Meta");
  }
  if (shortcut.ctrlKey) parts.push("Ctrl");
  if (shortcut.altKey) parts.push("Alt");
  if (shortcut.shiftKey) parts.push("Shift");
  if (!["Control", "Alt", "Shift", "Meta"].includes(shortcut.key)) {
    parts.push(shortcut.key.length > 1 ? shortcut.key : shortcut.key.toLocaleUpperCase());
  }
  return parts.join(" + ");
}

function renderKeyjumpSettings(options) {
  keyjumpActivationShortcut.value = formatShortcut(options.activationShortcut);
  keyjumpNewTabShortcut.value = formatShortcut(options.newTabActivationShortcut);
  keyjumpAutoTrigger.checked = options.autoTrigger;
  keyjumpActivateNewTab.checked = options.activateNewTab;
  keyjumpIgnoreWhileInputFocused.checked = options.ignoreWhileInputFocused;
  keyjumpActivationShortcut.disabled = false;
  keyjumpNewTabShortcut.disabled = false;
  keyjumpAutoTrigger.disabled = false;
  keyjumpActivateNewTab.disabled = false;
  keyjumpIgnoreWhileInputFocused.disabled = false;
}

async function saveKeyjumpSetting(key, value) {
  try {
    const response = await chrome.runtime.sendMessage({
      type: "keyjump_config_set",
      key,
      value
    });
    if (!response?.ok) {
      setKeyjumpConfigStatus(response?.error || "Could not save Key Jump setting.", true);
      return;
    }
    if (response.options) renderKeyjumpSettings(response.options);
    setKeyjumpConfigStatus("");
  } catch (_err) {
    setKeyjumpConfigStatus("Could not save Key Jump setting.", true);
  }
}

function bindShortcutInput(key, input) {
  input.addEventListener("keydown", (event) => {
    if (event.key === "Tab") return;
    if (["Control", "Alt", "Shift", "Meta"].includes(event.key)) return;

    event.preventDefault();
    const shortcut = {
      key: event.key,
      shiftKey: event.shiftKey,
      ctrlKey: event.ctrlKey,
      altKey: event.altKey,
      metaKey: event.metaKey
    };
    input.value = formatShortcut(shortcut);
    void saveKeyjumpSetting(key, shortcut);
  });
}

async function initializeKeyjumpSettings() {
  try {
    const response = await chrome.runtime.sendMessage({ type: "keyjump_config_get" });
    if (!response?.ok || !response.options) {
      setKeyjumpConfigStatus(response?.error || "Could not load Key Jump settings.", true);
      return;
    }
    renderKeyjumpSettings(response.options);
    if (response.warning) {
      setKeyjumpConfigStatus(response.warning, true);
    } else {
      setKeyjumpConfigStatus("");
    }
  } catch (_err) {
    setKeyjumpConfigStatus("Could not load Key Jump settings.", true);
  }
}

bindShortcutInput("activationShortcut", keyjumpActivationShortcut);
bindShortcutInput("newTabActivationShortcut", keyjumpNewTabShortcut);
keyjumpAutoTrigger.addEventListener("change", () => {
  void saveKeyjumpSetting("autoTrigger", keyjumpAutoTrigger.checked);
});
keyjumpActivateNewTab.addEventListener("change", () => {
  void saveKeyjumpSetting("activateNewTab", keyjumpActivateNewTab.checked);
});
keyjumpIgnoreWhileInputFocused.addEventListener("change", () => {
  void saveKeyjumpSetting("ignoreWhileInputFocused", keyjumpIgnoreWhileInputFocused.checked);
});
chrome.storage.onChanged.addListener((changes, areaName) => {
  if (areaName === "local" && changes.keyjumpSettings) {
    renderKeyjumpSettings(changes.keyjumpSettings.newValue);
    setKeyjumpConfigStatus("");
  }
  if (areaName === "local" && changes[YT_TRACKER_STORAGE_KEY]) {
    ytStateMap = sanitizeYtStateMap(changes[YT_TRACKER_STORAGE_KEY].newValue);
    refreshYtCardStatuses();
  }
});

async function readClipboardText() {
  try {
    if (navigator.clipboard?.readText) {
      return await navigator.clipboard.readText();
    }
  } catch (_err) { }

  const pasteBox = document.createElement("textarea");
  pasteBox.setAttribute("aria-hidden", "true");
  pasteBox.style.position = "fixed";
  pasteBox.style.opacity = "0";
  document.body.appendChild(pasteBox);
  pasteBox.focus();
  try {
    document.execCommand("paste");
    return pasteBox.value;
  } catch (_err) {
    return "";
  } finally {
    pasteBox.remove();
  }
}

spotifyDownloadButton.addEventListener("click", async () => {
  spotifyDownloadButton.disabled = true;
  try {
    const clipboardText = await readClipboardText();
    const response = await chrome.runtime.sendMessage({
      type: "spotify_download",
      clipboardText
    });
    if (response?.ok) {
      setSpotifyDownloadStatus("");
    } else {
      setSpotifyDownloadStatus(response?.error || "No Spotify track link found in clipboard or history.", true);
    }
  } catch (_err) {
    setSpotifyDownloadStatus("Could not read clipboard.", true);
  } finally {
    spotifyDownloadButton.disabled = false;
  }
});

// Hold an apply error until the drag has been quiet for QUIET_MS. Called from
// flushApply() when a live-apply response fails.
function queueApplyError(message) {
  if (applyErrorShown) return;
  applyErrorShown = true;
  pendingApplyError = message;
  if (!quietTimer) {
    // Drag already settled (no recent input) — surface immediately.
    showPendingApplyError();
  }
}

function showPendingApplyError() {
  if (!pendingApplyError) return;
  setStatus(pendingApplyError, true);
  pendingApplyError = null;
}

function scheduleApply(volume) {
  pendingVolume = volume;
  if (!applyInFlight && !applyTimer) {
    void flushApply();
  }
}

async function flushApply() {
  if (pendingVolume === null) return;
  const gen = applyGeneration;
  const volume = pendingVolume;
  pendingVolume = null;
  applyInFlight = true;
  try {
    const response = await sendVolumeMessage("site_volume_apply", volume);
    if (gen !== applyGeneration) return;  // superseded by a save
    if (!response?.ok) {
      queueApplyError(response?.error || "Could not apply volume to this tab.");
    } else {
      applyErrorShown = false;
    }
  } catch (_err) {
    if (gen === applyGeneration) {
      queueApplyError("Could not apply volume to this tab.");
    }
  } finally {
    applyInFlight = false;
  }
  if (pendingVolume !== null && gen === applyGeneration) {
    applyTimer = setTimeout(() => {
      applyTimer = null;
      void flushApply();
    }, 80);
  }
}

slider.addEventListener("input", () => {
  const volume = Number(slider.value);
  valueLabel.textContent = `${volume}%`;

  // Restart the quiet window on every input tick.
  if (quietTimer) clearTimeout(quietTimer);
  quietTimer = setTimeout(() => {
    quietTimer = null;
    showPendingApplyError();
  }, QUIET_MS);

  scheduleApply(volume);
});

slider.addEventListener("change", async () => {
  applyGeneration++;
  if (applyTimer) {
    clearTimeout(applyTimer);
    applyTimer = null;
  }
  if (quietTimer) {
    clearTimeout(quietTimer);
    quietTimer = null;
  }
  pendingVolume = null;
  pendingApplyError = null;
  applyErrorShown = false;

  const volume = Number(slider.value);
  try {
    const response = await sendVolumeMessage("site_volume_set", volume);
    if (response?.ok) {
      updateResetVisibility(volume);
      setStatus("");
    } else {
      setStatus(response?.error || "Could not save site volume.", true);
    }
  } catch (_err) {
    setStatus("Could not save site volume.", true);
  }
});

resetButton.addEventListener("click", async () => {
  try {
    const response = await sendVolumeMessage("site_volume_set", null);
    if (!response?.ok) {
      setStatus(response?.error || "Could not clear this site's saved volume.", true);
      return;
    }
    displayVolume(100);
    updateResetVisibility(null);
    setStatus("");
  } catch (_err) {
    setStatus("Could not clear this site's saved volume.", true);
  }
});

async function initialize() {
  try {
    const tab = popoutTabId !== null
      ? await chrome.tabs.get(popoutTabId).catch(() => null)
      : (await chrome.tabs.query({ active: true, currentWindow: true }))[0];
    let url;
    try { url = new URL(tab?.url || ""); } catch { }
    if (!tab?.id || !url || !["http:", "https:"].includes(url.protocol)) {
      siteLabel.textContent = "";
      return;
    }

    activeTabId = tab.id;
    activeHostname = url.hostname.toLowerCase().replace(/^www\./, "");
    siteLabel.textContent = activeHostname;
    slider.disabled = false;

    const response = await sendVolumeMessage("site_volume_get", null);
    if (response?.ok) {
      const volume = response.volume === null ? 100 : response.volume;
      displayVolume(volume);
      updateResetVisibility(response.volume);
    } else {
      setStatus(response?.error || "Could not load the saved volume.", true);
    }
  } catch (_err) {
    setStatus("Could not connect to Watchers. Changes may not be saved.", true);
  }
}

function safeWebUrl(url) {
  if (typeof url !== "string") return "";
  try {
    const parsed = new URL(url);
    return parsed.protocol === "https:" || parsed.protocol === "http:" ? parsed.href : "";
  } catch {
    return "";
  }
}

function clearYtHoverTimer() {
  clearTimeout(ytHoverTimer);
  ytHoverTimer = null;
}

function startYtHoverAck(videoId) {
  if (ytHoverVideoId !== videoId || ytPointerVideoId !== videoId ||
      getYtStatus(videoId) !== "new" || ytHoverTimer !== null) return;
  ytHoverTimer = setTimeout(() => {
    ytHoverTimer = null;
    if (ytHoverVideoId !== videoId || ytPointerVideoId !== videoId) return;
    if (markYtAcknowledged(videoId)) {
      for (const el of ytList.children) {
        if (el.dataset?.videoId === videoId) applyYtCardStatus(el, videoId);
      }
      updateYtCounts();
    }
  }, YT_HOVER_ACK_MS);
}

function sanitizeYtStateMap(raw) {
  return Tracker.normalize(raw);
}

function updateYtCounts() {
  if (!ytCounts) return;
  let total = 0;
  let newCount = 0;
  let ackCount = 0;
  let seenCount = 0;
  for (const card of ytList.children) {
    if (!card.dataset?.videoId) continue;
    total++;
    const status = getYtStatus(card.dataset.videoId);
    if (status === "seen") seenCount++;
    else if (status === "ack") ackCount++;
    else newCount++;
  }
  ytCounts.textContent = total ? `${total} (${newCount} new, ${ackCount} ack, ${seenCount} seen)` : "";
}

function refreshYtCardStatuses() {
  for (const card of ytList.children) {
    if (card.dataset?.videoId) applyYtCardStatus(card, card.dataset.videoId);
  }
  updateYtCounts();
}

function loadYtStateMap() {
  if (!ytStateLoadPromise) {
    ytStateLoadPromise = chrome.runtime
      .sendMessage({ type: "youtube_tracker_operation", operation: "get" })
      .then((response) => {
        if (!response?.ok || !response.state) {
          throw new Error(response?.error || "Could not load ACK/SEEN state.");
        }
        ytStateMap = sanitizeYtStateMap(response.state);
      })
      .catch((error) => {
        setYtStatus("Could not load ACK/SEEN state.", true);
        throw error;
      });
  }
  return ytStateLoadPromise;
}

async function syncYtTrackerFromOpenTabs() {
  try {
    const tabs = await chrome.tabs.query({ url: "https://www.youtube.com/*" });
    if (tabs.length === 0) {
      setYtStatus("Open a YouTube tab to sync ACK/SEEN state.", true);
      return;
    }
    await Promise.race([
      Promise.allSettled(
        tabs
          .filter((t) => Number.isInteger(t.id))
          .map((t) => chrome.tabs.sendMessage(t.id, { type: "yt_tracker_pull" }).catch(() => {}))
      ),
      new Promise((resolve) => setTimeout(resolve, 400))
    ]);
    ytStateLoadPromise = null;
    await loadYtStateMap();
    refreshYtCardStatuses();
    setYtStatus("");
  } catch {
    setYtStatus("Could not sync ACK/SEEN state from YouTube.", true);
  }
}

function saveYtStateMap(operation, videoId) {
  ytSaveChain = ytSaveChain
    .catch(() => {})
    .then(() => chrome.runtime.sendMessage({
      type: "youtube_tracker_operation",
      operation,
      videoId
    }))
    .then((response) => {
      if (!response?.ok || !response.state) {
        throw new Error(response?.error || "Could not save ACK/SEEN state.");
      }
      ytStateMap = Tracker.normalize(response.state);
      refreshYtCardStatuses();
      return chrome.runtime.sendMessage({ type: "youtube_badge_refresh" });
    })
    .catch((error) => {
      setYtStatus("Could not save ACK/SEEN state.", true);
      console.error("[Watchers] Could not save YouTube tracker state.", error);
    });
  return ytSaveChain;
}

function getYtStatus(videoId) {
  return Tracker.status(ytStateMap, videoId);
}

function markYtAcknowledged(videoId) {
  const next = Tracker.mark(ytStateMap, videoId, "ack");
  if (!next) {
    if (!Tracker.canWrite(ytStateMap)) setYtStatus("Tracker revision is newer or corrupt; refusing to overwrite it.", true);
    return null;
  }
  ytStateMap = next;
  return saveYtStateMap("ack", videoId);
}

function markYtSeen(videoId) {
  const next = Tracker.mark(ytStateMap, videoId, "seen");
  if (!next) {
    if (!Tracker.canWrite(ytStateMap)) setYtStatus("Tracker revision is newer or corrupt; refusing to overwrite it.", true);
    return null;
  }
  ytStateMap = next;
  return saveYtStateMap("seen", videoId);
}

function resetYtStatus(videoId) {
  const next = Tracker.reset(ytStateMap, videoId);
  if (!next) {
    if (!Tracker.canWrite(ytStateMap)) setYtStatus("Tracker revision is newer or corrupt; refusing to overwrite it.", true);
    return null;
  }
  ytStateMap = next;
  return saveYtStateMap("reset", videoId);
}

function applyYtCardStatus(card, videoId) {
  const status = getYtStatus(videoId);
  card.dataset.status = status;
  const badge = card.querySelector(":scope > .yt-badge");
  if (!badge) return;
  if (status === "seen") {
    badge.textContent = "SEEN";
    badge.title = "Click to reset to New";
  } else if (status === "ack") {
    badge.textContent = "ACK";
    badge.title = "Click to reset to New";
  } else {
    badge.textContent = "";
    badge.title = "";
  }
}

function bindYtVideoOpen(link, card, videoId, videoUrl) {
  const open = async (e, active) => {
    e.preventDefault();
    clearYtHoverTimer();
    const pending = markYtSeen(videoId);
    for (const el of ytList.children) {
      if (el.dataset?.videoId === videoId) applyYtCardStatus(el, videoId);
    }
    updateYtCounts();
    if (pending) await pending;
    chrome.tabs.create({ url: videoUrl, active });
  };
  link.addEventListener("click", (e) => {
    if (e.button !== 0) return;
    void open(e, !(e.ctrlKey || e.metaKey || e.shiftKey));
  });
  link.addEventListener("auxclick", (e) => {
    if (e.button !== 1) return;
    void open(e, false);
  });
}

function renderYtSubscriptions(videos) {
  if (!Array.isArray(videos) || videos.length === 0) {
    clearYtHoverTimer();
    ytHoverVideoId = null;
    ytRenderedSignature = "";
    ytList.textContent = "";
    updateYtCounts();
    return;
  }

  const signature = JSON.stringify(videos);
  if (signature === ytRenderedSignature) {
    refreshYtCardStatuses();
    return;
  }
  ytRenderedSignature = signature;
  ytList.textContent = "";

  const fragment = document.createDocumentFragment();

  for (const video of videos) {
    const videoUrl = safeWebUrl(video.videoUrl);
    if (!videoUrl) continue;
    const videoId = typeof video.videoId === "string" ? video.videoId : "";
    const authorUrl = safeWebUrl(video.authorUrl) || videoUrl;
    const thumbUrl = safeWebUrl(video.thumbnailUrl);

    const card = document.createElement("div");
    card.className = "yt-video-card";
    if (videoId) card.dataset.videoId = videoId;

    const badge = document.createElement("button");
    badge.type = "button";
    badge.className = "yt-badge";
    badge.addEventListener("click", (e) => {
      e.preventDefault();
      e.stopPropagation();
      clearYtHoverTimer();
      void resetYtStatus(videoId);
      applyYtCardStatus(card, videoId);
      updateYtCounts();
    });
    card.appendChild(badge);

    const thumbWrap = document.createElement("a");
    thumbWrap.className = "yt-thumb-wrap";
    thumbWrap.href = videoUrl;
    thumbWrap.target = "_blank";
    thumbWrap.rel = "noopener noreferrer";
    bindYtVideoOpen(thumbWrap, card, videoId, videoUrl);

    const img = document.createElement("img");
    img.className = "yt-thumb";
    if (thumbUrl) img.src = thumbUrl;
    img.alt = "";
    img.loading = "lazy";
    thumbWrap.appendChild(img);

    if (video.duration) {
      const dur = document.createElement("span");
      dur.className = "yt-duration";
      dur.textContent = video.duration;
      thumbWrap.appendChild(dur);
    }

    const info = document.createElement("div");
    info.className = "yt-info";

    const titleLink = document.createElement("a");
    titleLink.className = "yt-title";
    titleLink.href = videoUrl;
    titleLink.textContent = video.title || "";
    titleLink.title = video.title || "";
    titleLink.target = "_blank";
    titleLink.rel = "noopener noreferrer";
    bindYtVideoOpen(titleLink, card, videoId, videoUrl);
    info.appendChild(titleLink);

    const meta = document.createElement("div");
    meta.className = "yt-meta";

    if (video.author) {
      const authorLink = document.createElement("a");
      authorLink.className = "yt-author";
      authorLink.href = authorUrl;
      authorLink.textContent = video.author;
      authorLink.title = video.author;
      authorLink.target = "_blank";
      authorLink.rel = "noopener noreferrer";
      authorLink.addEventListener("click", (e) => {
        e.preventDefault();
        chrome.tabs.create({ url: authorUrl });
      });
      meta.appendChild(authorLink);
    }

    if (video.time) {
      const timeSpan = document.createElement("span");
      timeSpan.className = "yt-time";
      timeSpan.textContent = video.time;
      meta.appendChild(timeSpan);
    }

    info.appendChild(meta);
    card.appendChild(thumbWrap);
    card.appendChild(info);
    applyYtCardStatus(card, videoId);

    if (videoId) {
      card.addEventListener("pointermove", () => {
        ytPointerVideoId = videoId;
        startYtHoverAck(videoId);
      });
      card.addEventListener("mouseenter", () => {
        ytHoverVideoId = videoId;
        clearYtHoverTimer();
        startYtHoverAck(videoId);
      });
      card.addEventListener("mouseleave", () => {
        if (ytHoverVideoId === videoId) {
          ytHoverVideoId = null;
          clearYtHoverTimer();
        }
        if (ytPointerVideoId === videoId) ytPointerVideoId = null;
      });
    }

    fragment.appendChild(card);
  }

  ytList.appendChild(fragment);
  updateYtCounts();
}

async function notifyYouTubePopupOpened() {
  try {
    await chrome.runtime.sendMessage({ type: "youtube_popup_opened" });
  } catch (_err) {}
}

async function initializeYouTubePopup() {
  await notifyYouTubePopupOpened();
  await loadYtSubscriptions(false);
  await notifyYouTubePopupOpened();
}

async function loadYtSubscriptions(force = false) {
  const gen = ++ytLoadGen;
  if (ytRefreshBtn) ytRefreshBtn.classList.add("spinning");
  await loadYtStateMap();
  if (gen !== ytLoadGen) return;

  if (!force) {
    try {
      const stored = await chrome.storage.local.get("yt_subscriptions_cache_v2");
      const cache = stored?.yt_subscriptions_cache_v2;
      if (gen === ytLoadGen && Array.isArray(cache?.videos) && cache.videos.length > 0) {
        renderYtSubscriptions(cache.videos);
      }
    } catch (_) {}
  }

  try {
    const response = await chrome.runtime.sendMessage({
      type: "youtube_subscriptions_get",
      force: Boolean(force)
    });
    if (gen !== ytLoadGen) return;
    if (response?.ok && Array.isArray(response.videos)) {
      renderYtSubscriptions(response.videos);
      setYtStatus("");
    } else {
      setYtStatus(response?.error || "Could not load YouTube subscriptions.", true);
    }
  } catch (_err) {
    if (gen === ytLoadGen) {
      setYtStatus("Could not load YouTube subscriptions.", true);
    }
  } finally {
    if (gen === ytLoadGen && ytRefreshBtn) ytRefreshBtn.classList.remove("spinning");
  }
}

if (ytList) {
  ytList.addEventListener("scroll", () => {
    ytHoverVideoId = null;
    ytPointerVideoId = null;
    clearYtHoverTimer();
  });
  ytList.addEventListener("mouseleave", () => {
    ytHoverVideoId = null;
    ytPointerVideoId = null;
    clearYtHoverTimer();
  });
}

if (typeof window !== "undefined" && typeof window.addEventListener === "function") {
  window.addEventListener("blur", () => {
    ytHoverVideoId = null;
    ytPointerVideoId = null;
    clearYtHoverTimer();
  });
}

if (typeof document !== "undefined" && typeof document.addEventListener === "function") {
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState !== "visible") {
      ytHoverVideoId = null;
      ytPointerVideoId = null;
      clearYtHoverTimer();
    }
  });
}

if (ytRefreshBtn) {
  ytRefreshBtn.addEventListener("click", () => {
    void loadYtSubscriptions(true);
  });
}

if (ytSyncBtn) {
  ytSyncBtn.addEventListener("click", () => {
    void syncYtTrackerFromOpenTabs();
  });
}

if (popoutBtn) {
  popoutBtn.addEventListener("click", () => {
    const params = new URLSearchParams({ popout: "1" });
    if (Number.isInteger(activeTabId) && activeTabId >= 0) {
      params.set("tabId", String(activeTabId));
    }
    void chrome.windows.create({
      url: `${chrome.runtime.getURL("popup.html")}?${params.toString()}`,
      type: "popup",
      width: 780,
      height: 900
    });
    window.close();
  });
}

void initialize();
void initializeKeyjumpSettings();
void initializeYouTubePopup();
