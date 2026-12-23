// Runs at document_start on spotidown.app / ost-songs.app.
// Captures the #download= / #track= fragment before the page can strip it,
// so a URL launched from the shell behaves exactly like a toolbar click.
(() => {
  try {
    const hash = window.location.hash || "";
    if (!hash) return;

    let url = null;

    const direct = hash.match(/^#(?:download|track)=(.+)$/);
    if (direct) {
      try {
        url = decodeURIComponent(direct[1]);
      } catch {
        url = direct[1];
      }
    } else {
      const params = new URLSearchParams(hash.replace(/^#/, ""));
      const v = params.get("download") || params.get("track");
      if (v) url = v;
    }

    if (!url) return;

    try {
      sessionStorage.setItem("pending_spotify_download", url);
    } catch { }

    try {
      chrome.storage.local.set({ pending_download_url: url });
    } catch { }
  } catch { }
})();
