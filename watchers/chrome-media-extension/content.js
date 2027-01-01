(() => {
  if (window.__watchersMediaContentInstalled) return;
  window.__watchersMediaContentInstalled = true;

  let nextLocalId = 0;
  const elementMeta = new WeakMap(); // HTMLMediaElement -> state
  const trackedById = new Map(); // localId -> HTMLMediaElement
  const originalVolumes = new WeakMap();
  let siteVolumeOverride = null;

  function reportToExtension(message) {
    window.postMessage({ source: "__watchers_media_player", message }, "*");
  }

  let pageSessionMeta = null;
  let pageCanNext = false;
  let pageCanPrev = false;

  const captureCanvas = document.createElement("canvas");
  let streamingActive = false;

  window.addEventListener("message", (event) => {
    if (event.source !== window || !event.data || event.data.source !== "__watchers_media_main") {
      return;
    }
    pageSessionMeta = event.data.metadata || null;
    pageCanNext = Boolean(event.data.canNext);
    pageCanPrev = Boolean(event.data.canPrev);
    for (const el of trackedById.values()) {
      scheduleSync(el, false);
    }
  });

  function detectSite() {
    // about:blank and srcdoc players can inherit the embedding site's origin.
    const host = location.hostname || (window.origin === "null" ? "" : new URL(window.origin).hostname);
    if (host === "youtu.be" || host === "youtube.com" || host.endsWith(".youtube.com") ||
        host === "youtube-nocookie.com" || host.endsWith(".youtube-nocookie.com")) return "youtube";
    if (host === "twitch.tv" || host.endsWith(".twitch.tv")) return "twitch";
    if (host === "spotify.com" || host.endsWith(".spotify.com")) return "spotify";
    if (host === "soundcloud.com" || host.endsWith(".soundcloud.com")) return "soundcloud";
    return host.replace(/^www\./, "");
  }
  const site = detectSite();

  function pickArtworkUrl(meta) {
    if (!meta || !Array.isArray(meta.artwork) || meta.artwork.length === 0) {
      return null;
    }
    const sorted = [...meta.artwork].sort((a, b) => {
      const aw = parseInt(String(a.sizes || "0").split("x")[0], 10) || 0;
      const bw = parseInt(String(b.sizes || "0").split("x")[0], 10) || 0;
      return bw - aw;
    });
    return sorted[0]?.src || null;
  }

  function extractSiteMetadata(site) {
    if (pageSessionMeta && (pageSessionMeta.title || pageSessionMeta.artist)) {
      return {
        title: pageSessionMeta.title,
        artist: pageSessionMeta.artist,
        artworkUrl: pickArtworkUrl(pageSessionMeta)
      };
    }

    if (site === "youtube") {
      const titleEl = document.querySelector(
        "h1.ytd-watch-metadata yt-formatted-string, h1.title yt-formatted-string"
      );
      const channelEl = document.querySelector(
        "#owner #channel-name a, ytd-video-owner-renderer #channel-name a"
      );
      const rawTitle =
        titleEl?.textContent?.trim() ||
        document.title.replace(/\s*-\s*YouTube$/i, "").trim();
      const artist = channelEl?.textContent?.trim() || "";
      let artworkUrl = null;
      const vid = new URLSearchParams(location.search).get("v");
      if (vid) {
        artworkUrl = `https://i.ytimg.com/vi/${vid}/mqdefault.jpg`;
      }
      return { title: rawTitle, artist, artworkUrl };
    }

    if (site === "twitch") {
      const titleEl = document.querySelector('[data-a-target="stream-title"]');
      const channelEl = document.querySelector(
        'h1.tw-title, [data-a-target="user-channel-header-item"] h1, a[href^="/"] h1'
      );
      const channelFromPath = location.pathname.split("/").filter(Boolean)[0] || "";
      const artist = channelEl?.textContent?.trim() || channelFromPath;
      const title =
        titleEl?.textContent?.trim() ||
        document.title.replace(/\s*-\s*Twitch$/i, "").trim();
      return { title, artist, artworkUrl: null };
    }

    return {
      title: document.title || location.hostname,
      artist: "",
      artworkUrl: null
    };
  }

  function isLiveStream(el, site) {
    if (el.duration === Infinity || Number.isNaN(el.duration)) {
      if (el.duration === Infinity) return true;
    }
    if (site === "youtube") {
      const liveBtn = document.querySelector(".ytp-live-badge");
      if (liveBtn && getComputedStyle(liveBtn).display !== "none") {
        // Distinguish active live from DVR-enabled finished stream if needed
        if (!Number.isFinite(el.duration)) return true;
      }
    }
    if (site === "twitch") {
      if (!location.pathname.includes("/videos/")) return true;
    }
    return false;
  }

  function captureFrame(el) {
    if (!(el instanceof HTMLVideoElement)) return null;
    const vw = el.videoWidth;
    const vh = el.videoHeight;
    if (!vw || !vh || el.readyState < 2) return null;

    const maxW = 320;
    const w = Math.min(vw, maxW);
    const h = Math.max(1, Math.round(w * (vh / vw)));
    captureCanvas.width = w;
    captureCanvas.height = h;
    const ctx = captureCanvas.getContext("2d", { alpha: false });
    if (!ctx) return null;

    try {
      ctx.drawImage(el, 0, 0, w, h);
      const url = captureCanvas.toDataURL("image/jpeg", 0.65);
      if (url && url.startsWith("data:image/jpeg") && url.length > 100) {
        return url;
      }
    } catch (_err) {
      return null;
    }
    return null;
  }

  function shouldTrackElement(el, info) {
    if (site === "youtube" && (location.pathname === "/watch" || location.pathname.startsWith("/embed/"))) {
      const mainVideo = document.querySelector("#movie_player video.html5-main-video");
      if (mainVideo && el !== mainVideo) return false;
    }
    // Tiny muted hover previews should not become playback entries.
    return info.tracked || !(el instanceof HTMLVideoElement &&
      el.videoWidth > 0 && el.videoWidth < 120 && el.muted);
  }

  function markPlaybackStarted(el, info) {
    info.tracked = true;
    info.lastPlayedAtMs = Date.now();
    info.lastPlaybackPosition = Number.isFinite(el.currentTime) ? el.currentTime : 0;
  }

  function setPlayerVolume(el, volume) {
    el.volume = Math.max(0, Math.min(1, volume));
  }

  function applySiteVolume(el) {
    if (siteVolumeOverride === null) return;
    if (!originalVolumes.has(el)) originalVolumes.set(el, el.volume);
    setPlayerVolume(el, siteVolumeOverride / 100);
  }

  function updateSiteVolume(volume) {
    if (volume === null) {
      for (const el of document.querySelectorAll("video, audio")) {
        if (originalVolumes.has(el)) setPlayerVolume(el, originalVolumes.get(el));
      }
      siteVolumeOverride = null;
      return;
    }
    if (!Number.isInteger(volume) || volume < 0 || volume > 100) return;
    siteVolumeOverride = volume;
    for (const el of document.querySelectorAll("video, audio")) {
      applySiteVolume(el);
    }
  }

  window.addEventListener("message", (event) => {
    if (event.source !== window || event.data?.source !== "__watchers_media_volume") return;
    updateSiteVolume(event.data.volume);
  });

  function sendPlayerState(el, forceFrame) {
    const info = elementMeta.get(el);
    if (!info) return;
    if (!shouldTrackElement(el, info)) {
      if (info.tracked) {
        info.tracked = false;
        reportToExtension({ type: "player_remove", localId: info.localId });
      }
      stopElementStream(el);
      return;
    }
    if (!info.tracked) return;

    const meta = extractSiteMetadata(site);
    const live = isLiveStream(el, site);
    const duration = Number.isFinite(el.duration) ? el.duration : 0;
    const position = Number.isFinite(el.currentTime) ? el.currentTime : 0;

    let frameToSend = undefined;
    if (forceFrame || streamingActive || (!el.paused && document.visibilityState === "visible")) {
      const captured = captureFrame(el);
      if (captured && captured !== info.lastFrame) {
        info.lastFrame = captured;
        frameToSend = captured;
      }
    }
    if (forceFrame && !streamingActive && !frameToSend && info.lastFrame) {
      frameToSend = info.lastFrame;
    }

    const payload = {
      localId: info.localId,
      site,
      title: meta.title || location.hostname,
      artist: meta.artist || "",
      url: location.href,
      playing: !el.paused && !el.ended,
      paused: el.paused || el.ended,
      muted: Boolean(el.muted || el.volume === 0),
      live,
      can_seek: !live && duration > 0,
      position,
      duration,
      last_played_at_ms: info.lastPlayedAtMs,
      volume: el.volume,
      playback_rate: el.playbackRate,
      width: el instanceof HTMLVideoElement ? el.videoWidth : 0,
      height: el instanceof HTMLVideoElement ? el.videoHeight : 0,
      artwork_url: meta.artworkUrl,
      updated_at_ms: Date.now()
    };
    if (frameToSend) {
      payload.frame_data_url = frameToSend;
    }

    reportToExtension({ type: "player_upsert", player: payload });
  }

  function scheduleSync(el, captureNow) {
    const info = elementMeta.get(el);
    if (!info) return;
    if (streamingActive) {
      sendPlayerState(el, captureNow);
      return;
    }
    if (captureNow) {
      info.pendingForceFrame = true;
    }
    if (info.syncTimer) return;
    info.syncTimer = setTimeout(() => {
      info.syncTimer = null;
      const force = info.pendingForceFrame;
      info.pendingForceFrame = false;
      sendPlayerState(el, force);
    }, 60);
  }

  function startElementStream(el) {
    const info = elementMeta.get(el);
    if (!(el instanceof HTMLVideoElement) || !info?.tracked || info.streamTimer || info.rvfcHandle) return;

    if ('requestVideoFrameCallback' in el) {
      const onFrame = () => {
        if (!streamingActive || el.paused || el.ended) {
          info.rvfcHandle = null;
          return;
        }
        const now = performance.now();
        if (now - (info.lastStreamFrameMs || 0) >= 30) {
          info.lastStreamFrameMs = now;
          sendPlayerState(el, true);
        }
        info.rvfcHandle = el.requestVideoFrameCallback(onFrame);
      };
      info.rvfcHandle = el.requestVideoFrameCallback(onFrame);
    }

    // Interval fallback ensures background tabs or non-rvfc streams push at ~30 FPS
    info.streamTimer = setInterval(() => {
      if (!streamingActive || el.paused || el.ended) {
        stopElementStream(el);
        return;
      }
      const now = performance.now();
      if (now - (info.lastStreamFrameMs || 0) >= 30) {
        info.lastStreamFrameMs = now;
        sendPlayerState(el, true);
      }
    }, 33);
  }

  function stopElementStream(el) {
    const info = elementMeta.get(el);
    if (!info) return;
    if (info.streamTimer) {
      clearInterval(info.streamTimer);
      info.streamTimer = null;
    }
    if (info.rvfcHandle && el.cancelVideoFrameCallback) {
      el.cancelVideoFrameCallback(info.rvfcHandle);
      info.rvfcHandle = null;
    }
  }

  function startStreaming() {
    if (streamingActive) return;
    streamingActive = true;
    for (const el of trackedById.values()) {
      const info = elementMeta.get(el);
      if (info?.tracked) {
        sendPlayerState(el, true);
      }
      if (!el.paused && !el.ended) {
        startElementStream(el);
      }
    }
  }

  function stopStreaming() {
    streamingActive = false;
    for (const el of trackedById.values()) {
      stopElementStream(el);
    }
  }

  function attachElement(el, playbackStarted = false) {
    if (elementMeta.has(el)) return;
    applySiteVolume(el);
    const localId = `el_${nextLocalId++}`;
    const listeners = new AbortController();
    const info = {
      localId,
      listeners,
      tracked: false,
      lastPlayedAtMs: 0,
      lastPlaybackPosition: 0,
      lastFrame: null,
      lastTimeReportMs: 0,
      lastFrameCaptureMs: 0,
      syncTimer: null,
      pendingForceFrame: false
    };
    elementMeta.set(el, info);
    trackedById.set(localId, el);

    const onPlay = () => {
      if (info.tracked) sendPlayerState(el, false);
    };
    const onPlaying = () => {
      if (!shouldTrackElement(el, info)) return;
      markPlaybackStarted(el, info);
      sendPlayerState(el, true);
      if (streamingActive) {
        startElementStream(el);
      }
    };
    const onPause = () => {
      stopElementStream(el);
      if (info.tracked) sendPlayerState(el, true);
    };
    const onSeeked = () => {
      if (info.tracked) sendPlayerState(el, true);
    };
    const onTimeUpdate = () => {
      if (!info.tracked) {
        if (el.paused || el.played.length === 0 || !shouldTrackElement(el, info)) return;
        markPlaybackStarted(el, info);
      } else if (!el.paused && Number.isFinite(el.currentTime)) {
        if (el.currentTime !== info.lastPlaybackPosition) {
          info.lastPlayedAtMs = Date.now();
          info.lastPlaybackPosition = el.currentTime;
        }
      }
      const now = Date.now();
      const needFrame =
        !el.paused &&
        document.visibilityState === "visible" &&
        now - info.lastFrameCaptureMs >= 2500;
      if (needFrame || now - info.lastTimeReportMs >= 900) {
        info.lastTimeReportMs = now;
        if (needFrame) info.lastFrameCaptureMs = now;
        sendPlayerState(el, needFrame);
      }
    };
    const onVolumeChange = () => {
      if (info.tracked) scheduleSync(el, false);
    };
    const onStateChange = () => {
      if (info.tracked) scheduleSync(el, false);
    };

    const options = { signal: listeners.signal };
    el.addEventListener("play", onPlay, options);
    el.addEventListener("playing", onPlaying, options);
    el.addEventListener("pause", onPause, options);
    el.addEventListener("ended", onPause, options);
    el.addEventListener("seeked", onSeeked, options);
    el.addEventListener("timeupdate", onTimeUpdate, options);
    el.addEventListener("volumechange", onVolumeChange, options);
    el.addEventListener("ratechange", onStateChange, options);
    el.addEventListener("durationchange", onStateChange, options);
    el.addEventListener("loadeddata", () => {
      if (info.tracked) sendPlayerState(el, true);
    }, options);

    if (playbackStarted || (!el.paused && el.played.length > 0)) {
      onPlaying();
    }
  }

  function detachElement(el) {
    if (el.isConnected) return; // A DOM move produces both removal and insertion records.
    stopElementStream(el);
    const info = elementMeta.get(el);
    if (!info) return;
    info.listeners.abort();
    if (info.syncTimer) {
      clearTimeout(info.syncTimer);
      info.syncTimer = null;
    }
    trackedById.delete(info.localId);
    if (info.tracked) {
      reportToExtension({ type: "player_remove", localId: info.localId });
    }
    elementMeta.delete(el);
  }

  function scanRoot(root) {
    if (!root || !root.querySelectorAll) return;
    for (const el of root.querySelectorAll("video, audio")) {
      attachElement(el);
    }
  }

  const observer = new MutationObserver((mutations) => {
    for (const m of mutations) {
      for (const node of m.addedNodes) {
        if (node instanceof HTMLMediaElement) {
          attachElement(node);
        } else if (node instanceof Element) {
          scanRoot(node);
        }
      }
      for (const node of m.removedNodes) {
        if (node instanceof HTMLMediaElement) {
          detachElement(node);
        } else if (node instanceof Element) {
          for (const el of node.querySelectorAll("video, audio")) {
            detachElement(el);
          }
        }
      }
    }
  });

  observer.observe(document, { childList: true, subtree: true });
  scanRoot(document);

  if (site === "spotify" || site === "soundcloud") {
    const play = HTMLMediaElement.prototype.play;
    const pendingAudio = new WeakSet();
    HTMLMediaElement.prototype.play = function (...args) {
      if (this instanceof HTMLMediaElement && !this.isConnected && !elementMeta.has(this) &&
          !pendingAudio.has(this)) {
        pendingAudio.add(this);
        this.addEventListener("playing", () => {
          pendingAudio.delete(this);
          attachElement(this, true);
        }, { once: true });
      }
      return Reflect.apply(play, this, args);
    };
  }

  // Capture last visible video frame right as the user leaves the tab.
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "hidden") {
      for (const el of trackedById.values()) {
        const info = elementMeta.get(el);
        if (info?.tracked) {
          sendPlayerState(el, true);
        }
      }
    }
  });

  window.addEventListener("yt-navigate-finish", () => {
    setTimeout(() => {
      for (const el of trackedById.values()) {
        const info = elementMeta.get(el);
        if (info?.tracked) {
          sendPlayerState(el, true);
        }
      }
    }, 350);
  });

  window.addEventListener("pageshow", (event) => {
    if (!event.persisted) return;
    for (const el of trackedById.values()) {
      sendPlayerState(el, true);
    }
  });

  // A paused player stops firing timeupdate, so its "last played" stamp would
  // age out of the menu's thirty-minute window while the tab is still open -
  // which is why a YouTube video paused for a while vanished from `pie_menu
  // media` until Chrome was restarted. A slow heartbeat refreshes the stamp for
  // a paused, tracked player; the tab going away still sends player_remove, so
  // the entry disappears when it really should.
  const PAUSED_HEARTBEAT_MS = 60 * 1000;
  setInterval(() => {
    for (const el of trackedById.values()) {
      const info = elementMeta.get(el);
      if (!info?.tracked || !el.paused) continue;
      info.lastPlayedAtMs = Date.now();
      sendPlayerState(el, false);
    }
  }, PAUSED_HEARTBEAT_MS);

  function playElement(el) {
    const isTwitch = site === "twitch";
    if (isTwitch) {
      const button = document.querySelector('[data-a-target="player-play-pause-button"]');
      if (button) {
        const label = (button.getAttribute("aria-label") || "").toLowerCase();
        if (label.includes("play") || el.paused || el.ended) {
          button.click();
        }
      }
    }
    el.play().catch(() => {});
  }

  function pauseElement(el) {
    const isTwitch = site === "twitch";
    if (isTwitch) {
      const button = document.querySelector('[data-a-target="player-play-pause-button"]');
      if (button) {
        const label = (button.getAttribute("aria-label") || "").toLowerCase();
        if (label.includes("pause") || (!el.paused && !el.ended)) {
          button.click();
        }
      }
    }
    el.pause();
  }

  window.addEventListener("message", (event) => {
    if (event.source !== window || event.data?.source !== "__watchers_media_control") return;
    const msg = event.data.message;
    if (!msg || msg.type !== "media_command") return;
    const el = trackedById.get(msg.localId);
    if (!el) return;

    switch (msg.action) {
      case "play":
        playElement(el);
        break;
      case "pause":
        pauseElement(el);
        break;
      case "stop":
        pauseElement(el);
        try {
          el.currentTime = 0;
        } catch (_err) {}
        break;
      case "play_pause":
        if (el.paused || el.ended) {
          playElement(el);
        } else {
          pauseElement(el);
        }
        break;
      case "seek":
        if (typeof msg.value === "number" && Number.isFinite(msg.value)) {
          const maxDur = Number.isFinite(el.duration) ? el.duration : msg.value;
          el.currentTime = Math.max(0, Math.min(msg.value, maxDur));
        }
        break;
      case "seek_by":
        if (typeof msg.value === "number" && Number.isFinite(msg.value)) {
          const maxDur = Number.isFinite(el.duration) ? el.duration : Infinity;
          el.currentTime = Math.max(0, Math.min(el.currentTime + msg.value, maxDur));
        }
        break;
      case "set_volume":
        if (typeof msg.value === "number" && Number.isFinite(msg.value)) {
          setPlayerVolume(el, msg.value);
          if (msg.value > 0 && el.muted) el.muted = false;
        }
        break;
      case "toggle_mute":
        el.muted = !el.muted;
        break;
      case "set_rate":
        if (typeof msg.value === "number" && Number.isFinite(msg.value)) {
          el.playbackRate = Math.max(0.25, Math.min(4, msg.value));
        }
        break;
      case "next":
        if (pageCanNext) {
          window.postMessage({ source: "__watchers_media_cmd", action: "nexttrack" }, "*");
        } else if (site === "youtube") {
          document.querySelector(".ytp-next-button")?.click();
        }
        break;
      case "prev":
      case "previous":
        if (pageCanPrev) {
          window.postMessage({ source: "__watchers_media_cmd", action: "previoustrack" }, "*");
        } else if (site === "youtube") {
          document.querySelector(".ytp-prev-button")?.click();
        }
        break;
      case "capture_frame":
        sendPlayerState(el, true);
        break;
      case "start_stream":
        startStreaming();
        break;
      case "stop_stream":
        stopStreaming();
        break;
    }
  });
})();
