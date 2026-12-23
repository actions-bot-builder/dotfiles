// The page-world tracker can observe offscreen audio elements. Keep access to
// Chrome's extension API in the isolated world and relay only player reports.
window.addEventListener("message", (event) => {
  if (event.source !== window || event.data?.source !== "__watchers_media_player") return;
  const message = event.data.message;
  if (!message) return;

  if (message.type === "player_upsert") {
    const player = message.player;
    if (!/^el_\d+$/.test(player?.localId)) return;
    // A page can post reports too. Artwork from browser players must stay on the web.
    if (player.artwork_url) {
      try {
        const url = new URL(player.artwork_url, location.href);
        player.artwork_url = ["https:", "http:"].includes(url.protocol) ? url.href : null;
      } catch {
        player.artwork_url = null;
      }
    }
  } else if (message.type === "player_remove") {
    if (!/^el_\d+$/.test(message.localId)) return;
  } else {
    return;
  }

  chrome.runtime.sendMessage(message).catch(() => {});
});

window.addEventListener("pagehide", () => {
  chrome.runtime.sendMessage({ type: "frame_clear" }).catch(() => {});
});

chrome.runtime.onMessage.addListener((message) => {
  if (message?.type === "media_command") {
    window.postMessage({ source: "__watchers_media_control", message }, "*");
  } else if (message?.type === "site_volume_update") {
    const volume = message.volume;
    let hostname = location.hostname;
    if (!hostname) {
      try { hostname = new URL(window.origin).hostname; } catch {}
    }
    hostname = hostname.toLowerCase().replace(/^www\./, "");
    if (
      hostname === message.hostname &&
      (volume === null || (Number.isInteger(volume) && volume >= 0 && volume <= 100))
    ) {
      window.postMessage({ source: "__watchers_media_volume", volume }, "*");
    }
  }
});
