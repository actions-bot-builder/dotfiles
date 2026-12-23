(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  const music = lib.music ??= {};
  function getNowPlayingElements() {
    const titleEl = document.querySelector(
      '[data-testid="context-item-info-title"], ' +
      '[data-testid="now-playing-widget-v2"] [data-testid="context-item-link"], ' +
      '[data-testid="now-playing-widget"] [data-testid="context-item-link"], ' +
      '[data-testid="now-playing-bar"] [data-testid="context-item-link"]'
    );
    const artistEl = document.querySelector(
      '[data-testid="context-item-info-subtitles"], ' +
      '[data-testid="now-playing-widget-v2-byline"], ' +
      '[data-testid="now-playing-widget-v2"] [data-testid="now-playing-widget-v2-byline"], ' +
      '[data-testid="now-playing-bar"] [data-testid="now-playing-widget-v2-byline"]'
    );
    return { titleEl, artistEl };
  }

  function createSpotifyHelpers({ originalFetch, cleanStr, trackUrlCache }) {
    function getTrackInfoFromRow(row) {
      if (!row) return null;

      const titleEl = row.querySelector(
        '[data-testid="title"] [data-encore-id="listRowTitle"], [data-testid="title"] a, [data-encore-id="listRowTitle"], [data-testid="internal-track-link"] div, [aria-colindex="2"] div.standalone-ellipsis-one-line, [aria-colindex="2"] a'
      );

      const artistLinks = row.querySelectorAll(
        '[data-testid="subtitle"] a[href*="/artist/"], [data-encore-id="listRowSubtitle"] a[href*="/artist/"], [aria-colindex="2"] a[href*="/artist/"], a[href*="/artist/"]'
      );

      let artistText = "";
      if (artistLinks.length > 0) {
        artistText = Array.from(artistLinks).map(a => a.textContent.trim()).filter(Boolean).join(', ');
      } else {
        const artistEl = row.querySelector('[data-testid="subtitle"], [data-encore-id="listRowSubtitle"], [aria-colindex="2"] span.standalone-ellipsis-one-line');
        if (artistEl) artistText = artistEl.textContent.trim();
      }

      const titleText = titleEl ? titleEl.textContent.trim() : "";
      if (titleText && artistText) {
        return { artist: artistText, title: titleText };
      }
      return null;
    }

    function getTrackInfoFromCard(card) {
      if (!card) return null;

      const titleEl = card.querySelector(
        'header h2[data-encore-id="text"], header a[href*="/album/"] h2, h2[data-encore-id="text"], header h2, [id^="card-title-"], [data-encore-id="cardTitle"]'
      );
      const titleText = titleEl ? titleEl.textContent.trim() : "";

      const artistLinks = card.querySelectorAll('header a[href*="/artist/"], a[href*="/artist/"]');
      let artistText = "";
      if (artistLinks.length > 0) {
        artistText = Array.from(artistLinks).map(a => a.textContent.trim()).filter(Boolean).join(', ');
      } else {
        const subEl = card.querySelector('.EnqYLTN9mgYMUREALKJT, .pGWtQzUppZgD_MA6nghl, [id^="card-subtitle-"], [data-encore-id="cardSubtitle"]');
        if (subEl) {
          const clone = subEl.cloneNode(true);
          clone.querySelectorAll('.IT293LmT7u1NWgpnye6O').forEach(e => e.remove());
          artistText = clone.textContent.trim();
        }
      }

      if (titleText && artistText) {
        return { title: titleText, artist: artistText };
      }

      const playBtn = card.querySelector('button[data-testid="play-button"]');
      if (playBtn) {
        const label = playBtn.getAttribute('aria-label') || '';
        const m = label.match(/(?:Play|Pause)\s+(.+?)\s+by\s+(.+)/i);
        if (m && m[1] && m[2]) {
          return { title: m[1].trim(), artist: m[2].trim() };
        }
      }

      return null;
    }

    function getTrackInfoFromNowPlaying() {
      const { titleEl: npTitleEl, artistEl: npArtistEl } = getNowPlayingElements();
      if (npTitleEl && npArtistEl) {
        return {
          artist: npArtistEl.textContent.trim(),
          title: npTitleEl.textContent.trim()
        };
      }
      return null;
    }

    function getTrackUrlFromRow(row) {
      if (!row) return null;

      const internalLink = row.querySelector('[data-testid="internal-track-link"]');
      if (internalLink) {
        const href = internalLink.getAttribute("href");
        if (href && href.includes("/track/")) {
          const clean = href.split("?")[0];
          return clean.startsWith("/") ? "https://open.spotify.com" + clean : clean;
        }
      }

      const anchors = row.querySelectorAll('a[href*="/track/"]');
      for (const a of anchors) {
        const href = a.getAttribute("href");
        if (href && href.includes("/track/")) {
          const clean = href.split("?")[0];
          return clean.startsWith("/") ? "https://open.spotify.com" + clean : clean;
        }
      }

      const uriEl = row.hasAttribute("data-uri") ? row : row.querySelector("[data-uri]");
      const uri = uriEl ? uriEl.getAttribute("data-uri") : null;
      if (uri && uri.startsWith("spotify:track:")) {
        return "https://open.spotify.com/track/" + uri.slice("spotify:track:".length);
      }

      return null;
    }

    function findTrackUrlInReactFiber(rootEl) {
      if (!rootEl) return null;
      const rawEl = rootEl.wrappedJSObject || rootEl;
      let fiberKey = null;
      try {
        fiberKey = Object.keys(rawEl).find(
          k => k.startsWith('__reactFiber$') || k.startsWith('__reactInternalInstance$')
        );
      } catch (_) { return null; }
      if (!fiberKey) return null;

      const visited = new Set();
      function scanObj(obj, depth) {
        if (!obj || depth > 3) return null;
        if (typeof obj === 'string') {
          const m = obj.match(/spotify:track:([a-zA-Z0-9]{22})/);
          return m ? 'https://open.spotify.com/track/' + m[1] : null;
        }
        if (typeof obj !== 'object' || visited.has(obj)) return null;
        if (obj instanceof Node || obj instanceof Window) return null;
        visited.add(obj);
        if (Array.isArray(obj)) {
          for (let i = 0; i < Math.min(obj.length, 15); i++) {
            const res = scanObj(obj[i], depth + 1);
            if (res) return res;
          }
          return null;
        }
        let keys;
        try { keys = Object.keys(obj); } catch (_) { return null; }
        for (let i = 0; i < Math.min(keys.length, 30); i++) {
          const k = keys[i];
          if (k.startsWith('_') || k === 'children' || k === 'ref') continue;
          try {
            const res = scanObj(obj[k], depth + 1);
            if (res) return res;
          } catch (_) { }
        }
        return null;
      }

      let fiber = rawEl[fiberKey];
      for (let steps = 0; fiber && steps < 12; steps++) {
        try {
          const res = scanObj(fiber.memoizedProps, 0);
          if (res) return res;
        } catch (_) { }
        fiber = fiber.return;
      }
      return null;
    }

    async function resolveAlbumTrackUrl(albumId, targetTitle) {
      if (!albumId) return null;
      try {
        const resp = await originalFetch(`https://open.spotify.com/embed/album/${albumId}`, {
          credentials: 'omit'
        });
        if (resp.ok) {
          const html = await resp.text();
          const m = html.match(/<script id="__NEXT_DATA__" type="application\/json">([\s\S]*?)<\/script>/);
          if (m) {
            const data = JSON.parse(m[1]);
            const targetClean = cleanStr(targetTitle);
            let matchedUrl = null;
            const visited = new Set();

            const findInEntity = (node) => {
              if (!node || typeof node !== 'object' || matchedUrl || visited.has(node)) return;
              visited.add(node);
              if (Array.isArray(node)) {
                for (const item of node) findInEntity(item);
                return;
              }
              if (typeof node.uri === 'string' && node.uri.startsWith('spotify:track:')) {
                const candidateTitle = cleanStr(node.title || node.name || '');
                if (!targetClean || candidateTitle === targetClean || !matchedUrl) {
                  matchedUrl = 'https://open.spotify.com/track/' + node.uri.slice('spotify:track:'.length);
                  if (candidateTitle === targetClean) return;
                }
              }
              for (const k of Object.keys(node)) findInEntity(node[k]);
            };

            findInEntity(data);
            return matchedUrl;
          }
        }
      } catch (err) {
        console.warn('[SpotifyDL] Embed album lookup failed:', err);
      }
      return null;
    }

    async function resolveCurrentTrackUrl(trackInfo) {
      if (!trackInfo) return null;

      const npBar = document.querySelector(
        '[data-testid="now-playing-bar"], [data-testid="now-playing-widget-v2"], [data-testid="now-playing-widget"]'
      );

      if (npBar) {
        const trackLink = npBar.querySelector('a[href*="/track/"]');
        if (trackLink) {
          const clean = trackLink.getAttribute('href').split('?')[0];
          return clean.startsWith('/') ? 'https://open.spotify.com' + clean : clean;
        }
        const allLinks = npBar.querySelectorAll('a[href]');
        for (const a of allLinks) {
          const m = (a.getAttribute('href') || '').match(/spotify:track:([a-zA-Z0-9]+)/);
          if (m) return 'https://open.spotify.com/track/' + m[1];
        }
        const uriEl = npBar.querySelector('[data-uri*="spotify:track:"]');
        if (uriEl) {
          const m = uriEl.getAttribute('data-uri').match(/spotify:track:([a-zA-Z0-9]+)/);
          if (m) return 'https://open.spotify.com/track/' + m[1];
        }
      }

      const activeRow = document.querySelector('[data-testid="tracklist-row"].spotify-currently-playing, [data-encore-id="listRow"].spotify-currently-playing');
      if (activeRow) {
        const rowUrl = getTrackUrlFromRow(activeRow);
        if (rowUrl) return rowUrl;
      }

      const cacheKey = `${cleanStr(trackInfo.title)}::${cleanStr(trackInfo.artist)}`;
      if (trackUrlCache.has(cacheKey)) {
        return trackUrlCache.get(cacheKey);
      }

      const { titleEl } = getNowPlayingElements();
      const fiberUrl =
        findTrackUrlInReactFiber(document.querySelector('[data-testid="now-playing-widget-v2"]')) ||
        findTrackUrlInReactFiber(document.querySelector('[data-testid="now-playing-widget"]')) ||
        findTrackUrlInReactFiber(titleEl);
      if (fiberUrl) {
        trackUrlCache.set(cacheKey, fiberUrl);
        return fiberUrl;
      }

      const href = titleEl ? (titleEl.getAttribute('href') || '') : '';
      const albumMatch = href.match(/\/album\/([a-zA-Z0-9]+)/);
      if (albumMatch) {
        const resolved = await resolveAlbumTrackUrl(albumMatch[1], trackInfo.title);
        if (resolved) {
          trackUrlCache.set(cacheKey, resolved);
          return resolved;
        }
      }

      return null;
    }

    function getReleaseDateForRow(row) {
      if (!row) return "";
      let direct = row.querySelector('[data-testid="release-date"]');
      if (direct && direct.textContent.trim()) return direct.textContent.trim();

      const trackList = row.closest('[data-testid="track-list"]') || row.closest('[role="grid"]');
      if (trackList) {
        let prev = trackList.previousElementSibling;
        while (prev) {
          let dateEl = prev.querySelector('[data-testid="release-date"]') || (prev.matches?.('[data-testid="release-date"]') ? prev : null);
          if (dateEl && dateEl.textContent.trim()) return dateEl.textContent.trim();
          prev = prev.previousElementSibling;
        }

        let parent = trackList.parentElement;
        for (let i = 0; i < 4 && parent && parent !== document.body; i++) {
          let dateEl = parent.querySelector('[data-testid="release-date"]');
          if (dateEl && dateEl.textContent.trim()) return dateEl.textContent.trim();

          let parentPrev = parent.previousElementSibling;
          while (parentPrev) {
            dateEl = parentPrev.querySelector('[data-testid="release-date"]') || (parentPrev.matches?.('[data-testid="release-date"]') ? parentPrev : null);
            if (dateEl && dateEl.textContent.trim()) return dateEl.textContent.trim();
            parentPrev = parentPrev.previousElementSibling;
          }
          if (parent.tagName === 'MAIN' || parent.getAttribute('data-testid') === 'content-feed') break;
          parent = parent.parentElement;
        }
      }
      return "";
    }
    return { getTrackInfoFromRow, getTrackInfoFromCard, getTrackInfoFromNowPlaying, getTrackUrlFromRow, findTrackUrlInReactFiber, resolveAlbumTrackUrl, resolveCurrentTrackUrl, getReleaseDateForRow };
  }
  music.spotify = { getNowPlayingElements, createSpotifyHelpers };
})();
