(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  const music = lib.music ??= {};
  function normalizeUrl(url) {
    if (!url) return "";
    let clean = String(url).split('?')[0].split('#')[0].replace(/^https?:\/\/[^/]+/i, '');
    if (clean.length > 1 && clean.endsWith('/')) clean = clean.slice(0, -1);
    return clean;
  }

  function cleanStr(s) {
    return (s || "")
      .toLowerCase()
      .replace(/[^a-z0-9]/g, " ")
      .replace(/\s+/g, " ")
      .trim();
  }

  // `getRevision` is the database's own change counter. The index keys off it
  // instead of the database object's identity, so an in-place merge (which the
  // sync engine does now) still invalidates it, and a re-read of the same store
  // does not.
  function createMatcher(getPlayedDb, getRevision = () => 0, remoteLookup = () => false) {
    function stripNoise(str) {
      return (str || "")
        .replace(/\b(official\s+video|official\s+audio|music\s+video|ncs\s+release|free\s+download|free\s+dl|out\s+now|premiere)\b/gi, "")
        .replace(/\s+/g, " ")
        .trim();
    }

    // Keyed by the raw database key, so an entry is indexed once and its key is
    // never copied into a second structure: the key itself is the map key.
    const spotifyByKey = new Map();
    const scByKey = new Map();
    const spotifyTitleMap = new Map();
    let indexedRevision = -1;
    let indexedDb = null;
    let indexedCount = 0;

    function indexKey(k) {
      if (k.startsWith("spotify:")) {
        const parts = k.slice(8).split("::");
        if (parts.length !== 2) return;
        const title = cleanStr(parts[0]);
        if (!title) return;
        const entry = { title, artists: parts[1].split(",").map(cleanStr).filter(Boolean) };
        spotifyByKey.set(k, entry);
        const bucket = spotifyTitleMap.get(title);
        if (bucket) bucket.push(entry);
        else spotifyTitleMap.set(title, [entry]);
      } else if (k.startsWith("/")) {
        const slugParts = k.split('?')[0].split('/').filter(Boolean);
        const trackSlug = cleanStr(slugParts[1] || "");
        if (trackSlug) {
          scByKey.set(k, { userSlug: cleanStr(slugParts[0] || ""), trackSlug });
        }
      }
    }

    // A merge only ever adds keys, and a new key lands at the end of the
    // insertion order, so the same object resumes after the last key indexed.
    // A replaced object is read from the start.
    function updateCrossIndex() {
      const revision = getRevision();
      if (revision === indexedRevision) return;

      const playedDb = getPlayedDb();
      const resumeFrom = playedDb === indexedDb ? indexedCount : 0;
      let seen = 0;
      for (const k in playedDb) {
        if (seen++ < resumeFrom) continue;
        indexKey(k);
      }

      indexedDb = playedDb;
      indexedCount = seen;
      indexedRevision = revision;
    }

    function isScTrackPlayed(songId, soundElement) {
      const playedDb = getPlayedDb();
      if (!songId) return false;
      if (playedDb[songId]) return true;

      updateCrossIndex();

      const slugParts = songId.split('?')[0].split('/').filter(Boolean);
      const userSlug = cleanStr(slugParts[0] || "");
      const trackSlug = cleanStr(slugParts[1] || "");

      const titleEl = soundElement ? soundElement.querySelector(".soundTitle__title, .trackItem__trackTitle") : null;
      const userEl = soundElement ? soundElement.querySelector(".soundTitle__username, .trackItem__username") : null;

      const cleanTitle = cleanStr(stripNoise(titleEl ? titleEl.textContent : ""));
      const cleanUser = cleanStr(userEl ? userEl.textContent : "");
      const combinedScText = `${cleanUser} ${userSlug} ${cleanTitle} ${trackSlug}`;

      const candidates = [
        ...(spotifyTitleMap.get(trackSlug) || []),
        ...(spotifyTitleMap.get(cleanTitle) || [])
      ];

      for (const sp of candidates) {
        if (sp.artists.length === 0 || sp.artists.some(a => combinedScText.includes(a))) {
          return true;
        }
      }

      for (const sp of spotifyByKey.values()) {
        if (sp.title.length >= 3) {
          const titleMatches = (trackSlug === sp.title) ||
            (cleanTitle === sp.title) ||
            cleanTitle.endsWith(" " + sp.title) ||
            trackSlug.endsWith(" " + sp.title);
          if (titleMatches) {
            if (sp.artists.length === 0 || sp.artists.some(a => combinedScText.includes(a))) {
              return true;
            }
          }
        }
      }

      return remoteLookup({
        kind: 'soundcloud',
        track_id: songId,
        title: titleEl ? titleEl.textContent.trim() : '',
        user: userEl ? userEl.textContent.trim() : ''
      });
    }

    function isSpotifyTrackPlayed(rawTitle, rawArtist) {
      const playedDb = getPlayedDb();
      const title = cleanStr(rawTitle);
      const artists = rawArtist.split(',').map(cleanStr).filter(Boolean);
      const directKey = `spotify:${rawTitle.trim().toLowerCase()}::${rawArtist.trim().toLowerCase()}`;

      if (playedDb[directKey]) return true;

      updateCrossIndex();

      const spCandidates = spotifyTitleMap.get(title) || [];
      for (const sp of spCandidates) {
        if (sp.artists.length === 0 || artists.length === 0 || sp.artists.some(a => artists.includes(a)) || artists.some(a => sp.artists.includes(a))) {
          return true;
        }
      }

      for (const sc of scByKey.values()) {
        const titleMatches = (sc.trackSlug === title) || sc.trackSlug.endsWith(" " + title);
        if (titleMatches) {
          if (artists.length === 0 || artists.some(a => sc.userSlug.includes(a) || sc.trackSlug.includes(a))) {
            return true;
          }
        }
      }

      return remoteLookup({ kind: 'spotify', title: rawTitle, artist: rawArtist });
    }
    return { isScTrackPlayed, isSpotifyTrackPlayed };
  }
  music.matcher = { createMatcher, cleanStr, normalizeUrl };
})();
