(async function () {
  function getTrackUrl() {
    const hash = window.location.hash || "";
    if (hash.startsWith("#download=")) {
      return decodeURIComponent(hash.slice("#download=".length));
    }
    if (hash.startsWith("#track=")) {
      return decodeURIComponent(hash.slice("#track=".length));
    }

    const hashParams = new URLSearchParams(hash.replace(/^#/, ""));
    if (hashParams.get("download")) {
      return hashParams.get("download");
    }
    if (hashParams.get("track")) {
      return hashParams.get("track");
    }

    const searchParams = new URLSearchParams(window.location.search);
    if (searchParams.get("download")) {
      return searchParams.get("download");
    }
    if (searchParams.get("url")) {
      return searchParams.get("url");
    }
    if (searchParams.get("track")) {
      return searchParams.get("track");
    }

    const sessionSaved = sessionStorage.getItem("pending_spotify_download");
    if (sessionSaved) {
      return sessionSaved;
    }

    return null;
  }

  let targetUrl = getTrackUrl();

  if (!targetUrl) {
    const stored = await chrome.storage.local.get("pending_download_url");
    if (stored && stored.pending_download_url) {
      targetUrl = stored.pending_download_url;
    }
  }

  if (!targetUrl) {
    return;
  }

  // Consume the persisted hint so a later, unrelated visit to spotidown.app
  // doesn't re-trigger a download. sessionStorage keeps retry-on-reload working.
  try {
    await chrome.storage.local.remove("pending_download_url");
  } catch { }

  sessionStorage.setItem("pending_spotify_download", targetUrl);

  const statusBox = document.createElement("div");
  statusBox.id = "spoti-dl-status";
  statusBox.style.position = "fixed";
  statusBox.style.top = "16px";
  statusBox.style.right = "16px";
  statusBox.style.zIndex = "999999";
  statusBox.style.background = "#121212";
  statusBox.style.color = "#1DB954";
  statusBox.style.padding = "10px 16px";
  statusBox.style.borderRadius = "8px";
  statusBox.style.boxShadow = "0 4px 12px rgba(0,0,0,0.5)";
  statusBox.style.fontFamily = "monospace";
  statusBox.style.fontSize = "13px";
  statusBox.style.fontWeight = "bold";
  statusBox.textContent = "Spotify Downloader: Processing...";

  if (document.body) {
    document.body.appendChild(statusBox);
  } else {
    window.addEventListener("DOMContentLoaded", () => {
      document.body.appendChild(statusBox);
    });
  }

  const updateStatus = (text, isError = false) => {
    statusBox.textContent = text;
    statusBox.style.color = isError ? "#E22134" : "#1DB954";
  };

  let step1Completed = false;
  let step2Completed = false;
  let step3Completed = false;

  const timer = setInterval(() => {
    // Step 1: Find input#url and submit
    if (!step1Completed) {
      const input = document.getElementById("url") || document.querySelector('input[name="url"]');
      const submit = document.getElementById("send") || document.querySelector("button#send");

      if (input && submit) {
        updateStatus("Step 1/3: Entering Spotify link...");

        input.focus();
        const nativeSetter = Object.getOwnPropertyDescriptor(window.HTMLInputElement.prototype, "value")?.set;
        if (nativeSetter) {
          nativeSetter.call(input, targetUrl);
        } else {
          input.value = targetUrl;
        }
        input.setAttribute("value", targetUrl);

        input.dispatchEvent(new Event("input", { bubbles: true, cancelable: true }));
        input.dispatchEvent(new Event("change", { bubbles: true, cancelable: true }));
        input.dispatchEvent(new KeyboardEvent("keydown", { bubbles: true, cancelable: true, key: "Enter" }));
        input.dispatchEvent(new KeyboardEvent("keyup", { bubbles: true, cancelable: true, key: "Enter" }));

        step1Completed = true;

        setTimeout(() => {
          updateStatus("Step 1/3: Submitting track URL...");
          const form = input.form || submit.closest("form") || document.querySelector("form");
          if (form && typeof form.requestSubmit === "function") {
            try {
              form.requestSubmit(submit);
            } catch {
              submit.click();
            }
          } else {
            submit.click();
          }

          submit.dispatchEvent(new MouseEvent("click", {
            bubbles: true,
            cancelable: true,
            view: window
          }));
        }, 300);

        return;
      }
    }

    // Step 2: Intermediate conversion button ("Download MP3", not popup)
    if (step1Completed && !step2Completed) {
      const buttons = Array.from(document.querySelectorAll("button, .abutton, a"));
      const convertBtn = buttons.find((btn) => {
        if (btn.id === "popup") return false;
        const text = (btn.textContent || "").trim();
        return /download\s*mp3/i.test(text);
      });

      if (convertBtn && !convertBtn.hasAttribute("data-script-clicked")) {
        convertBtn.setAttribute("data-script-clicked", "true");
        updateStatus("Step 2/3: Converting track to MP3...");

        convertBtn.click();
        convertBtn.dispatchEvent(new MouseEvent("click", {
          bubbles: true,
          cancelable: true,
          view: window
        }));

        step2Completed = true;
        return;
      }
    }

    // Step 3: Final download link (anchor with id="popup" or href with token)
    if (step2Completed && !step3Completed) {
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

      if (finalLink && !finalLink.hasAttribute("data-final-clicked")) {
        finalLink.setAttribute("data-final-clicked", "true");
        step3Completed = true;
        clearInterval(timer);
        sessionStorage.removeItem("pending_spotify_download");
        try {
          chrome.storage.local.remove("pending_download_url");
        } catch { }

        updateStatus("Step 3/3: Starting download!");

        finalLink.click();

        const dlHref = finalLink.getAttribute("href");
        if (dlHref && dlHref.startsWith("http")) {
          window.location.href = dlHref;
        }

        chrome.runtime.sendMessage({ type: "spotify_close_tab" });
      }
    }
  }, 350);

  setTimeout(() => {
    clearInterval(timer);
    if (!step3Completed) {
      updateStatus("Timeout: Please click download manually", true);
    }
  }, 45000);
})();
