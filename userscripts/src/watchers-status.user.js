// ==UserScript==
// @name         Watchers Music Status
// @namespace    https://github.com/actions-bot-builder/dotfiles
// @version      1.0.0
// @downloadURL  https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest/watchers-status.user.js
// @updateURL    https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest/watchers-status.user.js
// @bundle-dependency libs/watchers-music.js
// @description  Shows the local Watchers listening database state on the Spotify web player.
// @match        https://open.spotify.com/*
// @grant        GM_xmlhttpRequest
// @connect      127.0.0.1
// @run-at       document-idle
// ==/UserScript==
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
