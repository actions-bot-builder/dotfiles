// ==UserScript==
// @name         SoundCloud & Spotify Feed Filter (Cross-Platform Sync)
// @namespace    http://tampermonkey.net/
// @version      5.17
// @downloadURL  https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest/music-stream-saver.user.js
// @updateURL    https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest/music-stream-saver.user.js
// @bundle-dependency libs/dom-utils.js
// @bundle-dependency modules/music-stream/music-db.js
// @bundle-dependency modules/music-stream/music-sync.js
// @bundle-dependency modules/music-stream/spotidown.js
// @bundle-dependency modules/music-stream/spotify-dom.js
// @bundle-dependency modules/music-stream/track-matcher.js
// @bundle-dependency modules/music-stream/styles.js
// @match        https://soundcloud.com/*
// @match        https://open.spotify.com/*
// @match        https://spotidown.app/*
// @match        https://ost-songs.app/*
// @grant        GM_xmlhttpRequest
// @grant        GM_setValue
// @grant        GM_getValue
// @grant        GM_deleteValue
// @grant        GM_listValues
// @grant        GM_addValueChangeListener
// @grant        GM_registerMenuCommand
// @grant        GM_setClipboard
// @grant        GM_download
// @grant        unsafeWindow
// @run-at       document-start
// @connect      spotidown.app
// @connect      *.spotidown.app
// @connect      ost-songs.app
// @connect      *.ost-songs.app
// @connect      *
// ==/UserScript==

(function () {
  'use strict';

  // ──────────────────────────────────────────────────────────────
  //  SPOTIFY DOWNLOADER AUTOMATION (spotidown.app / ost-songs.app)
  // ──────────────────────────────────────────────────────────────
  const { runSpotidownAutomation, getTrackIdFromSpotifyUrl } = globalThis.UserScriptLib.music.spotidown;

  // ──────────────────────────────────────────────────────────────
  //  ENTRY — branch off to spotidown automation, otherwise proceed
  // ──────────────────────────────────────────────────────────────
  const isSpotidown =
    location.hostname.includes("spotidown.app") ||
    location.hostname.includes("ost-songs.app");

  if (isSpotidown) {
    runSpotidownAutomation();
    return;
  }

  // ──────────────────────────────────────────────────────────────
  //  SPOTIFY NOW PLAYING DOM HELPER
  // ──────────────────────────────────────────────────────────────
  const { getNowPlayingElements, createSpotifyHelpers } = globalThis.UserScriptLib.music.spotify;

  // ──────────────────────────────────────────────────────────────
  //  SPOTIFY WIDEVINE 429 INTERCEPTOR
  // ──────────────────────────────────────────────────────────────
  const WIDEVINE_URL = 'gew1-spclient.spotify.com/widevine-license/v1/audio/license';
  const COOLDOWN_MS = 12000;
  const HOLD_MS = 10500;
  let isRateLimited = false;

  const originalFetch = unsafeWindow.fetch;
  unsafeWindow.fetch = function (...args) {
    const url = args[0] instanceof Request ? args[0].url : String(args[0]);

    if (!url || !url.includes(WIDEVINE_URL)) {
      return originalFetch.apply(this, args);
    }

    const retryArgs = args.map(a => (a instanceof Request ? a.clone() : a));

    return originalFetch.apply(this, args).then(async (response) => {
      if (response.status !== 429) return response;

      console.warn('[Userscript] License 429 — holding fetch to prevent auto-advance');
      handleLicense429();

      await new Promise(r => setTimeout(r, HOLD_MS));

      console.log('[Userscript] Retrying license fetch after cooldown');
      return originalFetch.apply(this, retryArgs);
    }).catch(async (err) => {
      if (err && err.message && err.message.includes('429')) {
        console.warn('[Userscript] License 429 (thrown) — holding to prevent auto-advance');
        handleLicense429();
        await new Promise(r => setTimeout(r, HOLD_MS));
        return originalFetch.apply(this, retryArgs);
      }
      throw err;
    });
  };

  function pausePlayback() {
    let attempts = 0;
    const maxAttempts = 12;

    const tryPause = () => {
      attempts++;
      const btn = document.querySelector('[data-testid="control-button-playpause"]');
      if (btn && btn.getAttribute('aria-label') === 'Pause') {
        try { btn.click(); } catch (e) { }
        try {
          btn.dispatchEvent(new MouseEvent('click', {
            bubbles: true, cancelable: true, view: unsafeWindow,
            button: 0, buttons: 1
          }));
        } catch (e) { }
      }
      if (attempts < maxAttempts) setTimeout(tryPause, 200);
    };
    tryPause();

    try {
      const player = unsafeWindow.Spotify && unsafeWindow.Spotify.Player;
      if (player && typeof player.pause === 'function') player.pause();
    } catch (_) { }
  }

  function handleLicense429() {
    if (isRateLimited) return;
    isRateLimited = true;
    const cooldownEnd = Date.now() + COOLDOWN_MS;

    const { titleEl: tEl, artistEl: aEl } = getNowPlayingElements();
    const targetTitle = tEl ? tEl.textContent.trim() : "";
    const targetArtist = aEl ? aEl.textContent.trim() : "";

    pausePlayback();
    showWaitOverlay(10);

    let snapBacks = 0;
    const watcher = setInterval(() => {
      if (Date.now() > cooldownEnd) {
        clearInterval(watcher);
        return;
      }

      const { titleEl: curT, artistEl: curA } = getNowPlayingElements();
      const curTitle = curT ? curT.textContent.trim() : "";
      const curArtist = curA ? curA.textContent.trim() : "";

      if (targetTitle && (curTitle !== targetTitle || curArtist !== targetArtist)) {
        if (snapBacks < 3) {
          snapBacks++;
          console.warn('[Userscript] Auto-advance detected — skipping back');
          const prevBtn = document.querySelector('[data-testid="control-button-skip-back"]');
          if (prevBtn) {
            try { prevBtn.click(); } catch (e) { }
            setTimeout(pausePlayback, 400);
          }
        }
      } else {
        const playPauseBtn = document.querySelector('[data-testid="control-button-playpause"]');
        if (playPauseBtn && playPauseBtn.getAttribute('aria-label') === 'Pause') {
          playPauseBtn.click();
        }
      }
    }, 150);

    setTimeout(() => { isRateLimited = false; }, COOLDOWN_MS);
  }

  function showWaitOverlay(seconds) {
    let overlay = document.getElementById('sc-429-overlay');
    if (overlay) overlay.remove();

    overlay = document.createElement('div');
    overlay.id = 'sc-429-overlay';
    overlay.style.cssText = `
      position: fixed;
      top: 24px;
      left: 50%;
      transform: translateX(-50%);
      background: rgba(0, 0, 0, 0.92);
      color: #fff;
      padding: 16px 28px;
      border-radius: 10px;
      z-index: 99999999;
      font-family: Inter, -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
      font-size: 14px;
      text-align: center;
      border: 1px solid #ff4444;
      box-shadow: 0 8px 32px rgba(0,0,0,0.6);
      line-height: 1.5;
      pointer-events: none;
    `;
    document.body.appendChild(overlay);

    let remaining = seconds;
    const render = () => {
      overlay.innerHTML = `
        <div style="font-size: 16px; font-weight: 700; margin-bottom: 6px;">⏸ Spotify Rate Limited</div>
        <div>Playback paused to avoid the "Can't play this right now" error.</div>
        <div style="margin-top: 8px; font-size: 13px; opacity: 0.85;">
          Please wait <strong>${remaining}</strong> second${remaining !== 1 ? 's' : ''} before resuming.
        </div>
      `;
    };
    render();

    const interval = setInterval(() => {
      remaining--;
      if (remaining <= 0) {
        clearInterval(interval);
        overlay.remove();
      } else {
        render();
      }
    }, 1000);
  }
  // ──────────────────────────────────────────────────────────────

  if (window.self !== window.top) return;

  const ignoredPaths = ['/embeds/', '/creator', '/settings', '/pages/', '/messages'];
  if (ignoredPaths.some(path => location.pathname.includes(path))) return;

  const isSC = location.hostname.includes("soundcloud.com");
  const isSpotify = location.hostname.includes("spotify.com");

  // --- LOCAL MUSIC HISTORY ---
  const USER_BLACKLIST = new Set([
    "sxre", "trvth ✨", "my bad 🤬", "monta", "zømb", "l3nny", "chyl"
  ]);
  const DEFAULT_TAG_BLACKLIST = [
    "phonk house", "phonk", "phonkwave", "wavephonk", "rap", "trap",
    "ambient", "hardstyle", "dubwars", "hip-hop & rap", "hiphop", "hip-hop"
  ];
  const DEFAULT_TAGS_SEEDED_KEY = "sc_default_tags_seeded_v1";

  const { localDay, toDay } = globalThis.UserScriptLib.music.db;
  let playedDb = Object.create(null);
  let playedRevision = 0;
  const storedBlacklistedTags = GM_getValue('blacklistedTags', null);
  let blacklistedTags = Array.isArray(storedBlacklistedTags)
    ? storedBlacklistedTags
    : (GM_getValue(DEFAULT_TAGS_SEEDED_KEY, false) ? [] : [...DEFAULT_TAG_BLACKLIST]);
  let lastDetectedSong = null;
  let blockItemsTimer = null;
  let lastSyncError = null;
  const recordRetryTimers = new Map();

  const sessionPlayed = new Set();
  const trackUrlCache = new Map();
  const MAX_SESSION_TRACKS = 512;

  function rememberSessionTrack(trackId) {
    sessionPlayed.delete(trackId);
    sessionPlayed.add(trackId);
    if (sessionPlayed.size > MAX_SESSION_TRACKS) {
      sessionPlayed.delete(sessionPlayed.values().next().value);
    }
  }

  const { cleanStr, normalizeUrl, createMatcher } = globalThis.UserScriptLib.music.matcher;
  const musicSync = globalThis.UserScriptLib.music.sync.createMusicSync({
    // Violentmonkey's sandbox window wrapper differs from the page WindowProxy.
    // The extension reply's event.source is the real page window.
    window: unsafeWindow,
    gmGet: (key, fallback) => GM_getValue(key, fallback),
    gmSet: (key, value) => GM_setValue(key, value),
    gmDelete: key => GM_deleteValue(key),
    gmList: () => GM_listValues(),
    onMatches: () => triggerBlockItems(),
    onStatus: status => {
      if (status.error && status.error !== lastSyncError) {
        lastSyncError = status.error;
        console.warn('[Music history]', status.error);
      } else if (!status.error) {
        lastSyncError = null;
      }
    }
  });

  const pendingScTrackIds = new Set();
  const resolvedScTrackIds = new Set();
  let pendingTimeoutTimer = null;

  function handleScRemoteLookup(candidate) {
    const songId = candidate.track_id;
    const isPlayed = musicSync.lookup(candidate);
    if (isPlayed) {
      if (songId) {
        resolvedScTrackIds.add(songId);
        pendingScTrackIds.delete(songId);
      }
      return true;
    }
    if (!musicSync.status().available) {
      if (songId) resolvedScTrackIds.add(songId);
      return false;
    }
    if (songId && !resolvedScTrackIds.has(songId)) {
      pendingScTrackIds.add(songId);
      if (!pendingTimeoutTimer) {
        pendingTimeoutTimer = setTimeout(() => {
          pendingTimeoutTimer = null;
          for (const id of pendingScTrackIds) resolvedScTrackIds.add(id);
          pendingScTrackIds.clear();
          triggerBlockItems();
        }, 1200);
      }
    }
    return false;
  }

  const { isScTrackPlayed, isSpotifyTrackPlayed } = createMatcher(
    () => playedDb,
    () => playedRevision,
    candidate => (candidate.kind === 'soundcloud' ? handleScRemoteLookup(candidate) : musicSync.lookup(candidate))
  );

  // The page keeps only plays made in this tab. The indexed history remains in
  // Watchers' on-disk SQLite database and is queried in bounded batches.
  function recordPlayed(key, atMs = Date.now()) {
    if (!key) return false;
    if (recordRetryTimers.has(key)) return false;
    const day = localDay(atMs);
    const existing = toDay(playedDb[key]);
    if (existing !== null && existing <= day) return false;

    try {
      musicSync.record(key, day);
    } catch (error) {
      console.error('[Music history] Could not persist the local outbox record:', error);
      recordRetryTimers.set(key, setTimeout(() => {
        recordRetryTimers.delete(key);
        recordPlayed(key, atMs);
      }, 1000));
      return false;
    }
    if (!(key in playedDb) && Object.keys(playedDb).length >= MAX_SESSION_TRACKS) {
      playedDb = Object.fromEntries(Object.entries(playedDb).slice(1));
    }
    playedDb[key] = day;
    playedRevision++;
    musicSync.invalidate();
    return true;
  }

  const toggleTag = (tag) => {
    const updated = new Set(blacklistedTags);
    const blocked = !updated.has(tag);
    if (blocked) updated.add(tag);
    else updated.delete(tag);
    try {
      musicSync.setTag(tag, blocked);
    } catch (error) {
      console.error('[Music history] Could not persist the tag change:', error);
      return;
    }
    blacklistedTags = [...updated];
    GM_setValue('blacklistedTags', blacklistedTags);
    triggerBlockItems();
  };

  // --- STYLES ---
  globalThis.UserScriptLib.music.styles.apply();
  globalThis.UserScriptLib.dom.addStyle(`
    body.sc-hide-played .soundList__item:not([data-sc-processed]),
    body.sc-hide-played .soundList__item.sc-resolving {
      display: none !important;
    }
  `);

  // --- SPOTIFY CONTEXT MENU & TRACK HELPERS ---
  let lastTrackContext = null;

  const { getTrackInfoFromRow, getTrackInfoFromCard, getTrackInfoFromNowPlaying, getTrackUrlFromRow, findTrackUrlInReactFiber, resolveAlbumTrackUrl, resolveCurrentTrackUrl, getReleaseDateForRow } = createSpotifyHelpers({ originalFetch, cleanStr, trackUrlCache });

  // ──────────────────────────────────────────────────────────────
  //  DOWNLOAD BUTTON
  // ──────────────────────────────────────────────────────────────
  function triggerDownload(trackInfo, trackUrl) {
    if (!trackInfo || !trackUrl) return;

    const trackId = getTrackIdFromSpotifyUrl(trackUrl);
    const trackData = {
      artist: trackInfo.artist,
      title: trackInfo.title,
      trackUrl: trackUrl,
      ts: Date.now()
    };
    if (trackId) {
      try { GM_setValue("spdl_info_" + trackId, trackData); } catch (_) { }
    }
    try { GM_setValue("spdl_info_latest", trackData); } catch (_) { }

    const encoded = encodeURIComponent(trackUrl);
    const encArtist = encodeURIComponent(trackInfo.artist || "");
    const encTitle = encodeURIComponent(trackInfo.title || "");
    const targetUrl = `https://spotidown.app/en7#download=${encoded}&artist=${encArtist}&title=${encTitle}`;

    let win = null;
    try {
      win = window.open(
        targetUrl,
        "_blank",
        "popup=yes,width=1,height=1,left=9999,top=9999,menubar=no,toolbar=no,location=no,status=no,resizable=no,scrollbars=no"
      );
    } catch (_) { }

    if (win && !win.closed) {
      try { win.blur(); } catch (_) { }
      try { window.focus(); } catch (_) { }
      const sendToBack = () => {
        try { win.blur(); } catch (_) { }
        try { window.focus(); } catch (_) { }
      };
      sendToBack();
      setTimeout(sendToBack, 50);
      setTimeout(sendToBack, 150);
      setTimeout(sendToBack, 400);
      setTimeout(sendToBack, 800);
    }

    if (!win || win.closed) {
      try {
        window.open(targetUrl, "_blank");
      } catch (e) {
        console.warn("[SpotifyDL] Popup blocked. Please allow popups for open.spotify.com.");
        const a = document.createElement("a");
        a.href = targetUrl;
        a.target = "_blank";
        a.rel = "noopener noreferrer";
        a.textContent = "▶ Click here to start download (popup blocked)";
        a.style.cssText =
          "position:fixed;bottom:20px;left:50%;transform:translateX(-50%);" +
          "z-index:9999999;background:#1DB954;color:#000;padding:10px 18px;" +
          "border-radius:8px;font-family:Inter,sans-serif;font-weight:700;" +
          "text-decoration:none;box-shadow:0 4px 12px rgba(0,0,0,0.5);";
        document.body.appendChild(a);
        setTimeout(() => a.remove(), 8000);
      }
    }
  }

  function createDownloadSvg() {
    return (
      '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" aria-hidden="true">' +
      '<path d="M7.47 10.78a.75.75 0 0 0 1.06 0l3.75-3.75a.75.75 0 0 0-1.06-1.06L8.75 8.44V1.75a.75.75 0 0 0-1.5 0v6.69L4.78 5.97a.75.75 0 0 0-1.06 1.06l3.75 3.75zM3.75 13a.75.75 0 0 0 0 1.5h8.5a.75.75 0 0 0 0-1.5h-8.5z"/>' +
      '</svg>'
    );
  }

  function addDownloadButton(row, trackInfo, trackUrl) {
    if (!row || !trackInfo || !trackUrl) return;

    let btn = row.querySelector(".spotify-download-btn");
    const existingUrl = btn ? btn.dataset.trackUrl : null;
    if (btn && existingUrl === trackUrl) return;

    if (!btn) {
      btn = document.createElement("button");
      btn.className = "spotify-download-btn";
      btn.title = "Download MP3 (Artist - Title)";
      btn.setAttribute("aria-label", "Download track");
      btn.innerHTML = createDownloadSvg();

      const trailing = row.querySelector('[data-testid="trailing"]');
      if (trailing) {
        const moreBtn =
          trailing.querySelector('button[data-testid="more-button"]') ||
          trailing.querySelector('button[aria-haspopup="menu"]');
        if (moreBtn && moreBtn.parentElement) {
          moreBtn.parentElement.insertBefore(btn, moreBtn);
        } else {
          (trailing.querySelector("div") || trailing).appendChild(btn);
        }
      } else {
        const lastCell = row.querySelector('[role="gridcell"]:last-child');
        if (!lastCell) return;
        lastCell.appendChild(btn);
      }
    }

    btn.dataset.trackUrl = trackUrl;
    btn.onclick = (e) => {
      e.preventDefault();
      e.stopPropagation();
      btn.classList.add("downloading");
      try { triggerDownload(trackInfo, trackUrl); }
      catch (err) { console.warn("[SpotifyDL] triggerDownload error:", err); }
      setTimeout(() => btn.classList.remove("downloading"), 4000);
    };
  }

  function addDownloadButtonToCard(card, trackInfo) {
    if (!card || !trackInfo) return;

    let btn = card.querySelector(".spotify-download-btn");
    const container = card.querySelector('.buiXavLpWsxUDu7qnGhT') || card.querySelector('footer');
    if (!container) return;

    if (!btn) {
      btn = document.createElement("button");
      btn.type = "button";
      btn.className = "spotify-download-btn";
      btn.title = `Download "${trackInfo.artist} - ${trackInfo.title}" (MP3)`;
      btn.setAttribute("aria-label", "Download track");
      btn.innerHTML = createDownloadSvg();

      btn.onclick = async (e) => {
        e.preventDefault();
        e.stopPropagation();

        const info = {
          title: btn.dataset.trackTitle || trackInfo.title,
          artist: btn.dataset.trackArtist || trackInfo.artist
        };

        btn.classList.add("downloading");
        try {
          let trackUrl = btn.dataset.trackUrl;
          if (!trackUrl) {
            const cacheKey = `${cleanStr(info.title)}::${cleanStr(info.artist)}`;
            trackUrl = trackUrlCache.get(cacheKey);
          }
          if (!trackUrl) {
            const albumUriEl = card.querySelector('[data-uri*="spotify:album:"]');
            let albumId = albumUriEl ? albumUriEl.getAttribute('data-uri').replace('spotify:album:', '') : null;
            if (!albumId) {
              const albumLink = card.querySelector('a[href*="/album/"]');
              const m = albumLink ? (albumLink.getAttribute('href') || '').match(/\/album\/([a-zA-Z0-9]+)/) : null;
              if (m) albumId = m[1];
            }
            if (albumId) {
              trackUrl = await resolveAlbumTrackUrl(albumId, info.title);
            }
          }
          if (trackUrl) {
            btn.dataset.trackUrl = trackUrl;
            trackUrlCache.set(`${cleanStr(info.title)}::${cleanStr(info.artist)}`, trackUrl);
            triggerDownload(info, trackUrl);
          } else {
            console.warn("[SpotifyDL] Could not resolve track URL for card:", info);
            btn.title = "Could not resolve track URL";
          }
        } catch (err) {
          console.warn("[SpotifyDL] Card download error:", err);
        } finally {
          setTimeout(() => btn.classList.remove("downloading"), 4000);
        }
      };

      const moreBtn = container.querySelector('button[data-testid="more-button"]');
      if (moreBtn) {
        container.insertBefore(btn, moreBtn);
      } else {
        container.appendChild(btn);
      }
    }

    btn.dataset.trackTitle = trackInfo.title;
    btn.dataset.trackArtist = trackInfo.artist;
    btn.title = `Download "${trackInfo.artist} - ${trackInfo.title}" (MP3)`;

    const cacheKey = `${cleanStr(trackInfo.title)}::${cleanStr(trackInfo.artist)}`;
    if (trackUrlCache.has(cacheKey)) {
      btn.dataset.trackUrl = trackUrlCache.get(cacheKey);
    }
  }

  function ensureNowPlayingDownloadButton(rawNpTitle, rawNpArtist) {
    const npWidget = document.querySelector(
      '[data-testid="now-playing-widget-v2"], [data-testid="now-playing-widget"], [data-testid="now-playing-bar"]'
    );
    if (!npWidget) return;

    const existingBtn = npWidget.querySelector(".spotify-np-download-btn");
    if (!rawNpTitle || !rawNpArtist) {
      if (existingBtn) existingBtn.remove();
      return;
    }

    const npLikeBtn = npWidget.querySelector(
      'button[aria-label*="Liked Songs"], button[aria-label*="library"], button[aria-label*="Save"], button[aria-checked]'
    );
    const container =
      document.querySelector('.XbPvmnihs9RIqUSkVHjv') ||
      (npLikeBtn ? npLikeBtn.parentElement : npWidget);

    if (!container) return;

    if (npLikeBtn && container === npLikeBtn.parentElement) {
      container.style.display = 'inline-flex';
      container.style.alignItems = 'center';
    }

    let btn = existingBtn;
    if (!btn) {
      btn = document.createElement("button");
      btn.type = "button";
      btn.className = "spotify-download-btn spotify-np-download-btn";
      btn.setAttribute("aria-label", "Download current track");
      btn.innerHTML = createDownloadSvg();

      btn.onclick = async (e) => {
        e.preventDefault();
        e.stopPropagation();
        const info = {
          title: btn.dataset.npTitle || "",
          artist: btn.dataset.npArtist || ""
        };
        if (!info.title || !info.artist) return;

        btn.classList.add("downloading");
        try {
          const trackUrl = await resolveCurrentTrackUrl(info);
          if (trackUrl) {
            triggerDownload(info, trackUrl);
          } else {
            console.warn("[SpotifyDL] Could not resolve track URL for currently playing song:", info);
            btn.title = "Could not resolve track URL";
          }
        } catch (err) {
          console.warn("[SpotifyDL] Now Playing download error:", err);
        } finally {
          setTimeout(() => btn.classList.remove("downloading"), 4000);
        }
      };

      const npBadge = container.querySelector('.spotify-listened-badge.np-badge');
      if (npBadge) {
        container.insertBefore(btn, npBadge);
      } else {
        container.appendChild(btn);
      }
    }

    const npKey = `${rawNpTitle}::${rawNpArtist}`;
    if (btn.dataset.npKey !== npKey) {
      btn.dataset.npKey = npKey;
      btn.dataset.npTitle = rawNpTitle;
      btn.dataset.npArtist = rawNpArtist;
      btn.title = `Download "${rawNpArtist} - ${rawNpTitle}" (MP3)`;
    }
  }

  if (isSpotify) {
    document.addEventListener("contextmenu", (e) => {
      const row = e.target.closest('[data-testid="tracklist-row"], [data-encore-id="listRow"], [role="row"]');
      if (row) {
        lastTrackContext = getTrackInfoFromRow(row);
        return;
      }
      const card = e.target.closest('[data-encore-id="box"], [data-encore-id="card"], div:has(> [class*="card__on-click"])');
      if (card) {
        lastTrackContext = getTrackInfoFromCard(card);
        return;
      }
      const np = e.target.closest('[data-testid="now-playing-widget-v2"], [data-testid="now-playing-widget"], [data-testid="now-playing-bar"], footer, .now-playing-bar');
      if (np) {
        lastTrackContext = getTrackInfoFromNowPlaying();
      }
    }, true);

    document.addEventListener("click", (e) => {
      const interactiveEl = e.target.closest(
        'button, [role="button"], a[href*="/artist/"], .spotify-download-btn, [data-testid="more-button"], [data-testid="add-button"], [data-testid="play-button"], input, select, textarea'
      );

      if (!interactiveEl) {
        const card = e.target.closest('[data-shelf="shelf"] [data-encore-id="box"], [data-testid="component-shelf"] [data-encore-id="box"], [data-shelf="shelf"] [data-encore-id="card"], [data-testid="component-shelf"] [data-encore-id="card"]');
        if (card) {
          const playBtn = card.querySelector('button[data-testid="play-button"]');
          if (playBtn) {
            e.preventDefault();
            e.stopPropagation();
            playBtn.click();
            return;
          }
        }

        const row = e.target.closest('[data-testid="tracklist-row"], [data-encore-id="listRow"]');
        if (row) {
          const playBtn = row.querySelector('button[aria-label*="Play"], button[aria-label*="Pause"]');
          if (playBtn) {
            e.preventDefault();
            e.stopPropagation();
            playBtn.click();
            return;
          }
        }
      }

      const moreBtn = e.target.closest('[data-testid="more-button"], button[aria-haspopup="menu"]');
      if (moreBtn) {
        const row = moreBtn.closest('[data-testid="tracklist-row"], [data-encore-id="listRow"], [role="row"]');
        if (row) {
          lastTrackContext = getTrackInfoFromRow(row);
          return;
        }
        const card = moreBtn.closest('[data-encore-id="box"], [data-encore-id="card"], div:has(> [class*="card__on-click"])');
        if (card) {
          lastTrackContext = getTrackInfoFromCard(card);
          return;
        }
        const np = moreBtn.closest('[data-testid="now-playing-widget-v2"], [data-testid="now-playing-widget"], [data-testid="now-playing-bar"], footer, .now-playing-bar');
        if (np) {
          lastTrackContext = getTrackInfoFromNowPlaying();
        }
      }
    }, true);
  }

  function handleSpotifyContextMenu(menu) {
    if (!menu || menu.querySelector('.sc-copy-track-li')) return;

    let trackInfo = lastTrackContext;

    if (!trackInfo) {
      const hlMatch = menu.querySelector('a[href*="highlight=spotify:track:"]');
      if (hlMatch) {
        const m = hlMatch.href.match(/spotify:track:([a-zA-Z0-9]+)/);
        if (m) {
          const rowLink = document.querySelector(`[data-testid="tracklist-row"] a[href*="${m[1]}"], [data-encore-id="listRow"] a[href*="${m[1]}"]`);
          if (rowLink) trackInfo = getTrackInfoFromRow(rowLink.closest('[data-testid="tracklist-row"], [data-encore-id="listRow"], [role="row"]'));
        }
      }
    }

    if (!trackInfo) {
      const selectedRow = document.querySelector('[role="row"][aria-selected="true"] [data-testid="tracklist-row"], [data-testid="tracklist-row"][aria-selected="true"], [data-encore-id="listRow"][aria-selected="true"], [role="row"][aria-selected="true"]');
      if (selectedRow) trackInfo = getTrackInfoFromRow(selectedRow);
    }

    if (!trackInfo) trackInfo = getTrackInfoFromNowPlaying();
    if (!trackInfo) return;

    const copyString = `${trackInfo.artist} - ${trackInfo.title}`;

    const li = document.createElement("li");
    li.className = "nXqk96fy6BDNYRvltieY sc-copy-track-li";
    li.setAttribute("role", "presentation");

    li.innerHTML = `
            <button class="fmmygDM45MTS7I35OyLh sc-copy-track-btn" data-row-size="small" role="menuitem" tabindex="-1" style="width: 100%; border: none; background: transparent; cursor: pointer; text-align: left; display: flex; align-items: center;">
                <div class="djsDgqLgMea1jkvv2gAS" style="display: flex; align-items: center; margin-right: 12px;">
                    <svg data-encore-id="icon" role="img" aria-hidden="true" class="e-10860-icon" viewBox="0 0 16 16" style="--encore-icon-fill: var(--text-subdued, #b3b3b3); width: 16px; height: 16px; fill: currentColor;">
                        <path d="M11.5 1h-7A1.5 1.5 0 0 0 3 2.5v9A1.5 1.5 0 0 0 4.5 13h7a1.5 1.5 0 0 0 1.5-1.5v-9A1.5 1.5 0 0 0 11.5 1zm.5 10.5a.5.5 0 0 1-.5.5h-7a.5.5 0 0 1-.5-.5v-9a.5.5 0 0 1 .5-.5h7a.5.5 0 0 1 .5.5v9zM2 4.5A1.5 1.5 0 0 0 .5 6v7.5A1.5 1.5 0 0 0 2 15h7.5A1.5 1.5 0 0 0 11 13.5V13h-1v.5a.5.5 0 0 1-.5.5H2a.5.5 0 0 1-.5-.5V6a.5.5 0 0 1 .5-.5H2.5v-1H2z"/>
                    </svg>
                </div>
                <div class="obXoS6exmFOrsQ0USNwL" style="overflow: hidden; text-overflow: ellipsis; white-space: nowrap;">
                    <span class="e-10860-text encore-text-body-small ellipsis-one-line kgpJNATRQslYCzIZa4UG sc-copy-text" data-encore-id="text" dir="auto">Copy "${copyString}"</span>
                </div>
            </button>
        `;

    const btn = li.querySelector("button");
    btn.addEventListener("click", (e) => {
      e.preventDefault();
      e.stopPropagation();

      if (typeof GM_setClipboard !== "undefined") {
        GM_setClipboard(copyString);
      } else if (navigator.clipboard) {
        navigator.clipboard.writeText(copyString);
      }

      const labelSpan = li.querySelector(".sc-copy-text");
      if (labelSpan) labelSpan.textContent = "Copied!";

      setTimeout(() => {
        document.body.click();
      }, 350);
    });

    const shareItem = Array.from(menu.querySelectorAll("li")).find(item => item.textContent.toLowerCase().includes("share"));
    if (shareItem) {
      menu.insertBefore(li, shareItem);
    } else {
      menu.appendChild(li);
    }
  }

  // --- SPOTIFY HIDE CONTROLLERS ---
  let isSpotifyHidePlayed = GM_getValue("sp_hide_played", false);

  const updateSpotifyHidePlayedUI = () => {
    if (isSpotifyHidePlayed) {
      document.body.classList.add("sp-hide-played");
    } else {
      document.body.classList.remove("sp-hide-played");
    }
    const hideBtn = document.querySelector(".sp-toggle-hide-btn");
    if (hideBtn) {
      hideBtn.classList.toggle("active", isSpotifyHidePlayed);
      hideBtn.textContent = isSpotifyHidePlayed ? "Hide Listened: ON" : "Hide Listened: OFF";
    }
  };

  const toggleSpotifyHidePlayed = () => {
    isSpotifyHidePlayed = !isSpotifyHidePlayed;
    GM_setValue("sp_hide_played", isSpotifyHidePlayed);
    updateSpotifyHidePlayedUI();
  };

  // --- SOUNDCLOUD REPOSTER INFO HELPER ---
  function getReposterInfo(soundEl) {
    const contextEl = soundEl.querySelector('.soundContext');
    if (contextEl) {
      const ctxText = (contextEl.textContent || "").toLowerCase();
      if (ctxText.includes('repost')) {
        const link = contextEl.querySelector('a.soundContext__usernameLink, a[href^="/"]');
        if (link) {
          const href = link.getAttribute('href').split('?')[0];
          const seg = href.split('/').filter(Boolean)[0];
          if (seg) {
            return {
              path: seg,
              name: (link.textContent || "").trim() || seg
            };
          }
        }
        const m = (contextEl.textContent || "").match(/(.+?)\s+reposted/i);
        if (m && m[1].trim()) {
          const raw = m[1].trim();
          const seg = raw.split(/\s+/)[0].replace(/[^a-zA-Z0-9_-]/g, "");
          if (seg) return { path: seg, name: raw };
        }
      }
    }

    const timeEl = soundEl.querySelector('time.relativeTime');
    if (timeEl) {
      const link = timeEl.querySelector('a[href^="/"]');
      if (link) {
        const href = link.getAttribute('href').split('?')[0];
        const seg = href.split('/').filter(Boolean)[0];
        if (seg) {
          return {
            path: seg,
            name: (link.textContent || "").trim() || seg
          };
        }
      }
    }
    return null;
  }

  // --- SOUNDCLOUD FEED STREAMING HELPER ---
  let autoFeedTimer = null;
  let lastFeedItemCount = 0;
  let stagnantFeedCount = 0;

  function triggerSoundCloudAutoFeed() {
    if (!isSC || !isHidePlayed) return;
    if (pendingScTrackIds.size > 0) return;

    const soundList = document.querySelector('.soundList, .lazyLoadingList__list');
    if (!soundList) return;

    const currentCount = soundList.children.length;
    if (currentCount === lastFeedItemCount) {
      stagnantFeedCount++;
      if (stagnantFeedCount >= 4) return;
    } else {
      lastFeedItemCount = currentCount;
      stagnantFeedCount = 0;
    }

    const isLoading = document.querySelector('.loading, .lazyLoadingList__loading, .g-loading-more');
    if (isLoading) return;

    const visibleItems = soundList.querySelectorAll(
      '.soundList__item:not(.sc-played-track):not(.sc-blacklisted-track):not(.sc-user-blacklisted):not(.sc-duplicate-track):not(.sc-resolving)'
    );

    const rect = soundList.getBoundingClientRect();
    const bottomDist = rect.bottom - window.innerHeight;

    if (visibleItems.length < 6 || bottomDist < 900) {
      window.dispatchEvent(new Event('scroll'));
      window.scrollBy(0, 1);
      window.scrollBy(0, -1);
    }
  }

  function scheduleAutoFeed() {
    if (!isSC || !isHidePlayed) return;
    if (autoFeedTimer) return;
    autoFeedTimer = setTimeout(() => {
      autoFeedTimer = null;
      triggerSoundCloudAutoFeed();
    }, 300);
  }

  // --- DOM PROCESSING ---
  const blockItems = () => {
    if (isSC) {
      const playerLink = document.querySelector('.playbackSoundBadge__titleLink');
      const activeSong = normalizeUrl(playerLink?.getAttribute("href")) || lastDetectedSong;
      const seenTracks = new Set();

      document.querySelectorAll(".soundList__item").forEach(sound => {
        sound.querySelectorAll(".visualSound").forEach(el => el.classList.remove("visualSound"));

        const usernameEl = sound.querySelector(".soundTitle__usernameText");
        const username = usernameEl ? usernameEl.textContent.trim().toLowerCase() : "";
        if (username && USER_BLACKLIST.has(username)) {
          sound.classList.add("sc-user-blacklisted", "sc-blacklisted-track");
          sound.classList.remove("sc-played-track", "sc-currently-playing", "sc-session-played", "sc-duplicate-track", "sc-resolving");
          sound.dataset.scProcessed = "true";
          return;
        }
        sound.classList.remove("sc-user-blacklisted");

        const titleEl = sound.querySelector(".soundTitle__title");
        if (!titleEl) return;

        const songId = normalizeUrl(titleEl.getAttribute("href"));
        const tagEls = sound.querySelectorAll("a[href*='/tags/'] .sc-tagContent, .soundTitle__tag span");
        const tags = [...new Set(Array.from(tagEls).map(t => t.textContent.trim().toLowerCase()))].filter(t => t);

        if (songId) {
          if (seenTracks.has(songId)) {
            sound.classList.add("sc-duplicate-track");
            sound.classList.remove("sc-resolving");
            sound.dataset.scProcessed = "true";
            return;
          }
          seenTracks.add(songId);
        }
        sound.classList.remove("sc-duplicate-track");

        const timeEl = sound.querySelector("time.relativeTime");
        if (timeEl) {
          const relativeSpan = timeEl.querySelector('span[aria-hidden="true"]');
          const visuallyHiddenSpan = timeEl.querySelector('.sc-visuallyhidden');
          let displayTime = relativeSpan ? relativeSpan.textContent.trim() : timeEl.textContent.trim();

          let isRepost = false;
          if (visuallyHiddenSpan) {
            const text = visuallyHiddenSpan.textContent.trim();
            if (text.toLowerCase().includes('repost')) { displayTime = "Reposted " + displayTime; isRepost = true; }
            else if (text.toLowerCase().includes('posted')) displayTime = "Posted " + displayTime;
          }

          const reposter = isRepost ? getReposterInfo(sound) : null;
          const renderKey = `${displayTime}|${reposter ? reposter.path : ""}`;

          let floatingTimeEl = sound.querySelector(".sc-floating-time");
          if (!floatingTimeEl) {
            floatingTimeEl = document.createElement("div");
            floatingTimeEl.className = "sc-floating-time";
            sound.appendChild(floatingTimeEl);
          }

          if (floatingTimeEl.dataset.renderKey !== renderKey) {
            floatingTimeEl.dataset.renderKey = renderKey;
            floatingTimeEl.textContent = "";

            const timeDiv = document.createElement("div");
            timeDiv.textContent = displayTime;
            floatingTimeEl.appendChild(timeDiv);

            if (reposter) {
              const a = document.createElement("a");
              a.className = "sc-repost-link";
              a.href = `https://soundcloud.com/${reposter.path}`;
              a.target = "_blank";
              a.rel = "noopener noreferrer";
              a.textContent = `by ${reposter.name}`;
              floatingTimeEl.appendChild(a);
            }
          }
        }

        const subTracks = sound.querySelectorAll(".compactTrackList__item");
        let isPlaylistFullyPlayed = false;
        let hasPlayingSubtrack = false;

        if (subTracks.length > 0) {
          const playedSubtracks = Array.from(subTracks).filter(subTrack => {
            const subTitleEl = subTrack.querySelector(".trackItem__trackTitle");
            if (!subTitleEl) return false;
            const subSongId = normalizeUrl(subTitleEl.getAttribute("href"));
            if (activeSong && subSongId === activeSong) hasPlayingSubtrack = true;

            const subPlayed = isScTrackPlayed(subSongId, subTrack);
            subTrack.classList.toggle("sc-played-subtrack", subPlayed);
            return subPlayed;
          });
          if (playedSubtracks.length === subTracks.length) {
            isPlaylistFullyPlayed = true;
          }
        }

        const isPlayingItem = Boolean(
          (songId && songId === activeSong) ||
          hasPlayingSubtrack ||
          sound.querySelector(".sound.playing, .sc-button-pause")
        );
        if (isPlayingItem && songId) rememberSessionTrack(songId);

        const isBlacklisted = tags.some(t => blacklistedTags.includes(t));
        const isPlayed = !isBlacklisted && !isPlayingItem && (isScTrackPlayed(songId, sound) || isPlaylistFullyPlayed);
        const hasPendingSub = subTracks.length > 0 && Array.from(subTracks).some(st => {
          const subTitleEl = st.querySelector(".trackItem__trackTitle");
          const subId = normalizeUrl(subTitleEl?.getAttribute("href"));
          return subId && pendingScTrackIds.has(subId);
        });
        const isResolving = isHidePlayed && !isBlacklisted && !isPlayingItem && !isPlayed && !sessionPlayed.has(songId) &&
          (pendingScTrackIds.has(songId) || hasPendingSub);

        sound.classList.toggle("sc-blacklisted-track", isBlacklisted);
        sound.classList.toggle("sc-currently-playing", !isBlacklisted && isPlayingItem);
        sound.classList.toggle("sc-played-track", isPlayed);
        sound.classList.toggle("sc-session-played", isPlayed && sessionPlayed.has(songId));
        sound.classList.toggle("sc-resolving", isResolving);

        let panel = sound.querySelector(".sc-filter-panel");
        if (!panel) {
          panel = document.createElement("div");
          panel.className = "sc-filter-panel";
          sound.appendChild(panel);
        }

        const tagsState = tags.map(t => `${t}:${blacklistedTags.includes(t) ? 1 : 0}`).join('|');
        if (panel.dataset.tagsState !== tagsState) {
          panel.dataset.tagsState = tagsState;
          panel.textContent = "";
          tags.forEach(tag => {
            const isB = blacklistedTags.includes(tag);
            const btn = document.createElement("button");
            btn.type = "button";
            btn.className = `sc-tag-btn ${isB ? 'btn-unblacklist' : 'btn-blacklist'}`;
            btn.textContent = isB ? `Unblock #${tag}` : `Block #${tag}`;
            btn.onclick = (e) => { e.preventDefault(); e.stopPropagation(); toggleTag(tag); };
            panel.appendChild(btn);
          });
        }
        sound.dataset.scProcessed = "true";
      });

      if (isHidePlayed) {
        scheduleAutoFeed();
      }
    }

    if (isSpotify) {
      if (isSpotifyHidePlayed && !document.body.classList.contains("sp-hide-played")) {
        document.body.classList.add("sp-hide-played");
      }

      const contextMenu = document.querySelector('#context-menu ul[role="menu"], [data-testid="context-menu"] ul[role="menu"]');
      if (contextMenu) handleSpotifyContextMenu(contextMenu);

      const { titleEl: npTitleEl, artistEl: npArtistEl } = getNowPlayingElements();
      const rawNpTitle = npTitleEl ? npTitleEl.textContent.trim() : "";
      const rawNpArtist = npArtistEl ? npArtistEl.textContent.trim() : "";
      const cleanNpTitle = cleanStr(rawNpTitle);
      const cleanNpArtist = cleanStr(rawNpArtist);

      ensureNowPlayingDownloadButton(rawNpTitle, rawNpArtist);

      if (npTitleEl && npArtistEl) {
        const isPlayed = isSpotifyTrackPlayed(rawNpTitle, rawNpArtist);
        const npWidget = document.querySelector('[data-testid="now-playing-widget-v2"], [data-testid="now-playing-widget"], [data-testid="now-playing-bar"]');
        const existingNpBadge = npWidget ? npWidget.querySelector('.spotify-listened-badge.np-badge') : null;

        if (isPlayed) {
          if (!existingNpBadge) {
            const npLikeBtn = npWidget ? npWidget.querySelector('button[aria-label*="Liked Songs"], button[aria-label*="library"], button[aria-label*="Save"], button[aria-checked]') : null;
            const npLikeContainer = document.querySelector('.XbPvmnihs9RIqUSkVHjv') || (npLikeBtn ? npLikeBtn.parentElement : null);
            if (npLikeContainer) {
              npLikeContainer.style.display = 'inline-flex';
              npLikeContainer.style.alignItems = 'center';
              const b = document.createElement('span');
              b.className = 'spotify-listened-badge np-badge';
              b.textContent = 'LISTENED';
              npLikeContainer.appendChild(b);
            }
          }
        } else if (existingNpBadge) {
          existingNpBadge.remove();
        }
      } else {
        const existingNpBadge = document.querySelector('.spotify-listened-badge.np-badge');
        if (existingNpBadge) existingNpBadge.remove();
      }

      // ── Process Tracklist Rows ──
      document.querySelectorAll('[data-testid="tracklist-row"], [data-encore-id="listRow"]').forEach(row => {
        const trackInfo = getTrackInfoFromRow(row);

        if (trackInfo) {
          const isPlayed = isSpotifyTrackPlayed(trackInfo.title, trackInfo.artist);
          const isCurrentPlaying = Boolean(
            (cleanNpTitle && cleanStr(trackInfo.title) === cleanNpTitle &&
              (!cleanNpArtist || cleanStr(trackInfo.artist).includes(cleanNpArtist) || cleanNpArtist.includes(cleanStr(trackInfo.artist)))) ||
            row.querySelector('button[aria-label^="Pause"]') !== null
          );

          const rowKey = `${trackInfo.title}::${trackInfo.artist}`;
          const stateKey = `${rowKey}|${isPlayed}|${isCurrentPlaying}`;
          if (row.dataset.scState === stateKey && row.querySelector('.spotify-download-btn')) return;
          row.dataset.scState = stateKey;

          const existingBadge = row.querySelector('.spotify-listened-badge.tl-badge');
          const parentRow = row.closest('[role="row"]');

          if (isCurrentPlaying) {
            row.classList.add('spotify-currently-playing');
            if (parentRow) parentRow.classList.add('spotify-currently-playing');
          } else {
            row.classList.remove('spotify-currently-playing');
            if (parentRow) parentRow.classList.remove('spotify-currently-playing');
          }

          const releaseDate = getReleaseDateForRow(row);
          let dateBadge = row.querySelector('.spotify-release-date');

          if (releaseDate) {
            if (!dateBadge) {
              dateBadge = document.createElement('span');
              dateBadge.className = 'spotify-release-date';

              const likeBtn = row.querySelector(
                'button[aria-label*="Liked Songs"], button[aria-label*="library"], button[aria-label*="Save"], button.rFLncrzPHwpKJ7KnPap8, button[data-encore-id="buttonTertiary"][aria-checked]'
              );
              const durationEl = Array.from(row.querySelectorAll('div, span')).find(
                el => el.children.length === 0 && /^\d+:\d{2}$/.test(el.textContent.trim())
              );

              const anchor = (likeBtn ? (likeBtn.closest('button') || likeBtn) : null) || durationEl;
              if (anchor && anchor.parentElement) {
                anchor.parentElement.insertBefore(dateBadge, anchor);
              } else {
                const trailingDiv = row.querySelector('[data-testid="trailing"] > div, [data-testid="trailing"]');
                if (trailingDiv) {
                  trailingDiv.insertBefore(dateBadge, trailingDiv.firstChild);
                }
              }
            }
            if (dateBadge) {
              dateBadge.textContent = releaseDate;
            }
          } else if (dateBadge) {
            dateBadge.remove();
          }

          if (isPlayed) {
            row.classList.add('spotify-played-row');
            if (parentRow) parentRow.classList.add('spotify-played-row');

            if (!existingBadge) {
              const b = document.createElement('span');
              b.className = 'spotify-listened-badge tl-badge';
              b.textContent = 'LISTENED';

              const trailingDiv = row.querySelector('[data-testid="trailing"] > div, [data-testid="trailing"]');
              if (trailingDiv) {
                trailingDiv.style.display = 'flex';
                trailingDiv.style.alignItems = 'center';
                const btnContainer = trailingDiv.querySelector('.beJsSsArtt4VLkeEZ10I, button')?.parentElement;
                if (btnContainer && btnContainer.parentElement === trailingDiv) {
                  trailingDiv.insertBefore(b, btnContainer);
                } else {
                  trailingDiv.appendChild(b);
                }
              } else {
                const targetCol = row.querySelector('[role="gridcell"]:last-child') || row.querySelector('[aria-colindex="3"], [aria-colindex="4"], [aria-colindex="5"]');
                if (targetCol) {
                  targetCol.style.display = 'flex';
                  targetCol.style.alignItems = 'center';
                  targetCol.appendChild(b);
                }
              }
            }
          } else {
            row.classList.remove('spotify-played-row');
            if (parentRow) parentRow.classList.remove('spotify-played-row');
            if (existingBadge) existingBadge.remove();
          }

          const trackUrl = getTrackUrlFromRow(row);
          if (trackUrl) {
            trackUrlCache.set(`${cleanStr(trackInfo.title)}::${cleanStr(trackInfo.artist)}`, trackUrl);
            addDownloadButton(row, trackInfo, trackUrl);
          }
        }
      });

      // ── Process Shelves / "Latest releases" Cards ──
      document.querySelectorAll('[data-shelf="shelf"] [data-encore-id="box"], [data-testid="component-shelf"] [data-encore-id="box"], [data-shelf="shelf"] [data-encore-id="card"], [data-testid="component-shelf"] [data-encore-id="card"], [data-shelf="shelf"] div:has(> [class*="card__on-click"]), [data-testid="component-shelf"] div:has(> [class*="card__on-click"])').forEach(card => {
        const trackInfo = getTrackInfoFromCard(card);
        if (!trackInfo) return;

        const isPlayed = isSpotifyTrackPlayed(trackInfo.title, trackInfo.artist);
        const parentItem = card.closest('.YZsbtPPoVtHvmOK9tjxW, [data-testid="grid-container"] > div');

        const isCurrentPlaying = Boolean(
          (cleanNpTitle && cleanStr(trackInfo.title) === cleanNpTitle &&
            (!cleanNpArtist || cleanStr(trackInfo.artist).includes(cleanNpArtist) || cleanNpArtist.includes(cleanStr(trackInfo.artist)))) ||
          card.querySelector('button[data-testid="play-button"][aria-label^="Pause"]') !== null ||
          card.querySelector('.J80nCplSTCHJKRJJ1N2v') !== null
        );

        const cardKey = `${trackInfo.title}::${trackInfo.artist}`;
        const stateKey = `${cardKey}|${isPlayed}|${isCurrentPlaying}`;
        if (card.dataset.scState === stateKey && card.querySelector('.spotify-download-btn')) return;
        card.dataset.scState = stateKey;

        if (isCurrentPlaying) {
          card.classList.add('spotify-currently-playing');
          if (parentItem) parentItem.classList.add('spotify-currently-playing');
        } else {
          card.classList.remove('spotify-currently-playing');
          if (parentItem) parentItem.classList.remove('spotify-currently-playing');
        }

        const footerActions = card.querySelector('.buiXavLpWsxUDu7qnGhT') || card.querySelector('footer') || card;
        let cardBadge = card.querySelector('.spotify-listened-badge.card-badge');

        if (isPlayed) {
          card.classList.add('spotify-played-row');
          if (parentItem) parentItem.classList.add('spotify-played-row');

          if (!cardBadge && footerActions) {
            cardBadge = document.createElement('span');
            cardBadge.className = 'spotify-listened-badge card-badge';
            cardBadge.textContent = 'LISTENED';
            footerActions.insertBefore(cardBadge, footerActions.firstChild);
          }
        } else {
          card.classList.remove('spotify-played-row');
          if (parentItem) parentItem.classList.remove('spotify-played-row');
          if (cardBadge) cardBadge.remove();
        }

        addDownloadButtonToCard(card, trackInfo);
      });
    }
  };

  const triggerBlockItems = () => {
    if (blockItemsTimer) cancelAnimationFrame(blockItemsTimer);
    blockItemsTimer = requestAnimationFrame(blockItems);
  };

  // --- SOUNDCLOUD CONTROLS ---
  let isHidePlayed = false;
  const getHidePlayedDefault = () => location.pathname.startsWith('/discover') || location.pathname.startsWith('/feed');

  const updateHidePlayedUI = () => {
    if (isHidePlayed) {
      document.body.classList.add("sc-hide-played");
      scheduleAutoFeed();
    } else {
      document.body.classList.remove("sc-hide-played");
    }

    const btn = document.querySelector(".sc-toggle-played-btn");
    if (btn) {
      btn.classList.toggle("active", isHidePlayed);
      btn.textContent = isHidePlayed ? "Hide Played: ON" : "Hide Played: OFF";
    }
  };

  const syncHidePlayedState = () => {
    let stored = sessionStorage.getItem("sc_hide_played");
    if (stored !== null) isHidePlayed = stored === "true";
    else isHidePlayed = getHidePlayedDefault();
    updateHidePlayedUI();
  };

  if (isSC) {
    document.addEventListener("click", (e) => {
      const playBtn = e.target.closest(".soundList__item .sc-button-play, .soundList__item .playButton");
      if (!playBtn) return;
      const sound = playBtn.closest(".soundList__item");
      const titleEl = sound?.querySelector(".soundTitle__title");
      const songId = normalizeUrl(titleEl?.getAttribute("href"));
      if (songId) rememberSessionTrack(songId);
    }, true);

    unsafeWindow.addEventListener('message', (event) => {
      if (
        event.source === unsafeWindow &&
        event.data?.source === '__watchers_music_response' &&
        Array.isArray(event.data.response?.results)
      ) {
        for (const id of pendingScTrackIds) {
          resolvedScTrackIds.add(id);
        }
        pendingScTrackIds.clear();
        if (pendingTimeoutTimer) {
          clearTimeout(pendingTimeoutTimer);
          pendingTimeoutTimer = null;
        }
        triggerBlockItems();
      }
    });

    window.addEventListener('scroll', () => {
      stagnantFeedCount = 0;
    }, { passive: true });
  }

  const IGNORED_MUTATION_CLASSES = [
    'spotify-listened-badge',
    'spotify-download-btn',
    'spotify-release-date',
    'sc-floating-time',
    'sc-repost-link',
    'sc-filter-panel',
    'sc-tag-btn',
    'sc-toggle-played-btn',
    'sc-toggle-blocked-btn',
    'sp-toggle-hide-btn',
    'sc-429-overlay',
    'sc-resolving',
    'sc-played-track',
    'sc-blacklisted-track',
    'sc-currently-playing',
    'sc-session-played',
    'sc-duplicate-track'
  ];

  let observerDebounce = null;
  const observer = new MutationObserver((mutations) => {
    let hasRelevantNodes = false;
    for (let i = 0; i < mutations.length; i++) {
      const mutation = mutations[i];
      if (mutation.target && mutation.target.nodeType === 1 &&
        mutation.target.closest?.('.sc-filter-panel, .sc-floating-time, .commentPopover, .waveform')) {
        continue;
      }
      const added = mutation.addedNodes;
      for (let j = 0; j < added.length; j++) {
        const node = added[j];
        if (node.nodeType === 1) {
          const cl = node.classList;
          if (cl && IGNORED_MUTATION_CLASSES.some(cls => cl.contains(cls))) {
            continue;
          }
          hasRelevantNodes = true;
          break;
        }
      }
      if (hasRelevantNodes) break;
    }
    if (hasRelevantNodes) {
      if (isSC) {
        blockItems();
      } else {
        if (observerDebounce) clearTimeout(observerDebounce);
        observerDebounce = setTimeout(() => triggerBlockItems(), 100);
      }
    }
  });

  const observeBody = () => {
    if (document.body) {
      observer.observe(document.body, { childList: true, subtree: true });
    } else {
      window.addEventListener('DOMContentLoaded', () => {
        if (document.body) observer.observe(document.body, { childList: true, subtree: true });
      }, { once: true });
    }
  };
  observeBody();

  let currentPath = location.pathname;
  let spotifyCurrentTrackKey = null;
  let spotifyListenTime = 0;
  let lastTick = Date.now();

  setInterval(() => {
    const now = Date.now();
    const dt = now - lastTick;
    lastTick = now;

    if (isSC) {
      if (location.pathname !== currentPath) {
        currentPath = location.pathname;
        lastFeedItemCount = 0;
        stagnantFeedCount = 0;
        if (sessionStorage.getItem("sc_hide_played") === null) syncHidePlayedState();
      }

      const playerLink = document.querySelector('.playbackSoundBadge__titleLink');
      if (playerLink) {
        const songId = normalizeUrl(playerLink.getAttribute("href"));
        if (songId && songId !== lastDetectedSong) {
          lastDetectedSong = songId;
          rememberSessionTrack(songId);
          // Re-render for the new "currently playing" row even when this track
          // was already in the history.
          triggerBlockItems();

          recordPlayed(songId, now);
        }
      }
    }

    if (isSpotify) {
      const { titleEl: npTitleEl, artistEl: npArtistEl } = getNowPlayingElements();
      const playPauseBtn = document.querySelector('[data-testid="control-button-playpause"]');

      if (npTitleEl && npArtistEl) {
        const rawTitle = npTitleEl.textContent.trim();
        const rawArtist = npArtistEl.textContent.trim();
        const title = rawTitle.toLowerCase();
        const artist = rawArtist.toLowerCase();
        const key = `spotify:${title}::${artist}`;

        const isPlaying = playPauseBtn && playPauseBtn.getAttribute('aria-label') === 'Pause';

        if (spotifyCurrentTrackKey !== key) {
          spotifyCurrentTrackKey = key;
          spotifyListenTime = 0;
          triggerBlockItems();
        }

        if (isPlaying) {
          spotifyListenTime += dt;
          const shouldMarkAsListened = spotifyListenTime >= 3000 && !playedDb[key];
          if (shouldMarkAsListened && recordPlayed(key, now)) {
            triggerBlockItems();
          }
        }
      }
    }
  }, 150);

  const refreshTags = () => {
    void musicSync.refresh().then(result => {
      if (result.available && Array.isArray(result.tags)) blacklistedTags = result.tags;
      triggerBlockItems();
    });
  };

  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "hidden") {
      musicSync.flushSoon().catch(() => { });
    } else {
      refreshTags();
    }
  });
  window.addEventListener("beforeunload", () => {
    musicSync.flushSoon().catch(() => { });
  });
  window.addEventListener("focus", refreshTags);
  setInterval(() => {
    if (document.visibilityState === "visible") refreshTags();
  }, 30 * 60 * 1000);

  const initToggleButtons = () => {
    if (isSC) {
      const toggleBtn = document.createElement("button");
      toggleBtn.className = "sc-toggle-played-btn";
      toggleBtn.addEventListener("click", () => {
        isHidePlayed = !isHidePlayed;
        sessionStorage.setItem("sc_hide_played", isHidePlayed.toString());
        updateHidePlayedUI();
      });
      document.body.appendChild(toggleBtn);
      syncHidePlayedState();

      let hideBlocked = GM_getValue("sc_hide_blocked", true);
      if (hideBlocked) document.body.classList.add("sc-hide-blocked");

      const toggleBlockedBtn = document.createElement("button");
      toggleBlockedBtn.className = `sc-toggle-blocked-btn ${hideBlocked ? 'active' : ''}`;
      toggleBlockedBtn.textContent = hideBlocked ? "Hide Blocked: ON" : "Hide Blocked: OFF";
      toggleBlockedBtn.addEventListener("click", () => {
        hideBlocked = !hideBlocked;
        GM_setValue("sc_hide_blocked", hideBlocked);
        if (hideBlocked) {
          document.body.classList.add("sc-hide-blocked");
          toggleBlockedBtn.classList.add("active");
          toggleBlockedBtn.textContent = "Hide Blocked: ON";
        } else {
          document.body.classList.remove("sc-hide-blocked");
          toggleBlockedBtn.classList.remove("active");
          toggleBlockedBtn.textContent = "Hide Blocked: OFF";
        }
      });
      document.body.appendChild(toggleBlockedBtn);
    }

    if (isSpotify) {
      const toggleHideBtn = document.createElement("button");
      toggleHideBtn.className = `sp-toggle-hide-btn ${isSpotifyHidePlayed ? 'active' : ''}`;
      toggleHideBtn.textContent = isSpotifyHidePlayed ? "Hide Listened: ON" : "Hide Listened: OFF";
      toggleHideBtn.addEventListener("click", () => {
        toggleSpotifyHidePlayed();
      });
      document.body.appendChild(toggleHideBtn);
      updateSpotifyHidePlayedUI();
    }
  };

  if (document.body) initToggleButtons();
  else window.addEventListener("DOMContentLoaded", initToggleButtons);

  GM_addValueChangeListener('musicLocalRevision', (_key, _oldValue, newValue, remote) => {
    musicSync.onRevisionChange(_key, _oldValue, newValue, remote);
    if (remote) {
      resolvedScTrackIds.clear();
      pendingScTrackIds.clear();
      triggerBlockItems();
    }
  });

  GM_addValueChangeListener('blacklistedTags', (_key, _oldValue, newValue, remote) => {
    if (!remote || !Array.isArray(newValue)) return;
    blacklistedTags = newValue;
    triggerBlockItems();
  });

  GM_registerMenuCommand('Music history: status', () => {
    const current = musicSync.status();
    const status = current.status;
    alert([
      `Watchers: ${current.available ? 'connected' : 'unavailable'}`,
      `Local tracks: ${status?.played_count ?? 'unknown'}`,
      `Pending local records: ${status?.pending_count ?? 0}`,
      `Userscript outbox: ${current.pendingPlays} plays, ${current.pendingTags} tags`,
      `Local revision: ${current.revision ?? 'unknown'}`,
      `Error: ${current.error || 'none'}`
    ].join('\n'));
  });
  GM_registerMenuCommand('Music history: sync now', async () => {
    try {
      const result = await musicSync.syncNow();
      alert(`Published ${result.published} records. ${result.status.played_count} tracks are indexed locally.`);
    } catch (error) {
      alert(`Music sync failed: ${error?.message || error}`);
    }
  });

  void musicSync.initialize().then(result => {
    if (!GM_getValue(DEFAULT_TAGS_SEEDED_KEY, false)) {
      const existing = new Set(result.available && Array.isArray(result.tags) ? result.tags : blacklistedTags);
      for (const tag of DEFAULT_TAG_BLACKLIST) {
        if (!existing.has(tag)) {
          try {
            musicSync.setTag(tag, true);
            existing.add(tag);
          } catch (_) { }
        }
      }
      GM_setValue(DEFAULT_TAGS_SEEDED_KEY, true);
      blacklistedTags = [...existing];
      GM_setValue('blacklistedTags', blacklistedTags);
    } else if (result.available && Array.isArray(result.tags)) {
      blacklistedTags = result.tags;
    }
    triggerBlockItems();
  });
})();
