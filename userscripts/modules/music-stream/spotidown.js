(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  const music = lib.music ??= {};
  function sanitizeFilename(name) {
    return String(name)
      .replace(/[<>:"/\\|?*\x00-\x1f]/g, "_")
      .replace(/\s+/g, " ")
      .trim()
      .slice(0, 180);
  }

  function getTrackIdFromSpotifyUrl(url) {
    const m = (url || "").match(/\/track\/([a-zA-Z0-9]+)/);
    return m ? m[1] : null;
  }

  function runSpotidownAutomation() {
    function getDownloadUrl() {
      const hash = window.location.hash || "";
      const hp = new URLSearchParams(hash.replace(/^#/, ""));
      if (hp.get("download")) return hp.get("download");

      const sp = new URLSearchParams(window.location.search);
      if (sp.get("download")) return sp.get("download");
      if (sp.get("url")) return sp.get("url");
      if (sp.get("track")) return sp.get("track");
      return null;
    }

    const init = () => {
      const targetUrl = getDownloadUrl();
      if (!targetUrl) return;

      let trackInfo = null;
      try {
        const trackId = getTrackIdFromSpotifyUrl(targetUrl);
        if (trackId) {
          trackInfo = GM_getValue("spdl_info_" + trackId, null);
          if (trackInfo && (Date.now() - trackInfo.ts > 120000)) trackInfo = null;
          if (trackInfo) GM_deleteValue("spdl_info_" + trackId);
        }
      } catch (_) { }

      let filename =
        trackInfo && trackInfo.artist && trackInfo.title
          ? sanitizeFilename(`${trackInfo.artist} - ${trackInfo.title}.mp3`)
          : "spotify_download.mp3";

      filename = "Music/" + filename;

      const statusBox = document.createElement("div");
      statusBox.id = "spoti-dl-status";
      statusBox.style.cssText =
        "position:fixed;top:16px;right:16px;z-index:999999;background:#121212;" +
        "color:#1DB954;padding:10px 16px;border-radius:8px;" +
        "box-shadow:0 4px 12px rgba(0,0,0,0.5);font-family:monospace;" +
        "font-size:13px;font-weight:bold;max-width:320px;word-break:break-all;";
      statusBox.textContent = "Spotify Downloader: Processing...";
      (document.body || document.documentElement).appendChild(statusBox);

      const updateStatus = (text, isError) => {
        statusBox.textContent = text;
        statusBox.style.color = isError ? "#E22134" : "#1DB954";
      };

      const closeAndClean = () => {
        try { sessionStorage.removeItem("pending_spotify_download"); } catch (_) { }
        setTimeout(() => { try { window.close(); } catch (_) { } }, 1500);
      };

      const doDownload = (url) => {
        updateStatus('Step 3/3: Downloading as "' + filename + '"...');
        const baseFilename = filename.replace(/^Music\//, "");
        let finished = false;

        const markFinished = (ok, msg) => {
          if (finished) return;
          finished = true;
          updateStatus(ok ? ("Downloaded: " + baseFilename) : ("Download failed: " + msg), !ok);
          closeAndClean();
        };

        const tryGmDownload = () => {
          if (typeof GM_download !== "function") { tryBlob(); return; }
          try {
            GM_download({
              url: url,
              name: filename,
              saveAs: false,
              onload: () => markFinished(true, ""),
              onerror: (err) => {
                console.warn("[SpotifyDL] GM_download failed:", err);
                tryBlob();
              },
              ontimeout: () => {
                console.warn("[SpotifyDL] GM_download timed out");
                tryBlob();
              }
            });
          } catch (e) {
            console.warn("[SpotifyDL] GM_download threw:", e);
            tryBlob();
          }
        };

        const tryBlob = () => {
          if (typeof GM_xmlhttpRequest !== "function") { tryDirect(); return; }
          GM_xmlhttpRequest({
            method: "GET",
            url: url,
            responseType: "arraybuffer",
            headers: {
              "Referer": "https://spotidown.app/",
              "Accept": "audio/mpeg,audio/*,*/*"
            },
            onload: (r) => {
              try {
                if (!r.response || r.status < 200 || r.status >= 300) {
                  throw new Error("bad response (status " + r.status + ")");
                }
                const head = new TextDecoder()
                  .decode(new Uint8Array(r.response.slice(0, 200)))
                  .trim()
                  .toLowerCase();
                if (head.startsWith("<") || head.startsWith("<!doctype")) {
                  throw new Error("server returned HTML, not MP3");
                }
                const blob = new Blob([r.response], { type: "audio/mpeg" });
                const blobUrl = URL.createObjectURL(blob);
                const a = document.createElement("a");
                a.href = blobUrl;
                a.download = baseFilename;
                a.style.display = "none";
                document.body.appendChild(a);
                a.click();
                setTimeout(() => {
                  try { document.body.removeChild(a); } catch (_) { }
                  URL.revokeObjectURL(blobUrl);
                }, 10000);
                markFinished(true, "");
              } catch (e) {
                console.warn("[SpotifyDL] Blob download failed:", e);
                tryDirect();
              }
            },
            onerror: (err) => {
              console.warn("[SpotifyDL] Blob fetch failed:", err);
              tryDirect();
            }
          });
        };

        const tryDirect = () => {
          try {
            const a = document.createElement("a");
            a.href = url;
            a.download = baseFilename;
            a.rel = "noopener";
            a.style.display = "none";
            document.body.appendChild(a);
            a.click();
            setTimeout(() => { try { document.body.removeChild(a); } catch (_) { } }, 2000);
            markFinished(true, "");
          } catch (e) {
            console.error("[SpotifyDL] All download attempts failed:", e);
            markFinished(false, e.message || String(e));
          }
        };

        tryGmDownload();
      };

      let step1 = false, step2 = false, step3 = false;

      const timer = setInterval(() => {
        if (!step1) {
          const input = document.getElementById("url") || document.querySelector('input[name="url"]');
          const submit = document.getElementById("send") || document.querySelector("button#send");
          if (input && submit) {
            updateStatus("Step 1/3: Entering Spotify link...");
            input.focus();
            const setter = Object.getOwnPropertyDescriptor(window.HTMLInputElement.prototype, "value")?.set;
            if (setter) setter.call(input, targetUrl); else input.value = targetUrl;
            input.setAttribute("value", targetUrl);
            input.dispatchEvent(new Event("input", { bubbles: true, cancelable: true }));
            input.dispatchEvent(new Event("change", { bubbles: true, cancelable: true }));
            input.dispatchEvent(new KeyboardEvent("keydown", { bubbles: true, key: "Enter" }));
            input.dispatchEvent(new KeyboardEvent("keyup", { bubbles: true, key: "Enter" }));

            step1 = true;
            setTimeout(() => {
              updateStatus("Step 1/3: Submitting track URL...");
              const form = input.form || submit.closest("form");
              if (form && typeof form.requestSubmit === "function") {
                try { form.requestSubmit(submit); } catch (_) { submit.click(); }
              } else {
                submit.click();
              }
              submit.dispatchEvent(new MouseEvent("click", { bubbles: true, cancelable: true, view: window }));
            }, 300);
            return;
          }
        }

        if (step1 && !step2) {
          const buttons = Array.from(document.querySelectorAll("button, .abutton, a"));
          const convertBtn = buttons.find((btn) => {
            if (btn.id === "popup") return false;
            return /download\s*mp3/i.test((btn.textContent || "").trim());
          });
          if (convertBtn && !convertBtn.hasAttribute("data-script-clicked")) {
            convertBtn.setAttribute("data-script-clicked", "true");
            updateStatus("Step 2/3: Converting track to MP3...");
            convertBtn.click();
            convertBtn.dispatchEvent(new MouseEvent("click", {
              bubbles: true, cancelable: true, view: window
            }));
            step2 = true;
            return;
          }
        }

        if (step2 && !step3) {
          const popup = document.getElementById("popup");
          let finalLink = null;

          if (popup && popup.hasAttribute("href") && popup.getAttribute("href").startsWith("http")) {
            finalLink = popup;
          } else {
            const rightArea = document.querySelector(".spotidown-downloader-right");
            if (rightArea) {
              const links = Array.from(rightArea.querySelectorAll("a[href]"));
              finalLink = links.find((a) => {
                const href = a.getAttribute("href") || "";
                return /mp3/i.test(a.textContent || "") && href.startsWith("http");
              });
            }
          }

          if (finalLink) {
            step3 = true;
            clearInterval(timer);
            const dlHref = finalLink.getAttribute("href");
            if (dlHref && dlHref.startsWith("http")) {
              doDownload(dlHref);
            } else {
              updateStatus("Could not resolve download link", true);
              closeAndClean();
            }
          }
        }
      }, 350);

      setTimeout(() => {
        clearInterval(timer);
        if (!step3) updateStatus("Timeout: Please click download manually", true);
      }, 45000);
    };

    if (document.body) init();
    else document.addEventListener("DOMContentLoaded", init, { once: true });
  }
  music.spotidown = { runSpotidownAutomation, getTrackIdFromSpotifyUrl };
})();
