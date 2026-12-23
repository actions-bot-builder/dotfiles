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

let activeTabId = null;
let activeHostname = null;

let applyTimer = null;
let applyInFlight = false;
let pendingVolume = null;
let applyErrorShown = false;
let applyStatusSet = false;
let applyGeneration = 0;

const QUIET_MS = 400;
let quietTimer = null;
let pendingApplyError = null;

function setStatus(message, isError = false) {
  statusLabel.textContent = message;
  statusLabel.dataset.error = String(isError);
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
  spotifyDownloadStatus.textContent = message;
  spotifyDownloadStatus.dataset.error = String(isError);
}

function setKeyjumpConfigStatus(message, isError = false) {
  keyjumpConfigStatus.textContent = message;
  keyjumpConfigStatus.dataset.error = String(isError);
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
  setKeyjumpConfigStatus("Saving Key Jump setting…");
  try {
    const response = await chrome.runtime.sendMessage({
      type: "keyjump_config_set",
      key,
      value
    });
    if (!response?.ok) {
      setKeyjumpConfigStatus(response?.error || "Could not save this Key Jump setting.", true);
      return;
    }
    if (response.options) renderKeyjumpSettings(response.options);
    setKeyjumpConfigStatus("Saved through the configured sync integration.");
  } catch (_err) {
    setKeyjumpConfigStatus("Could not save this Key Jump setting.", true);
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
    setKeyjumpConfigStatus(
      response.warning
        ? `Using saved settings; ${response.warning}`
        : "Settings use the configured sync integration."
    );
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
    setKeyjumpConfigStatus("Settings updated through the configured sync integration.");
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
  setSpotifyDownloadStatus("Reading clipboard…");
  try {
    const clipboardText = await readClipboardText();
    const response = await chrome.runtime.sendMessage({
      type: "spotify_download",
      clipboardText
    });
    if (response?.ok) {
      setSpotifyDownloadStatus("Opened the downloader tab.");
    } else {
      setSpotifyDownloadStatus(response?.error || "No Spotify track link found in the clipboard or recent history.", true);
    }
  } catch (_err) {
    setSpotifyDownloadStatus("Could not read the clipboard or start the downloader.", true);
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
  if (!applyStatusSet) {
    applyStatusSet = true;
    setStatus("Applying now. Release the slider to save.");
  }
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
  applyStatusSet = false;

  const volume = Number(slider.value);
  try {
    const response = await sendVolumeMessage("site_volume_set", volume);
    if (response?.ok) {
      setStatus(`Saved ${volume}% for ${activeHostname}.`);
      updateResetVisibility(volume);
    } else {
      setStatus(response?.error || "Could not save this site's volume.", true);
    }
  } catch (_err) {
    setStatus("Could not save this site's volume.", true);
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
    setStatus(`Cleared the saved override for ${activeHostname}.`);
  } catch (_err) {
    setStatus("Could not clear this site's saved volume.", true);
  }
});

async function initialize() {
  try {
    const [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
    let url;
    try { url = new URL(tab?.url || ""); } catch { }
    if (!tab?.id || !url || !["http:", "https:"].includes(url.protocol)) {
      siteLabel.textContent = "Open a web page to set its volume.";
      setStatus("Site volume is available on regular web pages.");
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

void initialize();
void initializeKeyjumpSettings();
