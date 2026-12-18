// NAME: Watchers Music History
// AUTHOR: CommonUI contributors
// DESCRIPTION: Back up Spotify listening history to the local Watchers database and compact Spotify lists.
(() => {
  "use strict";

  // <watchers-music shared library>
// Shared Watchers music client.
//
// This file is the single source of truth for the Watchers music protocol used
// by the Spotify extension, the Watchers Discovery custom app and the
// userscripts in this folder. Keep it dependency-free and free of top-level
// side effects: it is concatenated into single-file userscripts and vendored
// into the Spicetify bundles (`make -C watchers spotify-libs`).
var WatchersMusic = (() => {
  "use strict";

  const DEFAULT_URL = "http://127.0.0.1:8788/api/music";
  const PROTOCOL_VERSION = 1;
  const MATCH_BATCH_SIZE = 300;
  const OUTBOX_LIMIT = 10_000;

  function text(value) {
    return String(value ?? "").trim();
  }

  // Canonical play key shared with the Rust side: spotify:<title>::<artist>.
  function trackKey(name, artist) {
    return `spotify:${text(name).toLowerCase()}::${text(artist).toLowerCase()}`;
  }

  // Integer local calendar day; both ends of a local day map to one value.
  function localDay(timestamp) {
    const date = new Date(timestamp);
    return Math.floor(Date.UTC(date.getFullYear(), date.getMonth(), date.getDate()) / 86_400_000);
  }

  function requestId(prefix = "watchers") {
    return `${prefix}-${Date.now()}-${Math.random().toString(36).slice(2, 10)}`;
  }

  function chunk(values, size = MATCH_BATCH_SIZE) {
    const batches = [];
    const limit = Math.max(1, Number(size) || MATCH_BATCH_SIZE);
    for (let index = 0; index < values.length; index += limit) batches.push(values.slice(index, index + limit));
    return batches;
  }

  function matchRecord(entry, id) {
    return {
      request_id: id,
      kind: "spotify",
      title: text(entry?.title),
      artist: text(entry?.artist)
    };
  }

  function statusSummary(status = {}) {
    return `${status.played_count || 0} listened tracks · ${status.pending_count || 0} pending`;
  }

  // fetchImpl must behave like fetch: (url, init) => { ok, status, json(), text() }.
  function createClient({ url = DEFAULT_URL, fetchImpl, timeoutMs = 15_000 } = {}) {
    if (typeof fetchImpl !== "function") throw new Error("createClient needs a fetch implementation.");

    async function request(action, payload = {}) {
      const body = JSON.stringify({ action, payload });
      let response;
      try {
        response = await fetchImpl(url, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          cache: "no-store",
          body,
          timeoutMs
        });
      } catch (error) {
        throw new Error(`Watchers is unreachable: ${error?.message || error}`);
      }

      let data;
      try {
        data = await response.json();
      } catch (_error) {
        throw new Error(`Watchers returned invalid JSON (${response.status}).`);
      }
      if (!response.ok || data?.success !== true) {
        throw new Error(data?.error || `Watchers returned HTTP ${response.status}.`);
      }
      if (data.version !== undefined && data.version !== PROTOCOL_VERSION) {
        throw new Error(`Watchers protocol ${data.version} is not supported (expected ${PROTOCOL_VERSION}).`);
      }
      return data;
    }

    return { request, url };
  }

  // Bounded localStorage-backed queue. Records are deduplicated by track id and
  // keep the earliest day, matching the Rust importer.
  function createOutbox({ storage, key, limit = OUTBOX_LIMIT } = {}) {
    if (!storage || !key) throw new Error("createOutbox needs storage and key.");

    function read() {
      try {
        const records = JSON.parse(storage.getItem(key) || "[]");
        return Array.isArray(records) ? records : [];
      } catch (_error) {
        return [];
      }
    }

    function write(records) {
      const bounded = (Array.isArray(records) ? records : []).slice(-limit);
      try {
        storage.setItem(key, JSON.stringify(bounded));
      } catch (_error) {}
      return bounded;
    }

    function add(record) {
      const trackId = text(record?.track_id);
      const day = Number(record?.day);
      if (!trackId || !Number.isSafeInteger(day) || day <= 0) {
        throw new Error("Invalid music history record.");
      }
      const records = read();
      const existing = records.find(item => item.track_id === trackId);
      if (existing) existing.day = Math.min(existing.day, day);
      else records.push({ request_id: text(record.request_id) || requestId("play"), track_id: trackId, day });
      return write(records);
    }

    function acknowledge(acks) {
      const accepted = acks instanceof Set ? acks : new Set(Array.isArray(acks) ? acks : []);
      return write(read().filter(record => !accepted.has(record.request_id)));
    }

    return { read, write, add, acknowledge, size: () => read().length };
  }

  // Matches entries by title/artist and returns a boolean[] aligned with the
  // input, batching the requests so the payload stays bounded.
  async function matchEntries(entries, request, { batchSize = MATCH_BATCH_SIZE, prefix = "match" } = {}) {
    const list = Array.isArray(entries) ? entries : [];
    const played = [];
    let offset = 0;

    for (const batch of chunk(list, batchSize)) {
      const records = batch.map((entry, index) => matchRecord(entry, requestId(`${prefix}-${offset + index}`)));
      const response = await request("match", { version: PROTOCOL_VERSION, records });
      const results = new Map((response.results || []).map(result => [result.request_id, result.played === true]));
      for (const record of records) played.push(results.get(record.request_id) === true);
      offset += batch.length;
    }

    return played;
  }

  return {
    DEFAULT_URL,
    MATCH_BATCH_SIZE,
    OUTBOX_LIMIT,
    PROTOCOL_VERSION,
    chunk,
    createClient,
    createOutbox,
    localDay,
    matchEntries,
    requestId,
    statusSummary,
    trackKey
  };
})();
  // </watchers-music shared library>

  const OUTBOX_KEY = "watchers.spotify.music.outbox.v1";
  const REVISION_KEY = "watchers.spotify.music.revision";
  const LISTEN_THRESHOLD_MS = 3_000;
  const ROW_SELECTOR =
    '[data-testid="tracklist-row"], [data-encore-id="listRow"], [role="row"]';
  const NOW_PLAYING_SELECTOR =
    '[data-testid="now-playing-widget-v2"], [data-testid="now-playing-widget"], .main-nowPlayingWidget-nowPlaying';
  const NOW_PLAYING_BADGE_CLASS = "watchers-now-playing-badge";

  const styleText = `
    [data-testid="track-list"] [role="row"]:has([role="columnheader"]),
    [data-testid="track-list"] [role="columnheader"],
    .main-trackList-trackList [role="row"]:has([role="columnheader"]),
    .main-trackList-trackList [role="columnheader"] {
      display: none !important;
      height: 0 !important;
      margin: 0 !important;
      padding: 0 !important;
      visibility: hidden !important;
      pointer-events: none !important;
    }

    [data-testid="track-list"],
    .main-trackList-trackList {
      margin: 0 !important;
      padding: 0 !important;
      min-height: 0 !important;
      border: none !important;
    }

    /* Only real tracklist markup is compacted. The library panel and the queue
       also use role=row/listRow, and shrinking those breaks their layout. */
    [data-testid="tracklist-row"] {
      box-sizing: border-box !important;
      min-height: 38px !important;
      height: 38px !important;
      max-height: 38px !important;
      margin-block: 0 !important;
      padding-block: 0 !important;
      border: 0 !important;
      cursor: pointer !important;
    }

    [data-testid="tracklist-row"] img,
    .main-trackList-trackList [role="row"] img {
      width: 30px !important;
      height: 30px !important;
      min-width: 30px !important;
      min-height: 30px !important;
      object-fit: cover !important;
      border-radius: 3px !important;
    }

    /* Native tracklists in desktop client (albums, playlists, and discography list view) */
    .main-trackList-trackListRow {
      box-sizing: border-box !important;
      height: 36px !important;
      min-height: 36px !important;
      padding-top: 0 !important;
      padding-bottom: 0 !important;
      cursor: pointer !important;
    }

    .main-trackList-trackListRow:has(.main-trackList-rowSubTitle) {
      height: 44px !important;
      min-height: 44px !important;
    }

    [role="row"]:has(.main-trackList-trackListRow) {
      height: auto !important;
      min-height: 0 !important;
      max-height: none !important;
    }

    /* Native artist discography: hide release headers as in the userscript.
       Identify release metadata structurally instead of using hashed classes. */
    html.watchers-native-discography div:has(> .main-entityHeader-metaData > [data-testid="release-date"]):has(> span > a[href^="/album/"]) {
      display: none !important;
    }

    html.watchers-native-discography div:has(> div > .main-entityHeader-metaData > [data-testid="release-date"]):has(> div > span > a[href^="/album/"]):not(:has(.main-trackList-trackListRow)) {
      display: none !important;
    }

    html.watchers-native-discography .kdahCpbiM6gtj2bDkdBy {
      height: auto !important;
      min-height: 0 !important;
      max-height: none !important;
      margin-block: 0 !important;
      padding-block: 0 !important;
      contain-intrinsic-height: none !important;
    }

    /* Match Spotify's virtualized row allocation: 224px / 4 tracks. */
    html.watchers-native-discography .kdahCpbiM6gtj2bDkdBy .main-trackList-trackListRow,
    html.watchers-native-discography .kdahCpbiM6gtj2bDkdBy [role="row"]:has(> .main-trackList-trackListRow) {
      box-sizing: border-box !important;
      height: 56px !important;
      min-height: 56px !important;
      max-height: 56px !important;
      border: none !important;
      margin-block: 0 !important;
      padding-block: 0 !important;
    }

    html.watchers-native-discography .kdahCpbiM6gtj2bDkdBy .main-trackList-trackListRow [role="gridcell"] {
      border: none !important;
      margin-block: 0 !important;
      padding-block: 0 !important;
    }

    html.watchers-native-discography .kdahCpbiM6gtj2bDkdBy :is(.main-trackList-trackListHeader, [role="row"]:has([role="columnheader"])) {
      display: none !important;
    }

    /* Horizontal carousels */
    [data-shelf="shelf"] {
      min-height: 0 !important;
      margin-bottom: 8px !important;
    }

    [data-shelf="shelf"] [data-testid="grid-container"] {
      display: flex !important;
      flex-direction: column !important;
      grid-template-columns: none !important;
      gap: 2px !important;
      width: 100% !important;
      max-width: 100% !important;
      margin: 0 !important;
      padding: 0 !important;
    }

    [data-shelf="shelf"] [data-testid="grid-container"] > div {
      width: 100% !important;
      max-width: 100% !important;
      height: auto !important;
      min-height: 0 !important;
      margin: 0 !important;
      padding: 0 !important;
      display: block !important;
    }

    [data-shelf="shelf"] [data-encore-id="box"] {
      display: flex !important;
      flex-direction: row !important;
      align-items: center !important;
      justify-content: space-between !important;
      box-sizing: border-box !important;
      width: 100% !important;
      height: 46px !important;
      min-height: 46px !important;
      max-height: 46px !important;
      margin: 0 !important;
      padding: 0 10px !important;
      border-radius: 4px !important;
      background: transparent !important;
      overflow: hidden !important;
    }

    [data-shelf="shelf"] [data-encore-id="box"] > header {
      position: static !important;
      display: flex !important;
      flex-direction: row !important;
      align-items: center !important;
      flex: 1 1 auto !important;
      min-width: 0 !important;
      height: 100% !important;
      margin: 0 !important;
      padding: 0 !important;
      background: transparent !important;
      opacity: 1 !important;
      overflow: hidden !important;
    }

    [data-shelf="shelf"] [data-encore-id="box"] [data-testid="card-image"] {
      width: 34px !important;
      height: 34px !important;
      min-width: 34px !important;
      min-height: 34px !important;
      margin-right: 10px !important;
      object-fit: cover !important;
      border-radius: 3px !important;
    }

    [data-shelf="shelf"] [data-encore-id="box"] [id^="card-title-"] {
      overflow: hidden !important;
      text-overflow: ellipsis !important;
      white-space: nowrap !important;
    }

    .spotify-played-row,
    .spotify-played-row:hover,
    [data-watchers-played="1"] {
      background-color: #24311b !important;
      box-shadow: inset 3px 0 0 #a4e139 !important;
    }
    /* Native playlist/album tracklists paint their background on the inner row. */
    [data-watchers-played="1"] .main-trackList-trackListRow {
      background-color: #24311b !important;
      box-shadow: inset 3px 0 0 #a4e139 !important;
    }
    .spotify-currently-playing,
    .spotify-played-row.spotify-currently-playing {
      background-color: rgba(255, 215, 0, 0.22) !important;
    }
    .watchers-now-playing-badge {
      display: none;
      flex: 0 0 auto;
      align-self: center;
      margin-left: 8px;
      padding: 0 6px;
      border-radius: 3px;
      background: rgba(164, 225, 57, 0.18);
      color: #a4e139;
      font-size: 9px;
      font-weight: 700;
      letter-spacing: 0.4px;
      line-height: 16px;
      vertical-align: middle;
      white-space: nowrap;
    }

    .watchers-now-playing-badge.watchers-now-playing-badge--visible {
      display: inline-flex;
      align-items: center;
    }

    /* Place LISTENED tag on the track title line so single-line tracks in discography list view format properly */
    [data-watchers-played="1"] .main-trackList-rowTitle::after,
    [data-watchers-played="1"] [id^="listrow-title-"]::after {
      content: "LISTENED";
      display: inline-block;
      margin-left: 8px;
      padding: 0 5px;
      border-radius: 3px;
      background: rgba(164, 225, 57, 0.18);
      color: #a4e139;
      font-size: 9px;
      font-weight: 700;
      letter-spacing: 0.4px;
      line-height: 14px;
      vertical-align: 1px;
      white-space: nowrap;
    }
  `;

  function syncDiscographyRoute(location) {
    const pathname = location?.pathname || "";
    document.documentElement.classList.toggle(
      "watchers-native-discography",
      /^\/artist\/[^/]+\/discography(?:\/|$)/.test(pathname),
    );
  }

  function installStyle() {
    if (document.getElementById("watchers-spotify-style")) return;
    const style = document.createElement("style");
    style.id = "watchers-spotify-style";
    style.textContent = styleText;
    (document.head || document.documentElement).appendChild(style);
  }

  const outbox = WatchersMusic.createOutbox({
    storage: localStorage,
    key: OUTBOX_KEY,
  });

  const client = WatchersMusic.createClient({
    fetchImpl: (url, options) => fetch(url, options),
  });

  function musicRequest(action, payload = {}) {
    return client.request(action, payload);
  }

  let syncPromise = null;
  async function syncOutbox() {
    if (syncPromise) return syncPromise;
    syncPromise = (async () => {
      let published = 0;
      while (true) {
        const pending = outbox.read();
        if (!pending.length) break;
        const batch = pending.slice(0, 500);
        const result = await musicRequest("records", {
          version: 1,
          records: batch,
        });
        const acknowledged = new Set(
          Array.isArray(result.acks) ? result.acks : [],
        );
        if (!acknowledged.size) break;
        outbox.acknowledge(acknowledged);
        published += acknowledged.size;
      }
      if (published) {
        // The play is on the server now, so every cached match is stale. The
        // storage event only fires in other documents, so publish locally too.
        historyCache.clear();
        publishHistoryChange();
        scheduleHistoryScan();
      }
      return published;
    })().finally(() => {
      syncPromise = null;
    });
    return syncPromise;
  }

  function trackKey(track) {
    return `${String(track.name).toLowerCase()}::${String(track.artist).toLowerCase()}`;
  }

  // A recorded play must show up immediately: waiting for the next server match
  // (or a client restart) left the row unmarked while the track kept playing.
  function markPlayedLocally(track) {
    const key = trackKey(track);
    historyCache.set(key, { played: true });
    for (const row of document.querySelectorAll(ROW_SELECTOR)) {
      const candidate = rowCandidate(row);
      if (candidate?.key === key) setRowPlayed(row, true);
    }
    syncNowPlayingBadge();
  }

  // Custom apps and other listeners in this document cannot observe the
  // localStorage write, so announce the new revision explicitly.
  function publishHistoryChange() {
    try {
      localStorage.setItem(REVISION_KEY, String(Date.now()));
    } catch (_error) {}
    try {
      window.dispatchEvent(new CustomEvent("watchers-music-changed"));
    } catch (_error) {}
  }

  function enqueuePlay(track) {
    outbox.add({
      track_id: WatchersMusic.trackKey(track.name, track.artist),
      day: WatchersMusic.localDay(Date.now()),
    });
    markPlayedLocally(track);
    void syncOutbox().catch(reportUnavailable);
  }

  let lastUnavailableLog = 0;
  function reportUnavailable(error) {
    const now = Date.now();
    if (now - lastUnavailableLog < 60_000) return;
    lastUnavailableLog = now;
    console.warn(
      "[Watchers music] Local history sync is queued until Watchers is available:",
      error,
    );
  }

  function trackFromPlayer() {
    const item = Spicetify.Player.data?.item;
    if (
      !item ||
      typeof item.uri !== "string" ||
      !item.uri.startsWith("spotify:track:")
    )
      return null;
    const name = String(item.name || item.title || "").trim();
    const artists = Array.isArray(item.artists)
      ? item.artists.map((artist) => artist?.name).filter(Boolean)
      : [];
    const artist = artists.join(", ").trim();
    if (!name || !artist) return null;
    return { uri: item.uri, name, artist };
  }

  let current = null;
  let listenTimer = null;
  function updatePlaybackClock() {
    syncNowPlayingBadge();
    clearTimeout(listenTimer);
    listenTimer = null;
    const track = trackFromPlayer();
    if (!track) {
      current = null;
      return;
    }
    if (current?.uri !== track.uri) {
      current = {
        ...track,
        listenedMs: 0,
        playingSince: null,
        recorded: false,
      };
    }

    const now = performance.now();
    if (!Spicetify.Player.isPlaying()) {
      if (current.playingSince !== null) {
        current.listenedMs += now - current.playingSince;
        current.playingSince = null;
      }
      return;
    }
    if (current.playingSince === null) current.playingSince = now;
    if (current.recorded) return;

    const elapsed = current.listenedMs + now - current.playingSince;
    if (elapsed >= LISTEN_THRESHOLD_MS) {
      current.recorded = true;
      enqueuePlay(current);
      return;
    }
    listenTimer = setTimeout(
      updatePlaybackClock,
      LISTEN_THRESHOLD_MS - elapsed + 10,
    );
  }

  const historyCache = new Map();
  let scanTimer = null;
  let scanInProgress = false;
  let scanAgain = false;

  function cleanText(value) {
    return String(value || "")
      .replace(/\s+/g, " ")
      .trim();
  }

  // Rows come in two shapes: the sidebar/library rows identify themselves through
  // aria-labelledby ids (listrow-title-…spotify:track:…), while native playlist and
  // album tracklists render `.main-trackList-*` markup without any listrow ids.
  function rowUri(row) {
    const labels = `${row.getAttribute("aria-labelledby") || ""} ${row.getAttribute("aria-describedby") || ""}`;
    const match = /spotify:track:[A-Za-z0-9]+/.exec(labels);
    return match ? match[0] : null;
  }

  function nativeTitleOf(row) {
    return cleanText(
      row.querySelector(".main-trackList-rowTitle")?.textContent,
    );
  }

  function rowCandidate(row) {
    const nativeTitle = nativeTitleOf(row);
    const uri = rowUri(row);
    // Tracklists always carry either native markup or a spotify:track: uri; the
    // sidebar's playlist rows carry neither and must not be matched as tracks.
    if (!nativeTitle && !uri) return null;
    const title =
      nativeTitle ||
      cleanText(row.querySelector('[id^="listrow-title-"]')?.textContent) ||
      cleanText(row.querySelector('a[href*="/track/"]')?.textContent);
    const subtitle =
      cleanText(row.querySelector('[id^="listrow-subtitle-"]')?.textContent) ||
      cleanText(
        row.querySelector(".main-trackList-rowSubTitle")?.textContent,
      ) ||
      Array.from(row.querySelectorAll('a[href*="/artist/"]'))
        .map((link) => cleanText(link.textContent))
        .join(", ");
    // The subtitle is "Artist A, Artist B • Album [• Year]": keep the artist segment.
    let artist = [
      ...new Set(
        subtitle
          .split("•")[0]
          .split(",")
          .map((value) => value.trim())
          .filter(Boolean),
      ),
    ].join(", ");
    if (!artist) {
      // In discography/album views, single-artist tracks omit the subtitle.
      // Fall back to the artist page header or section title.
      const pageArtist =
        cleanText(document.querySelector('h1[data-testid="hero__pageTitle"], [data-testid="artist-page"] h1, [data-testid="entityTitle"] h1')?.textContent) ||
        cleanText(row.closest('[data-testid="track-list"], section')?.parentElement?.querySelector('a[href*="/artist/"]')?.textContent);
      if (pageArtist) artist = pageArtist;
    }
    if (!title || !artist) return null;
    return {
      row,
      uri,
      title,
      artist,
      key: `${title.toLowerCase()}::${artist.toLowerCase()}`,
    };
  }

  function setRowPlayed(row, played) {
    if (!row.isConnected) return;
    row.classList.toggle("spotify-played-row", played);
    if (played) row.setAttribute("data-watchers-played", "1");
    else row.removeAttribute("data-watchers-played");
  }

  function nowPlayingBadge(widget) {
    let badge = widget.querySelector(`.${NOW_PLAYING_BADGE_CLASS}`);
    if (!badge) {
      badge = document.createElement("span");
      badge.className = NOW_PLAYING_BADGE_CLASS;
      badge.textContent = "LISTENED";
      const actions = widget.querySelector(
        ".main-nowPlayingWidget-actionButtonWrapper",
      );
      if (actions && actions.parentNode === widget)
        widget.insertBefore(badge, actions);
      else widget.appendChild(badge);
    }
    return badge;
  }

  // The playback bar shows the current track rather than a tracklist row, so it
  // gets its own inline tag next to the title/artist block.
  function setNowPlayingPlayed(played) {
    const widget = document.querySelector(NOW_PLAYING_SELECTOR);
    if (!widget) return;
    const badge = nowPlayingBadge(widget);
    badge.classList.toggle(
      `${NOW_PLAYING_BADGE_CLASS}--visible`,
      played === true,
    );
    if (played) widget.setAttribute("data-watchers-now-playing", "1");
    else widget.removeAttribute("data-watchers-now-playing");
  }

  let nowPlayingKey = null;
  function syncNowPlayingBadge() {
    const track = trackFromPlayer();
    if (!track) {
      nowPlayingKey = null;
      setNowPlayingPlayed(false);
      return;
    }
    const key = trackKey(track);
    const changed = key !== nowPlayingKey;
    nowPlayingKey = key;
    const cached = historyCache.get(key);
    if (cached) {
      setNowPlayingPlayed(cached.played === true);
      return;
    }
    setNowPlayingPlayed(false);
    if (changed) scheduleHistoryScan();
  }

  async function scanHistory() {
    if (scanInProgress) {
      scanAgain = true;
      return;
    }
    scanInProgress = true;
    try {
      const candidates = [];
      const rows = Array.from(document.querySelectorAll(ROW_SELECTOR));
      for (const row of rows) {
        const candidate = rowCandidate(row);
        if (!candidate) continue;
        if (row.querySelector('button[aria-label^="Pause"]')) {
          row.classList.add("spotify-currently-playing");
        } else {
          row.classList.remove("spotify-currently-playing");
        }
        const cached = historyCache.get(candidate.key);
        if (cached) {
          setRowPlayed(row, cached.played);
        } else {
          candidates.push(candidate);
        }
      }

      // The playback bar has no row to scan, so it is matched like one unless
      // the same track is already matched through a tracklist row.
      const nowPlaying = trackFromPlayer();
      const currentKey = nowPlaying ? trackKey(nowPlaying) : null;
      if (
        nowPlaying &&
        !historyCache.has(currentKey) &&
        !candidates.some((candidate) => candidate.key === currentKey)
      ) {
        candidates.push({
          row: null,
          key: currentKey,
          title: nowPlaying.name,
          artist: nowPlaying.artist,
        });
      }

      if (candidates.length) {
        const played = await WatchersMusic.matchEntries(
          candidates.map((candidate) => ({
            title: candidate.title,
            artist: candidate.artist,
          })),
          musicRequest,
          { prefix: "spotify-row" },
        );
        candidates.forEach((candidate, index) => {
          historyCache.set(candidate.key, { played: played[index] });
          if (candidate.row) setRowPlayed(candidate.row, played[index]);
        });
      }

      if (currentKey)
        setNowPlayingPlayed(historyCache.get(currentKey)?.played === true);
      while (historyCache.size > 2_000) {
        historyCache.delete(historyCache.keys().next().value);
      }
    } catch (error) {
      reportUnavailable(error);
    } finally {
      scanInProgress = false;
      if (scanAgain) {
        scanAgain = false;
        scheduleHistoryScan();
      }
    }
  }

  function scheduleHistoryScan() {
    clearTimeout(scanTimer);
    scanTimer = setTimeout(() => {
      void scanHistory();
    }, 180);
  }

  // <watchers-discovery bundle>
  const discoveryIcon = "<!-- SPDX-FileCopyrightText: 2026 CommonUI contributors\n     SPDX-License-Identifier: Apache-2.0 -->\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"32\" height=\"32\" viewBox=\"0 0 32 32\">\n  <circle cx=\"16\" cy=\"16\" r=\"13\" fill=\"#273646\"/>\n  <path d=\"M13 21V10l9-2v11\" fill=\"none\" stroke=\"#f5f7fa\" stroke-linecap=\"round\" stroke-linejoin=\"round\" stroke-width=\"2.5\"/>\n  <circle cx=\"11\" cy=\"21\" r=\"2.5\" fill=\"#f5f7fa\"/>\n  <circle cx=\"19\" cy=\"19\" r=\"2.5\" fill=\"#f5f7fa\"/>\n</svg>";
  const discoveryStyle = [
    "[data-watchers-discovery-fallback] button {",
    "  width: 64px !important;",
    "  height: 64px !important;",
    "}",
    "",
    "[data-watchers-discovery-fallback] svg {",
    "  width: 36px !important;",
    "  height: 36px !important;",
    "}",
    "",
    ".watchers-discovery-active {",
    "  position: relative;",
    "}",
    "",
    ".watchers-discovery-active > :not(#watchers-discovery-pane) {",
    "  display: none !important;",
    "}",
    "",
    "#watchers-discovery-pane {",
    "  position: absolute;",
    "  inset: 0;",
    "  overflow: auto;",
    "  overscroll-behavior: contain;",
    "  background: var(--spice-main, #181818);",
    "  color: var(--spice-text, #f7f7f7);",
    "  border-radius: 8px;",
    "}",
    "",
    "#watchers-discovery-pane .wd-pane-close {",
    "  display: block;",
    "  margin: 12px 12px 0 auto;",
    "}",
    "",
    ".watchers-discovery {",
    "  box-sizing: border-box;",
    "  container-type: inline-size;",
    "  max-width: 1440px;",
    "  margin: 0 auto;",
    "  padding: 28px clamp(18px, 3vw, 44px) 48px;",
    "  color: var(--spice-text, #f7f7f7);",
    "}",
    "",
    ".watchers-discovery * {",
    "  box-sizing: border-box;",
    "}",
    "",
    ".wd-header {",
    "  display: flex;",
    "  align-items: flex-start;",
    "  justify-content: space-between;",
    "  gap: 24px;",
    "  margin-bottom: 24px;",
    "}",
    "",
    ".wd-eyebrow {",
    "  margin: 0 0 8px;",
    "  color: var(--spice-button, #1ed760);",
    "  font-size: 11px;",
    "  font-weight: 800;",
    "  letter-spacing: 1.2px;",
    "}",
    "",
    ".wd-header h1 {",
    "  margin: 0;",
    "  font-size: clamp(24px, 3vw, 36px);",
    "  letter-spacing: -0.5px;",
    "}",
    ".wd-subtitle {",
    "  margin: 7px 0 0;",
    "  color: var(--spice-subtext, #a7a7a7);",
    "  font-size: 14px;",
    "}",
    "",
    ".wd-header-status {",
    "  display: flex;",
    "  flex-wrap: wrap;",
    "  align-items: center;",
    "  justify-content: flex-end;",
    "  gap: 8px;",
    "}",
    "",
    ".wd-watchers-status,",
    ".wd-network-requests {",
    "  display: inline-flex;",
    "  align-items: center;",
    "  gap: 8px;",
    "  padding: 8px 11px;",
    "  border: 1px solid var(--spice-button-disabled, #383838);",
    "  border-radius: 999px;",
    "  color: var(--spice-subtext, #b3b3b3);",
    "  font-size: 12px;",
    "  white-space: nowrap;",
    "}",
    ".wd-watchers-status {",
    "  max-width: 260px;",
    "}",
    ".wd-network-requests {",
    "  color: var(--spice-text, #f7f7f7);",
    "}",
    "",
    ".wd-status-dot {",
    "  width: 7px;",
    "  height: 7px;",
    "  border-radius: 50%;",
    "  background: #1ed760;",
    "}",
    ".wd-status-dot.offline {",
    "  background: #e85d5d;",
    "}",
    "",
    ".wd-tabs {",
    "  display: flex;",
    "  flex-wrap: wrap;",
    "  gap: 6px;",
    "  border-bottom: 1px solid var(--spice-button-disabled, #333);",
    "}",
    ".wd-tab {",
    "  padding: 10px 14px;",
    "  border: 0;",
    "  border-bottom: 2px solid transparent;",
    "  background: transparent;",
    "  color: var(--spice-subtext, #aaa);",
    "  cursor: pointer;",
    "  font-size: 13px;",
    "  font-weight: 700;",
    "}",
    ".wd-tab:hover,",
    ".wd-tab.active {",
    "  color: var(--spice-text, #fff);",
    "}",
    ".wd-tab.active {",
    "  border-bottom-color: var(--spice-button, #1ed760);",
    "}",
    "",
    ".wd-toolbar,",
    ".wd-search {",
    "  display: flex;",
    "  align-items: center;",
    "  gap: 12px;",
    "  min-height: 68px;",
    "  padding: 12px 0;",
    "}",
    ".wd-toolbar-copy {",
    "  display: flex;",
    "  flex: 1;",
    "  flex-direction: column;",
    "  gap: 4px;",
    "}",
    ".wd-toolbar-copy strong {",
    "  font-size: 14px;",
    "}",
    ".wd-toolbar-copy span,",
    ".wd-list-heading span {",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 12px;",
    "}",
    ".wd-select-label {",
    "  display: inline-flex;",
    "  align-items: center;",
    "  gap: 8px;",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 12px;",
    "}",
    ".wd-select-label select {",
    "  padding: 7px 26px 7px 9px;",
    "  border: 1px solid var(--spice-button-disabled, #444);",
    "  border-radius: 5px;",
    "  background: var(--spice-main, #181818);",
    "  color: var(--spice-text, #fff);",
    "}",
    "",
    ".wd-search-field {",
    "  position: relative;",
    "  flex: 1;",
    "  min-width: 100px;",
    "}",
    ".wd-search-field input {",
    "  width: 100%;",
    "}",
    ".wd-suggest {",
    "  position: absolute;",
    "  z-index: 20;",
    "  top: calc(100% + 4px);",
    "  right: 0;",
    "  left: 0;",
    "  max-height: 320px;",
    "  overflow-y: auto;",
    "  padding: 4px;",
    "  border: 1px solid var(--spice-button-disabled, #3a3a3a);",
    "  border-radius: 8px;",
    "  background: var(--spice-card, #222);",
    "  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.45);",
    "}",
    ".wd-suggest-item {",
    "  display: flex;",
    "  align-items: center;",
    "  width: 100%;",
    "  gap: 10px;",
    "  padding: 6px 8px;",
    "  border: 0;",
    "  border-radius: 5px;",
    "  background: transparent;",
    "  color: inherit;",
    "  text-align: left;",
    "  cursor: pointer;",
    "}",
    ".wd-suggest-item:hover {",
    "  background: rgba(255, 255, 255, 0.09);",
    "}",
    ".wd-suggest-item img {",
    "  width: 28px;",
    "  height: 28px;",
    "  flex: 0 0 28px;",
    "  border-radius: 3px;",
    "  object-fit: cover;",
    "  background: #333;",
    "}",
    ".wd-suggest-copy {",
    "  display: flex;",
    "  min-width: 0;",
    "  flex-direction: column;",
    "  gap: 2px;",
    "}",
    ".wd-suggest-copy strong,",
    ".wd-suggest-copy small {",
    "  overflow: hidden;",
    "  text-overflow: ellipsis;",
    "  white-space: nowrap;",
    "}",
    ".wd-suggest-copy strong {",
    "  font-size: 13px;",
    "}",
    ".wd-suggest-copy small {",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 11px;",
    "}",
    ".wd-suggest-empty {",
    "  margin: 0;",
    "  padding: 8px 10px;",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 12px;",
    "}",
    "",
    ".wd-search input {",
    "  flex: 1;",
    "  min-width: 100px;",
    "  padding: 10px 13px;",
    "  border: 1px solid var(--spice-button-disabled, #444);",
    "  border-radius: 6px;",
    "  outline: none;",
    "  background: var(--spice-main, #181818);",
    "  color: var(--spice-text, #fff);",
    "}",
    ".wd-search input:focus {",
    "  border-color: var(--spice-button, #1ed760);",
    "}",
    "",
    ".wd-button {",
    "  flex: 0 0 auto;",
    "  padding: 9px 14px;",
    "  border: 1px solid var(--spice-button-disabled, #484848);",
    "  border-radius: 999px;",
    "  background: transparent;",
    "  color: var(--spice-text, #fff);",
    "  cursor: pointer;",
    "  font-size: 12px;",
    "  font-weight: 700;",
    "}",
    ".wd-button:hover:not(:disabled) {",
    "  background: rgba(255, 255, 255, 0.09);",
    "}",
    ".wd-button.primary {",
    "  border-color: var(--spice-button, #1ed760);",
    "  background: var(--spice-button, #1ed760);",
    "  color: #111;",
    "}",
    ".wd-button:disabled {",
    "  cursor: default;",
    "  opacity: 0.5;",
    "}",
    "",
    ".wd-feedback {",
    "  min-height: 25px;",
    "}",
    ".wd-feedback p {",
    "  margin: 0 0 8px;",
    "}",
    ".wd-muted {",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 12px;",
    "}",
    ".wd-error {",
    "  color: #ff7777;",
    "  font-size: 13px;",
    "}",
    "",
    ".wd-search-results {",
    "  margin: 8px 0 22px;",
    "}",
    ".wd-section-heading {",
    "  padding: 7px 10px;",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 12px;",
    "}",
    ".wd-search-result {",
    "  display: flex;",
    "  align-items: center;",
    "  width: 100%;",
    "  gap: 11px;",
    "  padding: 6px 10px;",
    "  border: 0;",
    "  border-radius: 4px;",
    "  background: transparent;",
    "  color: inherit;",
    "  text-align: left;",
    "  cursor: pointer;",
    "}",
    ".wd-search-result:hover {",
    "  background: rgba(255, 255, 255, 0.08);",
    "}",
    ".wd-search-result img {",
    "  width: 32px;",
    "  height: 32px;",
    "  flex: 0 0 32px;",
    "  border-radius: 3px;",
    "  object-fit: cover;",
    "  background: #333;",
    "}",
    ".wd-search-result-copy {",
    "  display: flex;",
    "  min-width: 0;",
    "  flex: 1;",
    "  flex-direction: column;",
    "  gap: 3px;",
    "}",
    ".wd-search-result-copy strong,",
    ".wd-search-result-copy small {",
    "  overflow: hidden;",
    "  text-overflow: ellipsis;",
    "  white-space: nowrap;",
    "}",
    ".wd-search-result-copy strong {",
    "  font-size: 13px;",
    "  font-weight: 600;",
    "}",
    ".wd-search-result-copy small {",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 11px;",
    "}",
    ".wd-search-arrow {",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 20px;",
    "}",
    ".wd-selected {",
    "  display: flex;",
    "  gap: 7px;",
    "  margin: 2px 0 8px;",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 12px;",
    "}",
    ".wd-selected strong {",
    "  overflow: hidden;",
    "  color: var(--spice-text, #fff);",
    "  text-overflow: ellipsis;",
    "  white-space: nowrap;",
    "}",
    "",
    ".wd-list-heading {",
    "  display: flex;",
    "  align-items: center;",
    "  justify-content: space-between;",
    "  min-height: 43px;",
    "  padding: 0 10px;",
    "  border-bottom: 1px solid var(--spice-button-disabled, #333);",
    "}",
    ".wd-list-heading > div {",
    "  display: flex;",
    "  flex-direction: column;",
    "  gap: 3px;",
    "}",
    ".wd-list-heading strong {",
    "  font-size: 13px;",
    "}",
    ".wd-toggle {",
    "  display: inline-flex;",
    "  align-items: center;",
    "  gap: 7px;",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 12px;",
    "  cursor: pointer;",
    "}",
    ".wd-toggle input {",
    "  accent-color: var(--spice-button, #1ed760);",
    "}",
    ".wd-count {",
    "  color: var(--spice-text, #fff);",
    "  font-variant-numeric: tabular-nums;",
    "}",
    ".wd-rows {",
    "  padding-top: 3px;",
    "}",
    ".watchers-discovery .wd-row.wd-current-track .wd-row-main strong,",
    ".watchers-discovery .wd-row.wd-current-track .wd-play {",
    "  color: var(--spice-button, #1ed760);",
    "}",
    "",
    ".watchers-discovery .wd-play:disabled {",
    "  opacity: 0.4;",
    "  cursor: not-allowed;",
    "}",
    "",
    ".wd-row {",
    "  display: grid;",
    "  grid-template-columns: 25px 32px minmax(140px, 1fr) minmax(120px, 28%) auto 44px;",
    "  align-items: center;",
    "  gap: 10px;",
    "  min-height: 39px;",
    "  padding: 3px 10px;",
    "  border-radius: 4px;",
    "  color: var(--spice-text, #fff);",
    "}",
    ".wd-row:hover {",
    "  background: rgba(255, 255, 255, 0.07);",
    "}",
    ".wd-row.listened {",
    "  background: rgba(164, 225, 57, 0.09);",
    "  color: #c3ccbb;",
    "}",
    ".wd-play {",
    "  width: 23px;",
    "  height: 23px;",
    "  border: 0;",
    "  border-radius: 50%;",
    "  background: transparent;",
    "  color: var(--spice-subtext, #aaa);",
    "  cursor: pointer;",
    "  font-size: 11px;",
    "}",
    ".wd-row:hover .wd-play {",
    "  color: var(--spice-text, #fff);",
    "}",
    ".wd-cover {",
    "  width: 30px;",
    "  height: 30px;",
    "  border-radius: 3px;",
    "  object-fit: cover;",
    "  background: #333;",
    "}",
    ".wd-row-main {",
    "  display: flex;",
    "  min-width: 0;",
    "  flex-direction: column;",
    "  gap: 3px;",
    "}",
    ".wd-row-main strong,",
    ".wd-row-main span {",
    "  overflow: hidden;",
    "  text-overflow: ellipsis;",
    "  white-space: nowrap;",
    "}",
    ".wd-row-main strong {",
    "  font-size: 15px;",
    "  font-weight: 600;",
    "}",
    ".wd-row-main span {",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 13px;",
    "}",
    ".wd-row-meta {",
    "  overflow: hidden;",
    "  color: var(--spice-subtext, #999);",
    "  font-size: 11px;",
    "  text-overflow: ellipsis;",
    "  white-space: nowrap;",
    "}",
    ".wd-listened-badge {",
    "  color: #a4e139;",
    "  font-size: 10px;",
    "  font-weight: 800;",
    "  letter-spacing: 0.3px;",
    "}",
    ".wd-open {",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 11px;",
    "  text-align: right;",
    "  text-decoration: none;",
    "}",
    ".wd-open:hover {",
    "  color: var(--spice-text, #fff);",
    "  text-decoration: underline;",
    "}",
    ".wd-empty,",
    ".wd-empty-state {",
    "  padding: 28px 12px;",
    "  color: var(--spice-subtext, #aaa);",
    "  font-size: 13px;",
    "  text-align: center;",
    "}",
    ".wd-empty-state {",
    "  display: flex;",
    "  flex-direction: column;",
    "  gap: 7px;",
    "}",
    ".wd-empty-state strong {",
    "  color: var(--spice-text, #ddd);",
    "}",
    ".wd-load-more {",
    "  display: block;",
    "  margin: 16px auto;",
    "}",
    "",
    "@container (max-width: 700px) {",
    "  .wd-header {",
    "    flex-wrap: wrap;",
    "    gap: 12px;",
    "  }",
    "  .wd-toolbar {",
    "    align-items: flex-start;",
    "    flex-wrap: wrap;",
    "  }",
    "  .wd-toolbar-copy {",
    "    flex-basis: 100%;",
    "  }",
    "  .wd-row {",
    "    grid-template-columns: 25px 30px minmax(90px, 1fr) auto;",
    "    gap: 7px;",
    "  }",
    "  .wd-row-meta {",
    "    display: none;",
    "  }",
    "  .wd-listened-badge {",
    "    display: none;",
    "  }",
    "  .wd-open {",
    "    grid-column: 4;",
    "    grid-row: 1;",
    "  }",
    "}",
    "",
  ].join("\n");
  function createDiscoveryView(Spicetify) {
    var WatchersDiscoveryApi = (() => {
      "use strict";

      // Desktop Spotify tokens are rate limited to a hard 429 on api.spotify.com, so
      // every lookup goes through the systems the client itself uses: pathfinder
      // GraphQL (search, artist overview), LibraryAPI (followed artists) and
      // PlaylistAPI (radio playlists).
      const PATHFINDER_API = "https://api-partner.spotify.com/pathfinder/v1/query";
      const ARTIST_CACHE_KEY = "watchers.spotify.artist-cache.v1";
      const ARTIST_CACHE_TTL_MS = 6 * 60 * 60 * 1_000;
      const MAX_ARTIST_CACHE_ENTRIES = 600;
      // Keep each cache well below the shared localStorage quota so one cache
      // cannot make the other (or the extension outbox) fail to persist.
      const MAX_ARTIST_CACHE_BYTES = 1_200_000;
      const ALBUM_CACHE_KEY = "watchers.spotify.album-cache.v2";
      const MAX_ALBUM_CACHE_ENTRIES = 800;
      const MAX_ALBUM_CACHE_BYTES = 500_000;
      const ALBUM_TRACKS_PAGE = 100;
      const MAX_FOLLOWED_ARTISTS = 1_000;
      // "Artists" filter id in the client's Your Library view.
      const FOLLOWED_ARTISTS_FILTER = "1";
      const PAGE_SIZE = 50;
      const LIBRARY_PAGE_CONCURRENCY = 4;
      const ARTIST_LOOKUP_CONCURRENCY = 8;
      const ALBUM_TRACKS_CONCURRENCY = 6;
      const MAX_RADIO_TRACKS = 100;
      const RELEASE_GROUPS = ["albums", "singles", "compilations"];
      let ongoingNetworkRequests = 0;
      const networkRequestListeners = new Set();

      function publishNetworkRequestCount() {
        for (const listener of networkRequestListeners) listener(ongoingNetworkRequests);
      }

      async function trackNetworkRequest(request) {
        ongoingNetworkRequests += 1;
        publishNetworkRequestCount();
        try {
          return await request();
        } finally {
          ongoingNetworkRequests -= 1;
          publishNetworkRequestCount();
        }
      }

      function subscribeNetworkRequests(listener) {
        if (typeof listener !== "function") return () => {};
        networkRequestListeners.add(listener);
        listener(ongoingNetworkRequests);
        return () => networkRequestListeners.delete(listener);
      }

      function spicetify() {
        const root = window.Spicetify || window.top?.Spicetify;
        if (!root?.Platform) throw new Error("Spicetify's Spotify API is not ready.");
        return root;
      }

      function accessToken() {
        const token = spicetify().Platform.AuthorizationAPI?.getState?.()?.token?.accessToken;
        if (typeof token !== "string" || !token) throw new Error("Spotify session token is unavailable.");
        return token;
      }

      function delay(milliseconds) {
        return new Promise(resolve => setTimeout(resolve, milliseconds));
      }

      async function graphql(operation, variables) {
        const definition = spicetify().GraphQL?.Definitions?.[operation];
        if (!definition?.sha256Hash) {
          throw new Error(`Spotify GraphQL operation ${operation} is unavailable; update Spicetify.`);
        }
        const url = `${PATHFINDER_API}?operationName=${operation}`
          + `&variables=${encodeURIComponent(JSON.stringify(variables))}`
          + `&extensions=${encodeURIComponent(JSON.stringify({ persistedQuery: { version: 1, sha256Hash: definition.sha256Hash } }))}`;

        for (let attempt = 0; attempt < 2; attempt++) {
          const { response, body } = await trackNetworkRequest(async () => {
            const response = await fetch(url, {
              headers: { Authorization: `Bearer ${accessToken()}` },
              cache: "no-store"
            });
            return { response, body: await response.text() };
          });
          if (response.status === 429 && attempt === 0) {
            const retryAfter = Number(response.headers?.get?.("retry-after")) || 2;
            await delay(Math.min(retryAfter, 10) * 1_000);
            continue;
          }
          let data;
          try {
            data = JSON.parse(body);
          } catch (_error) {
            throw new Error(`Spotify GraphQL ${operation} returned invalid JSON (${response.status}).`);
          }
          if (!response.ok) throw new Error(`Spotify GraphQL ${operation} failed (HTTP ${response.status}).`);
          if (data?.errors?.length) {
            throw new Error(data.errors.map(error => error?.message).filter(Boolean).join("; ")
              || `Spotify GraphQL ${operation} failed.`);
          }
          return data?.data || {};
        }
        throw new Error(`Spotify GraphQL ${operation} is rate limited.`);
      }

      function imageUrl(value) {
        if (typeof value !== "string" || !value) return "";
        if (value.startsWith("spotify:image:")) return `https://i.scdn.co/image/${value.slice("spotify:image:".length)}`;
        return value;
      }

      function imageList(sources) {
        return (Array.isArray(sources) ? sources : [])
          .map(source => ({ url: imageUrl(source?.url), width: source?.width || 0, height: source?.height || 0 }))
          .filter(image => image.url)
          .sort((a, b) => b.width - a.width);
      }

      // localStorage caches are loaded once and written in batches. Reading and
      // rewriting the whole JSON blob for every artist/album was quadratic and
      // could exceed the storage quota, leaving the cache permanently unsaved.
      function createCache(key, maxEntries, maxBytes) {
        let entries = null;
        let dirty = false;

        function readStored() {
          try {
            const value = JSON.parse(localStorage.getItem(key) || "{}");
            return value && typeof value === "object" && !Array.isArray(value) ? value : {};
          } catch (_error) {
            return {};
          }
        }

        function current() {
          entries ??= readStored();
          return entries;
        }

        function get(id) {
          return current()[id];
        }

        function set(id, value) {
          current()[id] = value;
          dirty = true;
        }

        function flush() {
          if (!dirty) return;
          // Merge entries written by another document since this cache loaded.
          const merged = { ...current() };
          for (const [id, value] of Object.entries(readStored())) {
            if (!merged[id] || (Number(value?.at) || 0) > (Number(merged[id]?.at) || 0)) {
              merged[id] = value;
            }
          }
          entries = merged;
          const sorted = Object.entries(merged)
            .filter(([, value]) => value && typeof value === "object")
            .map(([id, value]) => {
              let serialized = "";
              try { serialized = JSON.stringify(value); } catch (_error) {}
              return [id, value, serialized.length + id.length + 6];
            })
            .filter(([, , size]) => size > 6)
            .sort((a, b) => (Number(b[1]?.at) || 0) - (Number(a[1]?.at) || 0));

          let budget = maxBytes;
          for (let attempt = 0; attempt < 5; attempt++) {
            const kept = {};
            let bytes = 2;
            let count = 0;
            for (const [id, value, size] of sorted) {
              if (count >= maxEntries) break;
              if (bytes + size > budget) continue;
              kept[id] = value;
              bytes += size;
              count += 1;
            }
            try {
              localStorage.setItem(key, JSON.stringify(kept));
              entries = kept;
              dirty = false;
              return;
            } catch (_error) {
              budget = Math.floor(budget / 2);
            }
          }
          // Keep the in-memory cache even if storage is full; a later write can
          // retry instead of discarding work already done in this session.
          dirty = false;
        }

        return { get, set, flush };
      }

      const artistCache = createCache(ARTIST_CACHE_KEY, MAX_ARTIST_CACHE_ENTRIES, MAX_ARTIST_CACHE_BYTES);
      const albumCache = createCache(ALBUM_CACHE_KEY, MAX_ALBUM_CACHE_ENTRIES, MAX_ALBUM_CACHE_BYTES);
      const artistReleaseRequests = new Map();
      const albumTrackRequests = new Map();

      // WatchersMusic is vendored from userscripts/libs/watchers-music.js by
      // `make -C watchers spotify-libs` and shared with the extension.
      let watchersClient = null;

      function watchersRequest(action, payload = {}) {
        watchersClient ??= WatchersMusic.createClient({ fetchImpl: (url, options) => fetch(url, options) });
        return trackNetworkRequest(() => watchersClient.request(action, payload));
      }

      function normalizeArtistItem(item) {
        if (item?.type !== "artist" || typeof item.uri !== "string") return null;
        return {
          id: item.uri.split(":").pop(),
          uri: item.uri,
          name: item.name || "",
          images: imageList(item.images)
        };
      }

      async function followedArtists() {
        const library = spicetify().Platform.LibraryAPI;
        if (!library?.getContents) throw new Error("Spotify's library API is unavailable; update Spicetify.");

        const fetchPage = offset => trackNetworkRequest(() => library.getContents({
          filters: [FOLLOWED_ARTISTS_FILTER],
          limit: PAGE_SIZE,
          offset
        }));

        const first = await fetchPage(0);
        const firstItems = Array.isArray(first?.items) ? first.items : [];
        if (!firstItems.length) return { artists: [], truncated: false };

        const reportedTotal = Number(first?.totalLength ?? first?.total);
        const limit = Math.min(
          MAX_FOLLOWED_ARTISTS,
          Number.isFinite(reportedTotal) && reportedTotal > 0 ? reportedTotal : firstItems.length
        );
        const offsets = [];
        if (firstItems.length >= PAGE_SIZE) {
          for (let offset = PAGE_SIZE; offset < limit; offset += PAGE_SIZE) offsets.push(offset);
        }

        const pages = new Map([[0, firstItems]]);
        let nextPage = 0;
        async function pageWorker() {
          while (nextPage < offsets.length) {
            const offset = offsets[nextPage];
            nextPage += 1;
            const page = await fetchPage(offset);
            pages.set(offset, Array.isArray(page?.items) ? page.items : []);
          }
        }
        await Promise.all(Array.from(
          { length: Math.min(LIBRARY_PAGE_CONCURRENCY, offsets.length) },
          pageWorker
        ));

        const artists = [];
        for (const offset of [0, ...offsets]) {
          for (const item of pages.get(offset) || []) {
            const artist = normalizeArtistItem(item);
            if (artist) artists.push(artist);
          }
        }
        return {
          artists: artists.slice(0, MAX_FOLLOWED_ARTISTS),
          truncated: artists.length >= MAX_FOLLOWED_ARTISTS
        };
      }

      function releaseDate(date) {
        if (!date?.year) return "";
        const month = String(date.month || 1).padStart(2, "0");
        const day = String(date.day || 1).padStart(2, "0");
        return `${date.year}-${month}-${day}`;
      }

      function albumType(type) {
        switch (String(type || "").toUpperCase()) {
          case "ALBUM": return "album";
          case "SINGLE": return "single";
          case "COMPILATION": return "compilation";
          case "EP": return "ep";
          default: return String(type || "").toLowerCase();
        }
      }

      function shareUrl(value) {
        if (typeof value !== "string" || !value) return undefined;
        return value.split("?")[0];
      }

      function normalizeRelease(release, artistName) {
        const externalUrl = shareUrl(release?.sharingInfo?.shareUrl);
        return {
          kind: "album",
          id: release?.id || String(release?.uri || "").split(":").pop(),
          uri: release?.uri || "",
          name: release?.name || "",
          album_type: albumType(release?.type),
          release_date: releaseDate(release?.date),
          total_tracks: release?.tracks?.totalCount || 0,
          artistNames: artistName,
          images: imageList(release?.coverArt?.sources),
          external_urls: externalUrl ? { spotify: externalUrl } : undefined
        };
      }

      function compactReleaseForCache(release) {
        if (!Array.isArray(release.images) || release.images.length <= 1) return release;
        // imageList is sorted widest first; the UI already picks the smallest
        // source (index 2) for rows, so keeping one avoids storing three URLs per
        // release in localStorage.
        return { ...release, images: [release.images[release.images.length - 1]] };
      }

      async function artistReleases(artist, { persist = true } = {}) {
        const cached = artistCache.get(artist.uri);
        if (cached && Date.now() - Number(cached.at || 0) < ARTIST_CACHE_TTL_MS && Array.isArray(cached.releases)) {
          return cached;
        }

        let pending = artistReleaseRequests.get(artist.uri);
        if (!pending) {
          pending = (async () => {
            const data = await graphql("queryArtistOverview", {
              uri: artist.uri,
              locale: "",
              includePrerelease: true
            });
            const discography = data?.artistUnion?.discography;
            const releases = [];
            const seen = new Set();
            for (const group of RELEASE_GROUPS) {
              for (const entry of discography?.[group]?.items || []) {
                for (const release of entry?.releases?.items || []) {
                  if (!release?.uri || seen.has(release.uri)) continue;
                  seen.add(release.uri);
                  releases.push(normalizeRelease(release, artist.name || cached?.name || ""));
                }
              }
            }

            const entry = {
              at: Date.now(),
              name: artist.name || cached?.name || "",
              releases
            };
            artistCache.set(artist.uri, {
              ...entry,
              releases: releases.map(compactReleaseForCache)
            });
            return entry;
          })().finally(() => {
            artistReleaseRequests.delete(artist.uri);
          });
          artistReleaseRequests.set(artist.uri, pending);
        }

        const entry = await pending;
        if (persist) artistCache.flush();
        return entry;
      }

      function newestFirst(a, b) {
        return (Date.parse(b.release_date) || 0) - (Date.parse(a.release_date) || 0);
      }

      async function artistAlbums(artistId, offset = 0) {
        const uri = String(artistId || "").startsWith("spotify:artist:")
          ? String(artistId)
          : `spotify:artist:${artistId}`;
        const entry = await artistReleases({ uri, id: uri.split(":").pop(), name: "" });
        const releases = entry.releases.slice().sort(newestFirst);
        const start = Number(offset) || 0;
        return { items: releases.slice(start, start + PAGE_SIZE), total: releases.length };
      }

      async function followedReleases(days, onProgress = () => {}, options = {}) {
        const cancelled = () => options?.cancelled === true;
        const followed = await followedArtists();
        const cutoff = Date.now() - Number(days) * 86_400_000;
        const releases = new Map();
        let failures = 0;
        let completed = 0;
        let nextArtist = 0;

        async function worker() {
          while (nextArtist < followed.artists.length) {
            if (cancelled()) return;
            const artist = followed.artists[nextArtist];
            nextArtist += 1;
            try {
              const entry = await artistReleases(artist, { persist: false });
              if (cancelled()) return;
              for (const release of entry.releases) {
                const timestamp = Date.parse(release.release_date);
                if (Number.isFinite(timestamp) && timestamp >= cutoff) releases.set(release.uri, release);
              }
            } catch (_error) {
              failures += 1;
            } finally {
              completed += 1;
              onProgress(completed, followed.artists.length);
            }
          }
        }

        try {
          await Promise.all(Array.from(
            { length: Math.min(ARTIST_LOOKUP_CONCURRENCY, followed.artists.length) },
            worker
          ));
        } finally {
          artistCache.flush();
        }
        return {
          items: [...releases.values()].sort(newestFirst),
          artistCount: followed.artists.length,
          failures,
          truncated: followed.truncated
        };
      }

      function trackIdentity(track) {
        return `${track.title.trim().toLowerCase()}::${track.artist.trim().toLowerCase()}`;
      }

      async function albumTracks(album, { persist = true } = {}) {
        const cached = albumCache.get(album.uri);
        if (cached && Date.now() - Number(cached.at || 0) < ARTIST_CACHE_TTL_MS && Array.isArray(cached.tracks) && cached.tracks.length && cached.tracks.every(track => /^spotify:track:[A-Za-z0-9]{22}$/.test(track?.uri || ""))) {
          return cached;
        }

        let pending = albumTrackRequests.get(album.uri);
        if (!pending) {
          pending = (async () => {
            const tracks = [];
            let offset = 0;
            while (tracks.length < 1_000) {
              const variables = { uri: album.uri, offset, limit: ALBUM_TRACKS_PAGE };
              const nativeGraphQL = spicetify().GraphQL;
              const definition = nativeGraphQL?.Definitions?.queryAlbumTracks;
              const response = typeof nativeGraphQL?.Request === "function" && definition
                ? await trackNetworkRequest(() => nativeGraphQL.Request(definition, variables))
                : await graphql("queryAlbumTracks", variables);
              if (response?.errors?.length) {
                throw new Error(response.errors.map(error => error?.message).filter(Boolean).join("; ") || "Spotify album track lookup failed.");
              }
              const data = response?.data ?? response;
              const page = data?.albumUnion?.tracksV2;
              if (!Array.isArray(page?.items)) {
                throw new Error("Spotify returned an unfamiliar album tracklist.");
              }
              const items = Array.isArray(page?.items) ? page.items : [];
              if (!items.length) break;
              for (const item of items) {
                const track = item?.track?.data ?? item?.track;
                const name = String(track?.name || "").trim();
                const uri = typeof track?.uri === "string" && /^spotify:track:[A-Za-z0-9]{22}$/.test(track.uri) ? track.uri : "";
                const artist = (track?.artists?.items || [])
                  .map(entry => entry?.profile?.name)
                  .filter(Boolean)
                  .join(", ");
                if (name) {
                  tracks.push({
                    title: name,
                    artist,
                    uri,
                    duration_ms: track?.duration?.totalMilliseconds || track?.duration_ms || 0,
                    artists: (track?.artists?.items || [])
                      .map(entry => ({ name: entry?.profile?.name || "" }))
                      .filter(a => a.name)
                  });
                }
              }
              offset += items.length;
              if (offset >= Number(page?.totalCount || offset)) break;
            }

            const entry = { at: Date.now(), tracks };
            if (tracks.length && tracks.every(track => track.uri)) {
              albumCache.set(album.uri, entry);
            }
            return entry;
          })().finally(() => {
            albumTrackRequests.delete(album.uri);
          });
          albumTrackRequests.set(album.uri, pending);
        }

        const entry = await pending;
        if (persist) albumCache.flush();
        return entry;
      }

      // Album rows cannot be matched by title, so each release's tracklist is
      // matched instead. A release counts as listened once any of its tracks is in
      // Watchers history; the returned counts explain partial listens.
      async function artistTracks(artistId) {
        const uri = String(artistId || "").startsWith("spotify:artist:")
          ? String(artistId)
          : `spotify:artist:${artistId}`;
        const entry = await artistReleases({ uri, id: uri.split(":").pop(), name: "" });
        const releases = entry.releases.slice().sort(newestFirst);
        if (!releases.length) return [];

        const releaseResults = [];
        let next = 0;
        const workerCount = Math.min(ALBUM_TRACKS_CONCURRENCY, releases.length);
        async function worker() {
          while (next < releases.length) {
            const release = releases[next];
            next += 1;
            try {
              const albumData = await albumTracks(release, { persist: false });
              releaseResults.push({ release, tracks: albumData.tracks || [] });
            } catch (_) {
              releaseResults.push({
                release,
                tracks: [{
                  title: release.name,
                  artist: release.artistNames || "",
                  uri: "",
                  duration_ms: 0,
                  artists: release.artistNames ? [{ name: release.artistNames }] : []
                }]
              });
            }
          }
        }
        try {
          await Promise.all(Array.from({ length: workerCount }, worker));
        } finally {
          albumCache.flush();
        }
        releaseResults.sort((a, b) => newestFirst(a.release, b.release));

        const allTracks = [];
        const seenUris = new Set();
        for (const { release, tracks } of releaseResults) {
          for (const track of tracks) {
            const trackUri = typeof track.uri === "string" && /^spotify:track:[A-Za-z0-9]{22}$/.test(track.uri) ? track.uri : "";
            if (trackUri && seenUris.has(trackUri)) continue;
            if (trackUri) seenUris.add(trackUri);

            const artists = (track.artists && track.artists.length)
              ? track.artists
              : (release.artistNames ? [{ name: release.artistNames }] : []);
            const artistNames = track.artist || release.artistNames || "";

            allTracks.push({
              kind: "track",
              id: trackUri ? trackUri.split(":").pop() : `${release.id}_${allTracks.length}`,
              uri: trackUri,
              name: track.title || track.name || release.name,
              artists,
              artistNames,
              album: {
                uri: release.uri,
                name: release.name,
                images: release.images
              },
              duration_ms: track.duration_ms || 0,
              release_date: release.release_date,
              album_type: release.album_type,
              external_urls: trackUri
                ? { spotify: `https://open.spotify.com/track/${trackUri.split(":").pop()}` }
                : release.external_urls
            });
          }
        }
        return allTracks;
      }

      async function playedReleases(albums, onProgress = () => {}, options = {}) {
        const cancelled = () => options?.cancelled === true;
        const unique = [...new Map((Array.isArray(albums) ? albums : [])
          .filter(album => album?.kind === "album" && typeof album.uri === "string" && album.uri)
          .map(album => [album.uri, album])).values()];
        if (!unique.length) return new Map();

        const entries = [];
        let next = 0;
        let completed = 0;

        async function worker() {
          while (next < unique.length) {
            if (cancelled()) return;
            const album = unique[next];
            next += 1;
            try {
              const albumData = await albumTracks(album, { persist: false });
              if (!cancelled()) entries.push({ album, tracks: albumData.tracks });
            } catch (_error) {
              // One unreadable album must not hide the state of the rest.
            } finally {
              completed += 1;
              onProgress(completed, unique.length);
            }
          }
        }

        try {
          await Promise.all(Array.from(
            { length: Math.min(ALBUM_TRACKS_CONCURRENCY, unique.length) },
            worker
          ));
        } finally {
          albumCache.flush();
        }

        const all = [];
        const seen = new Set();
        for (const entry of entries) {
          for (const track of entry.tracks) {
            const identity = trackIdentity(track);
            if (seen.has(identity)) continue;
            seen.add(identity);
            all.push(track);
          }
        }
        if (!all.length) return new Map();

        const played = await WatchersMusic.matchEntries(all, watchersRequest, { prefix: "app-release" });
        const playedIds = new Set(all.filter((_track, index) => played[index]).map(trackIdentity));
        const result = new Map();
        for (const { album, tracks } of entries) {
          let listened = 0;
          for (const track of tracks) if (playedIds.has(trackIdentity(track))) listened += 1;
          result.set(album.uri, {
            played: listened > 0,
            listened,
            total: tracks.length || Number(album.total_tracks) || 0
          });
        }
        return result;
      }

      async function search(query, type) {
        const wanted = type === "track" ? "Track" : "Artist";
        const data = await graphql("searchModalResults", {
          searchTerm: query,
          includeAuthors: false,
          limit: 10,
          offset: 0,
          numberOfTopResults: 10
        });
        const entries = data?.searchV2?.topResultsV2?.itemsV2 || [];
        const results = [];
        for (const entry of entries) {
          const item = entry?.item?.data;
          if (!item || item.__typename !== wanted || typeof item.uri !== "string") continue;
          if (wanted === "Artist") {
            results.push({
              id: item.uri.split(":").pop(),
              uri: item.uri,
              name: item.profile?.name || "",
              images: imageList(item.visuals?.avatarImage?.sources)
            });
            continue;
          }
          const images = imageList(item.albumOfTrack?.coverArt?.sources);
          results.push({
            id: item.uri.split(":").pop(),
            uri: item.uri,
            name: item.name || "",
            images,
            artists: (item.artists?.items || []).map(artist => ({ name: artist?.profile?.name || "" })).filter(artist => artist.name),
            album: { name: item.albumOfTrack?.name || "", images }
          });
        }
        return results;
      }

      async function radio(seedUri) {
        const root = spicetify();
        if (!root.CosmosAsync?.get) throw new Error("Spicetify's Spotify API is not ready.");

        const seed = await trackNetworkRequest(() => root.CosmosAsync.get(
          `https://spclient.wg.spotify.com/inspiredby-mix/v2/seed_to_playlist/${encodeURIComponent(seedUri)}?response-format=json`
        ));
        const playlistUri = seed?.mediaItems?.[0]?.uri || seed?.playlist?.uri;
        if (!playlistUri) throw new Error("Spotify returned no radio playlist for this seed.");

        const playlists = root.Platform.PlaylistAPI;
        if (!playlists?.getContents) throw new Error("Spotify's playlist API is unavailable; update Spicetify.");

        const tracks = [];
        const seen = new Set();
        let offset = 0;
        let total = Number.POSITIVE_INFINITY;
        while (tracks.length < MAX_RADIO_TRACKS && offset < total) {
          const page = await trackNetworkRequest(() => playlists.getContents(playlistUri, { limit: PAGE_SIZE, offset }));
          const items = Array.isArray(page?.items) ? page.items : [];
          if (!items.length) break;
          total = Number(page?.totalLength ?? page?.total ?? offset + items.length);
          for (const item of items) {
            const uri = item?.uri;
            if (typeof uri !== "string" || !uri.startsWith("spotify:track:") || seen.has(uri)) continue;
            seen.add(uri);
            const identity = item.identityTrait || {};
            tracks.push({
              kind: "track",
              uri,
              name: item.name || identity.name || "",
              artists: (identity.contributors || [])
                .map(artist => ({ name: artist?.name || "" }))
                .filter(artist => artist.name),
              album: {
                name: item.album?.name || identity.contentHierarchyParent?.name || "",
                images: imageList(item.album?.images)
              },
              duration_ms: item.duration?.totalMilliseconds || item.duration_ms || 0
            });
          }
          offset += items.length;
        }

        if (!tracks.length) throw new Error("Spotify returned an empty or unfamiliar radio playlist.");
        return tracks.slice(0, MAX_RADIO_TRACKS);
      }

      async function playedTracks(tracks) {
        const unique = [...new Map(tracks.filter(track => track?.uri?.startsWith("spotify:track:")).map(track => [track.uri, track])).values()];
        if (!unique.length) return new Set();
        const played = await WatchersMusic.matchEntries(
          unique.map(track => ({
            title: track.name,
            artist: (track.artists || []).map(artist => artist.name).filter(Boolean).join(", ")
          })),
          watchersRequest,
          { prefix: "app-match" }
        );
        return new Set(unique.filter((_track, index) => played[index]).map(track => track.uri));
      }

      return {
        artistAlbums,
        artistTracks,
        followedReleases,
        playedReleases,
        playedTracks,
        radio,
        search,
        subscribeNetworkRequests,
        watchersRequest
      };
    })();

    const React = Spicetify.React;
    const h = React.createElement;
    const { useCallback, useEffect, useMemo, useState } = React;

    function render() {
      return h(WatchersDiscovery);
    }

    function WatchersDiscovery() {
      const [tab, setTab] = useState("releases");
      const [days, setDays] = useState(30);
      const [reload, setReload] = useState(0);
      const [query, setQuery] = useState("");
      const [suggestions, setSuggestions] = useState([]);
      const [suggestBusy, setSuggestBusy] = useState(false);
      const [suggestOpen, setSuggestOpen] = useState(false);
      const [searchResults, setSearchResults] = useState([]);
      const [items, setItems] = useState([]);
      const [selected, setSelected] = useState("");
      const [selectedArtistId, setSelectedArtistId] = useState(null);
      const [nextOffset, setNextOffset] = useState(null);
      const [busy, setBusy] = useState(false);
      const [ongoingNetworkRequests, setOngoingNetworkRequests] = useState(0);
      const [error, setError] = useState("");
      const [note, setNote] = useState("");
      const [historyNote, setHistoryNote] = useState("");
      const [watchersStatus, setWatchersStatus] = useState("Checking Watchers…");
      const [hidePlayed, setHidePlayed] = useState(() => {
        try { return localStorage.getItem("watchers.spotify.hide-played") === "true"; }
        catch (_error) { return false; }
      });
      const [playedUris, setPlayedUris] = useState(() => new Set());
      const [playedReleases, setPlayedReleases] = useState(() => new Map());
      const [historyTick, setHistoryTick] = useState(0);
      const [currentTrackUri, setCurrentTrackUri] = useState(() => {
        const player = (window.Spicetify || window.top?.Spicetify)?.Player;
        return player?.data?.item?.uri || "";
      });

      useEffect(() => {
        const unsubscribe = WatchersDiscoveryApi.subscribeNetworkRequests?.(setOngoingNetworkRequests);
        return typeof unsubscribe === "function" ? unsubscribe : undefined;
      }, []);

      useEffect(() => {
        const player = (window.Spicetify || window.top?.Spicetify)?.Player;
        if (!player?.addEventListener) return;
        const updateCurrentTrack = () => {
          setCurrentTrackUri(player.data?.item?.uri || "");
        };
        player.addEventListener("songchange", updateCurrentTrack);
        player.addEventListener("onplaypause", updateCurrentTrack);
        updateCurrentTrack();
        return () => {
          player.removeEventListener?.("songchange", updateCurrentTrack);
          player.removeEventListener?.("onplaypause", updateCurrentTrack);
        };
      }, []);

      useEffect(() => {
        let active = true;
        const load = () => {
          WatchersDiscoveryApi.watchersRequest("status")
            .then(result => {
              if (!active) return;
              const status = result.status || {};
              setWatchersStatus(`${status.played_count || 0} listened tracks · ${status.pending_count || 0} pending`);
            })
            .catch(() => {
              if (active) setWatchersStatus("Watchers unavailable");
            });
        };
        const refresh = event => {
          if (event?.key && event.key !== "watchers.spotify.music.revision") return;
          load();
        };
        load();
        const timer = setInterval(load, 15_000);
        window.addEventListener("focus", refresh);
        window.addEventListener("storage", refresh);
        return () => {
          active = false;
          clearInterval(timer);
          window.removeEventListener("focus", refresh);
          window.removeEventListener("storage", refresh);
        };
      }, []);

      // The extension dispatches this after it publishes newly played tracks; the
      // storage event alone never fires in the document that wrote the revision.
      useEffect(() => {
        const bump = () => setHistoryTick(tick => tick + 1);
        const onStorage = event => {
          if (event?.key === "watchers.spotify.music.revision") bump();
        };
        window.addEventListener("watchers-music-changed", bump);
        window.addEventListener("storage", onStorage);
        return () => {
          window.removeEventListener("watchers-music-changed", bump);
          window.removeEventListener("storage", onStorage);
        };
      }, []);

      useEffect(() => {
        if (tab !== "releases") return undefined;
        let active = true;
        const cancellation = { cancelled: false };
        setBusy(true);
        setError("");
        setNote("");
        WatchersDiscoveryApi.followedReleases(days, () => {}, cancellation)
          .then(result => {
            if (!active) return;
            setItems(result.items);
            const details = [`${result.items.length} releases`, `${result.artistCount} followed artists`];
            if (result.failures) details.push(`${result.failures} artists could not be loaded`);
            if (result.truncated) details.push("artist list capped at 1,000");
            setNote(details.join(" · "));
            setSelected("");
          })
          .catch(err => {
            if (active) {
              setItems([]);
              setError(err?.message || "Could not load followed artist releases.");
              setNote("");
            }
          })
          .finally(() => { if (active) setBusy(false); });
        return () => {
          active = false;
          cancellation.cancelled = true;
        };
      }, [tab, days, reload]);

      useEffect(() => {
        let active = true;
        const tracks = items.filter(item => item.kind === "track");
        if (!tracks.length) {
          setPlayedUris(new Set());
          setHistoryNote("");
          return undefined;
        }
        WatchersDiscoveryApi.playedTracks(tracks)
          .then(played => {
            if (!active) return;
            setPlayedUris(played);
            setHistoryNote("");
          })
          .catch(() => {
            if (active) {
              setPlayedUris(new Set());
              setHistoryNote("Watchers history is offline; listened filtering is unavailable.");
            }
          });
        return () => { active = false; };
      }, [items, historyTick]);

      useEffect(() => {
        let active = true;
        const cancellation = { cancelled: false };
        const releases = items.filter(item => item.kind === "album");
        if (!releases.length) {
          setPlayedReleases(new Map());
          return undefined;
        }
        WatchersDiscoveryApi.playedReleases(releases, () => {}, cancellation)
          .then(result => { if (active) setPlayedReleases(result); })
          .catch(() => { if (active) setPlayedReleases(new Map()); });
        return () => {
          active = false;
          cancellation.cancelled = true;
        };
      }, [items, historyTick]);

      const visibleItems = useMemo(() => items.filter(item =>
        !hidePlayed || item.kind !== "track" || !playedUris.has(item.uri)
      ), [items, hidePlayed, playedUris]);

      // 400 ms debounced typeahead: same Spotify search the submit uses, so the
      // suggestions are directly selectable instead of only matching on submit.
      useEffect(() => {
        const text = query.trim();
        if (!suggestOpen || tab === "releases" || text.length < 2) {
          setSuggestions([]);
          setSuggestBusy(false);
          return undefined;
        }
        let active = true;
        setSuggestBusy(true);
        const timer = setTimeout(() => {
          const type = tab === "song-radio" ? "track" : "artist";
          WatchersDiscoveryApi.search(text, type)
            .then(results => { if (active) setSuggestions(results); })
            .catch(() => { if (active) setSuggestions([]); })
            .finally(() => { if (active) setSuggestBusy(false); });
        }, 400);
        return () => {
          active = false;
          clearTimeout(timer);
        };
      }, [query, tab, suggestOpen]);

      const search = useCallback(async event => {
        event.preventDefault();
        const text = query.trim();
        if (!text) return;
        setBusy(true);
        setError("");
        setSuggestions([]);
        setSuggestOpen(false);
        setSuggestBusy(false);
        setNote("");
        setItems([]);
        setSelected("");
        setSelectedArtistId(null);
        setSearchResults([]);
        setNextOffset(null);
        try {
          const type = tab === "song-radio" ? "track" : "artist";
          const results = await WatchersDiscoveryApi.search(text, type);
          setSearchResults(results);
          if (!results.length) setNote("No matches found.");
        } catch (err) {
          setError(err?.message || "Spotify search failed.");
        } finally {
          setBusy(false);
        }
      }, [query, tab]);

      const chooseArtist = useCallback(async artist => {
        setSuggestOpen(false);
        setBusy(true);
        setError("");
        setSearchResults([]);
        setItems([]);
        setSelected(artist.name);
        setSelectedArtistId(artist.id);
        setNextOffset(null);
        try {
          if (typeof WatchersDiscoveryApi.artistTracks === "function") {
            const tracks = await WatchersDiscoveryApi.artistTracks(artist.id);
            setItems(tracks);
            setNote(tracks.length ? `${tracks.length} songs by ${artist.name}` : `0 releases by ${artist.name}`);
          } else {
            const page = await WatchersDiscoveryApi.artistAlbums(artist.id, 0);
            const albums = (page?.items || []).map(album => ({ ...album, kind: "album" }));
            setItems(albums);
            const offset = albums.length;
            setNextOffset(offset < Number(page?.total || 0) ? offset : null);
            setNote(`${Number(page?.total || albums.length)} releases by ${artist.name}`);
          }
        } catch (err) {
          setError(err?.message || "Could not load this artist's discography.");
          setNote("");
        } finally {
          setBusy(false);
        }
      }, []);

      const chooseTrack = useCallback(async track => {
        setSuggestOpen(false);
        setBusy(true);
        setError("");
        setSearchResults([]);
        setItems([]);
        const artist = (track.artists || []).map(item => item.name).filter(Boolean).join(", ");
        setSelected(`${artist} — ${track.name}`);
        setSelectedArtistId(null);
        try {
          const tracks = await WatchersDiscoveryApi.radio(track.uri);
          setItems(tracks);
          setNote(`${tracks.length} tracks from Spotify radio for this song`);
        } catch (err) {
          setError(err?.message || "Could not load song radio.");
          setNote("");
        } finally {
          setBusy(false);
        }
      }, []);

      const chooseArtistRadio = useCallback(async artist => {
        setSuggestOpen(false);
        setBusy(true);
        setError("");
        setSearchResults([]);
        setItems([]);
        setSelected(artist.name);
        setSelectedArtistId(null);
        try {
          const tracks = await WatchersDiscoveryApi.radio(artist.uri || `spotify:artist:${artist.id}`);
          setItems(tracks);
          setNote(`${tracks.length} tracks from Spotify radio for this artist`);
        } catch (err) {
          setError(err?.message || "Could not load artist radio.");
          setNote("");
        } finally {
          setBusy(false);
        }
      }, []);

      const loadMoreAlbums = useCallback(async () => {
        if (nextOffset === null || !selected) return;
        if (!selectedArtistId) return;
        setBusy(true);
        setError("");
        try {
          const page = await WatchersDiscoveryApi.artistAlbums(selectedArtistId, nextOffset);
          const albums = (page?.items || []).map(album => ({ ...album, kind: "album" }));
          setItems(previous => [...previous, ...albums]);
          const offset = nextOffset + albums.length;
          setNextOffset(offset < Number(page?.total || 0) ? offset : null);
        } catch (err) {
          setError(err?.message || "Could not load more releases.");
        } finally {
          setBusy(false);
        }
      }, [nextOffset, selectedArtistId]);

      const chooseTab = value => {
        setTab(value);
        setBusy(false);
        setSuggestBusy(false);
        setError("");
        setNote("");
        setHistoryNote("");
        setQuery("");
        setSuggestions([]);
        setSuggestOpen(false);
        setSearchResults([]);
        setItems([]);
        setSelected("");
        setSelectedArtistId(null);
        setNextOffset(null);
      };

      const selectSuggestion = useCallback(item => {
        setQuery(item.name || "");
        if (tab === "song-radio") chooseTrack(item);
        else if (tab === "artist-radio") chooseArtistRadio(item);
        else chooseArtist(item);
      }, [tab, chooseArtist, chooseArtistRadio, chooseTrack]);

      const toggleHidePlayed = event => {
        const checked = event.target.checked;
        setHidePlayed(checked);
        try { localStorage.setItem("watchers.spotify.hide-played", String(checked)); } catch (_error) {}
      };

      const play = uri => {
        if (typeof uri !== "string" || !/^spotify:(track|album):[A-Za-z0-9]{22}$/.test(uri)) {
          setError("Spotify did not return a playable URI for this item.");
          return;
        }
        try {
          const root = window.Spicetify || window.top.Spicetify;
          const result = root.Player.playUri(uri);
          if (result?.catch) result.catch(err => setError(err?.message || "Spotify could not play this item."));
        } catch (err) {
          setError(err?.message || "Spotify could not play this item.");
        }
      };

      const modeTabs = [
        ["releases", "Followed releases"],
        ["discography", "Discography"],
        ["song-radio", "Song radio"],
        ["artist-radio", "Artist radio"]
      ];

      const searchPlaceholder = tab === "song-radio" ? "Search a song to start radio" :
        tab === "artist-radio" ? "Search an artist to start radio" : "Search an artist";
      const searchType = tab === "song-radio" ? "Songs" : "Artists";
      const loading = busy || suggestBusy;

      return h("main", { className: "watchers-discovery" },
        h("header", { className: "wd-header" },
          h("div", null,
            h("p", { className: "wd-eyebrow" }, "WATCHERS · SPOTIFY"),
            h("h1", null, "Music discovery"),
            h("p", { className: "wd-subtitle" }, "Condensed releases, discographies, and Spotify radio with your listened history.")),
          h("div", { className: "wd-header-status" },
            h("div", { className: "wd-watchers-status", title: "Local Watchers music database" },
              h("span", { className: watchersStatus === "Watchers unavailable" ? "wd-status-dot offline" : "wd-status-dot" }),
              watchersStatus),
            ongoingNetworkRequests > 0 && h("div", {
              className: "wd-network-requests",
              title: "Network requests currently in progress"
            }, `${ongoingNetworkRequests} ongoing network request${ongoingNetworkRequests === 1 ? "" : "s"}`))),
        h("nav", { className: "wd-tabs", "aria-label": "Discovery views" }, modeTabs.map(([value, label]) =>
          h("button", {
            key: value,
            type: "button",
            className: tab === value ? "wd-tab active" : "wd-tab",
            onClick: () => chooseTab(value)
          }, label))),

        tab === "releases"
          ? h("section", { className: "wd-toolbar" },
              h("div", { className: "wd-toolbar-copy" },
                h("strong", null, "New from artists you follow"),
                h("span", null, "Albums, singles, and compilations released in the selected window.")),
              h("label", { className: "wd-select-label" }, "Window",
                h("select", { value: days, onChange: event => setDays(Number(event.target.value)) },
                  h("option", { value: 30 }, "30 days"),
                  h("option", { value: 90 }, "90 days"),
                  h("option", { value: 365 }, "1 year"))),
              h("button", { type: "button", className: "wd-button", disabled: busy, onClick: () => setReload(value => value + 1) }, "Refresh"))
          : h("form", { className: "wd-search", onSubmit: search },
              h("div", { className: "wd-search-field" },
                h("input", {
                  type: "search",
                  value: query,
                  autoComplete: "off",
                  onChange: event => {
                    setQuery(event.target.value);
                    setSuggestions([]);
                    setSuggestOpen(true);
                  },
                  onKeyDown: event => { if (event.key === "Escape") setSuggestOpen(false); },
                  placeholder: searchPlaceholder,
                  "aria-label": searchPlaceholder
                }),
                suggestOpen && (suggestBusy || suggestions.length > 0) && h("div", { className: "wd-suggest", role: "listbox", "aria-label": "Search suggestions" },
                  suggestBusy && !suggestions.length && h("p", { className: "wd-suggest-empty" }, "Searching…"),
                  suggestions.slice(0, 8).map((item, index) => {
                    const subtitle = tab === "song-radio"
                      ? (item.artists || []).map(artist => artist.name).filter(Boolean).join(", ") || "Song"
                      : "Artist";
                    return h("button", {
                      key: item.uri || item.name || index,
                      type: "button",
                      className: "wd-suggest-item",
                      onClick: () => selectSuggestion(item)
                    },
                      h("img", { src: item.images?.[0]?.url || "", alt: "", loading: "lazy" }),
                      h("span", { className: "wd-suggest-copy" },
                        h("strong", null, item.name),
                        h("small", null, subtitle)));
                  }))),
              h("button", { type: "submit", className: "wd-button primary", disabled: busy || !query.trim() }, busy ? "Loading…" : `Search ${searchType}`)),

        h("div", { className: "wd-feedback" },
          error && h("p", { className: "wd-error", role: "alert" }, error),
          historyNote && h("p", { className: "wd-muted" }, historyNote),
          note && h("p", { className: "wd-muted" }, note),
          loading && h("p", { className: "wd-muted", role: "status", "aria-live": "polite" }, "Loading…")),

        searchResults.length > 0 && h("section", { className: "wd-search-results" },
          h("div", { className: "wd-section-heading" }, h("strong", null, `Choose ${searchType.toLowerCase()}`)),
          searchResults.map((item, index) => {
            const artist = tab !== "song-radio";
            const followers = item.followers?.total;
            const detail = artist
              ? (followers ? `${followers.toLocaleString()} followers` : "Artist")
              : (item.artists || []).map(value => value.name).join(", ");
            return h("button", {
              key: item.uri || item.id || index,
              type: "button",
              className: "wd-search-result",
              onClick: () => artist
                ? (tab === "artist-radio" ? chooseArtistRadio(item) : chooseArtist(item))
                : chooseTrack(item)
            },
              h("img", { src: item.images?.[2]?.url || item.images?.[0]?.url || "", alt: "", loading: "lazy" }),
              h("span", { className: "wd-search-result-copy" },
                h("strong", null, item.name),
                h("small", null, detail || (artist ? "Artist" : "Track"))),
              h("span", { className: "wd-search-arrow", "aria-hidden": "true" }, "›"));
          })),

        selected && h("div", { className: "wd-selected" }, h("span", null, "Showing"), h("strong", null, selected)),

        items.length > 0 && h("section", { className: "wd-list-section" },
          h("div", { className: "wd-list-heading" },
            h("div", null,
              h("strong", null, tab === "releases" ? "Recent releases" : tab === "discography" ? "Discography" : "Recommended tracks"),
              h("span", null, tab === "releases" ? "Sorted newest first" : "Select a row to play it in Spotify")),
            items.some(item => item.kind === "track") && h("label", { className: "wd-toggle" },
              h("input", { type: "checkbox", checked: hidePlayed, onChange: toggleHidePlayed }),
              "Hide listened",
              playedUris.size > 0 && h("span", { className: "wd-count" }, playedUris.size))),
          h("div", { className: "wd-rows" },
            visibleItems.map((item, index) => {
              const artists = item.artists || [];
              const artistText = item.artistNames || artists.map(artist => artist.name).filter(Boolean).join(", ");
              const cover = item.album?.images?.[2]?.url || item.album?.images?.[0]?.url || item.images?.[2]?.url || item.images?.[0]?.url || "";
              const release = item.kind === "album" ? playedReleases.get(item.uri) : null;
              const isPlayed = item.kind === "track" ? playedUris.has(item.uri) : Boolean(release?.played);
              const isCurrentTrack = item.kind === "track" && Boolean(item.uri) && item.uri === currentTrackUri;
              const canPlay = typeof item.uri === "string" && /^spotify:(track|album):[A-Za-z0-9]{22}$/.test(item.uri);
              const href = item.external_urls?.spotify || item.uri?.replace(/^spotify:([^:]+):([^:]+)$/, "https://open.spotify.com/$1/$2");
              const meta = item.kind === "album"
                ? [item.release_date, item.album_type, item.total_tracks ? `${item.total_tracks} tracks` : ""].filter(Boolean).join(" · ")
                : [item.album?.name, item.duration_ms ? formatDuration(item.duration_ms) : ""].filter(Boolean).join(" · ");
              return h("div", {
                key: item.uri || item.id || index,
                className: `wd-row${isPlayed ? " listened" : ""}${isCurrentTrack ? " wd-current-track" : ""}`,
                "data-uri": item.uri || undefined,
                "aria-current": isCurrentTrack ? "true" : undefined,
                onDoubleClick: event => {
                  if (canPlay && !event.target.closest("button, a")) play(item.uri);
                }
              },
                h("button", {
                  className: "wd-play",
                  type: "button",
                  title: !canPlay ? "Track URI unavailable" : item.kind === "album" ? "Play album" : "Play track",
                  disabled: !canPlay,
                  onClick: event => {
                    event.stopPropagation();
                    if (event.detail > 1) return;
                    play(item.uri);
                  }
                }, "▶"),
                h("img", { className: "wd-cover", src: cover, alt: "", loading: "lazy" }),
                h("div", { className: "wd-row-main" },
                  h("strong", { title: item.name }, item.name),
                  h("span", { title: artistText }, artistText || "Unknown artist")),
                h("span", { className: "wd-row-meta", title: meta }, meta),
                isPlayed && h("span", {
                  className: "wd-listened-badge",
                  title: release ? `${release.listened} of ${release.total} tracks in Watchers history` : undefined
                }, "LISTENED"),
                href && h("a", { className: "wd-open", href, target: "_blank", rel: "noopener noreferrer", title: "Open in Spotify" }, "Open"));
            }),
            !visibleItems.length && h("p", { className: "wd-empty" }, "Every track in this list is already in your Watchers history.")),
          nextOffset !== null && tab === "discography" && h("button", {
            type: "button",
            className: "wd-button wd-load-more",
            disabled: busy,
            onClick: loadMoreAlbums
          }, busy ? "Loading…" : "Load more releases")),

        !busy && !error && !items.length && !searchResults.length && tab !== "releases" && !selected &&
          h("div", { className: "wd-empty-state" },
            h("strong", null, tab === "discography" ? "Find an artist" : tab === "song-radio" ? "Start from a song" : "Start from an artist"),
            h("span", null, tab === "discography"
              ? "Search an artist to browse albums, singles, and compilations."
              : "Choose a seed and Watchers Discovery will open Spotify radio recommendations.")));
    }

    function formatDuration(milliseconds) {
      const seconds = Math.floor(milliseconds / 1_000);
      return `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, "0")}`;
    }

    return render;
  }
  // </watchers-discovery bundle>

  let discoveryView;
  let discoveryRenderer;

  function getDiscoveryRenderer(spicetify) {
    if (spicetify.ReactDOM?.createRoot) return spicetify.ReactDOM;

    // On some client starts Spicetify exposes React without exposing ReactDOM.
    // Resolve the renderer from Spotify's runtime so both share its React.
    const chunks =
      window.rspackChunk ??
      window.rspackChunkclient_web ??
      window.webpackChunkclient_web;
    const requireModule = chunks?.push([[Symbol()], {}, (runtime) => runtime]);
    const exports = [
      "createPortal",
      "createRoot",
      "flushSync",
      "unmountComponentAtNode",
    ];
    const candidate = Object.entries(requireModule?.m ?? {}).find(
      ([, factory]) => {
        const source = String(factory);
        return exports.every((name) => source.includes(name));
      },
    );
    return candidate ? requireModule(candidate[0]) : undefined;
  }

  function mountDiscovery(spicetify, content) {
    const { React } = spicetify;
    const ReactDOM = (discoveryRenderer ??= getDiscoveryRenderer(spicetify));
    if (!React?.createElement || !ReactDOM?.createRoot) {
      throw new Error("Spicetify's React renderer is unavailable.");
    }

    discoveryView ??= createDiscoveryView(spicetify);
    class DiscoveryErrorBoundary extends React.Component {
      state = { error: null };

      static getDerivedStateFromError(error) {
        return { error };
      }

      render() {
        const { error } = this.state;
        if (error) {
          return React.createElement(
            "p",
            { className: "watchers-discovery wd-error", role: "alert" },
            `Could not open Watchers Discovery: ${error.message}`,
          );
        }
        return this.props.children;
      }
    }

    const root = ReactDOM.createRoot(content);
    root.render(
      React.createElement(DiscoveryErrorBoundary, null, discoveryView()),
    );
    return () => root.unmount();
  }

  let closeDiscovery;

  function toggleDiscovery(button) {
    if (closeDiscovery) {
      closeDiscovery(true);
      return;
    }

    const host = document.querySelector("#main-view, .Root__main-view");
    if (!host) {
      window.Spicetify.showNotification?.(
        "Watchers Discovery could not find Spotify's main view.",
        true,
      );
      return;
    }

    const pane = document.createElement("section");
    pane.id = "watchers-discovery-pane";
    pane.tabIndex = -1;
    pane.setAttribute("aria-label", "Watchers Discovery");
    const close = document.createElement("button");
    close.className = "wd-button wd-pane-close";
    close.type = "button";
    close.textContent = "Close Discovery";
    close.addEventListener("click", () => closeDiscovery(true));
    const content = document.createElement("div");
    pane.append(close, content);
    host.appendChild(pane);
    host.classList.add("watchers-discovery-active");
    button.button.setAttribute("aria-pressed", "true");

    let unmount;
    const unlisten = window.Spicetify.Platform?.History?.listen?.(() =>
      closeDiscovery?.(),
    );
    closeDiscovery = (restoreFocus) => {
      closeDiscovery = null;
      unlisten?.();
      unmount?.();
      pane.remove();
      host.classList.remove("watchers-discovery-active");
      button.button.setAttribute("aria-pressed", "false");
      if (restoreFocus) button.button.focus();
    };
    pane.focus();

    try {
      unmount = mountDiscovery(window.Spicetify, content);
    } catch (error) {
      content.className = "watchers-discovery wd-error";
      content.setAttribute("role", "alert");
      content.textContent = `Could not open Watchers Discovery: ${error.message}`;
    }
  }

  function installDiscoveryTopbar() {
    const spicetify = window.Spicetify;
    if (
      !spicetify?.Topbar?.Button ||
      !spicetify.React?.createElement ||
      !document.body
    ) {
      setTimeout(installDiscoveryTopbar, 250);
      return;
    }
    // A native link can appear even when Spotify never registered its route.
    const style = document.createElement("style");
    style.id = "watchers-discovery-style";
    if (document.getElementById(style.id)) return;
    style.textContent = discoveryStyle;
    (document.head || document.documentElement).appendChild(style);
    const button = new spicetify.Topbar.Button(
      "Watchers Discovery",
      discoveryIcon,
      toggleDiscovery,
      false,
      true,
    );
    button.element.setAttribute("data-watchers-discovery-fallback", "");
    button.button.setAttribute("aria-pressed", "false");
  }

  function init() {
    installStyle();
    // Older builds do not expose Platform.History; the route class is an
    // enhancement, so the history scan must still start without it.
    const history = Spicetify.Platform?.History;
    if (history) {
      syncDiscographyRoute(history.location);
      history.listen?.(syncDiscographyRoute);
    }
    void syncOutbox().catch(reportUnavailable);

    Spicetify.Player.addEventListener("songchange", updatePlaybackClock);
    Spicetify.Player.addEventListener("onplaypause", updatePlaybackClock);
    Spicetify.Player.addEventListener("onprogress", updatePlaybackClock);
    updatePlaybackClock();
    setInterval(() => {
      void syncOutbox().catch(reportUnavailable);
    }, 30_000);

    const observer = new MutationObserver(scheduleHistoryScan);
    observer.observe(document.body || document.documentElement, {
      childList: true,
      subtree: true,
    });
    Spicetify.Player.addEventListener("songchange", scheduleHistoryScan);
    window.addEventListener("storage", (event) => {
      if (event.key === REVISION_KEY) {
        historyCache.clear();
        scheduleHistoryScan();
      }
    });
    scheduleHistoryScan();
  }

  function waitForSpicetify() {
    if (
      !window.Spicetify?.Player?.addEventListener ||
      !window.Spicetify?.CosmosAsync
    ) {
      setTimeout(waitForSpicetify, 100);
      return;
    }
    init();
  }

  installDiscoveryTopbar();
  waitForSpicetify();
})();
