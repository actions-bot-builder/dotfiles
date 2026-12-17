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
  const ALBUM_CACHE_KEY = "watchers.spotify.album-cache.v2";
  const MAX_ALBUM_CACHE_ENTRIES = 800;
  const ALBUM_TRACKS_PAGE = 100;
  const MAX_FOLLOWED_ARTISTS = 1_000;
  // "Artists" filter id in the client's Your Library view.
  const FOLLOWED_ARTISTS_FILTER = "1";
  const PAGE_SIZE = 50;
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

  // WatchersMusic is vendored from userscripts/libs/watchers-music.js by
  // `make -C apps/watchers spotify-libs` and shared with the extension.
  let watchersClient = null;

  function watchersRequest(action, payload = {}) {
    watchersClient ??= WatchersMusic.createClient({ fetchImpl: (url, options) => fetch(url, options) });
    return trackNetworkRequest(() => watchersClient.request(action, payload));
  }

  async function followedArtists() {
    const library = spicetify().Platform.LibraryAPI;
    if (!library?.getContents) throw new Error("Spotify's library API is unavailable; update Spicetify.");

    const artists = [];
    let offset = 0;
    let total = Number.POSITIVE_INFINITY;
    while (artists.length < MAX_FOLLOWED_ARTISTS && offset < total) {
      const page = await trackNetworkRequest(() => library.getContents({
        filters: [FOLLOWED_ARTISTS_FILTER],
        limit: PAGE_SIZE,
        offset
      }));
      const items = Array.isArray(page?.items) ? page.items : [];
      if (!items.length) break;
      total = Number(page?.totalLength ?? page?.total ?? offset + items.length);
      for (const item of items) {
        if (item?.type !== "artist" || typeof item.uri !== "string") continue;
        artists.push({
          id: item.uri.split(":").pop(),
          uri: item.uri,
          name: item.name || "",
          images: imageList(item.images)
        });
      }
      offset += items.length;
    }
    return { artists: artists.slice(0, MAX_FOLLOWED_ARTISTS), truncated: artists.length >= MAX_FOLLOWED_ARTISTS };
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

  function readArtistCache() {
    try {
      const value = JSON.parse(localStorage.getItem(ARTIST_CACHE_KEY) || "{}");
      return value && typeof value === "object" ? value : {};
    } catch (_error) {
      return {};
    }
  }

  function writeArtistCache(cache) {
    const entries = Object.entries(cache)
      .sort((a, b) => (b[1]?.at || 0) - (a[1]?.at || 0))
      .slice(0, MAX_ARTIST_CACHE_ENTRIES);
    try {
      localStorage.setItem(ARTIST_CACHE_KEY, JSON.stringify(Object.fromEntries(entries)));
    } catch (_error) {}
  }

  async function artistReleases(artist) {
    const cache = readArtistCache();
    const cached = cache[artist.uri];
    if (cached && Date.now() - Number(cached.at || 0) < ARTIST_CACHE_TTL_MS && Array.isArray(cached.releases)) {
      return cached;
    }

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
    // Re-read before writing: several artists resolve concurrently and a stale
    // snapshot would drop the entries written by the other workers.
    writeArtistCache({ ...readArtistCache(), [artist.uri]: entry });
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

  async function followedReleases(days, onProgress = () => {}) {
    const followed = await followedArtists();
    const cutoff = Date.now() - Number(days) * 86_400_000;
    const releases = new Map();
    let failures = 0;
    let completed = 0;
    let nextArtist = 0;

    async function worker() {
      while (nextArtist < followed.artists.length) {
        const artist = followed.artists[nextArtist];
        nextArtist += 1;
        try {
          const entry = await artistReleases(artist);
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

    await Promise.all(Array.from({ length: Math.min(3, followed.artists.length) }, worker));
    return {
      items: [...releases.values()].sort(newestFirst),
      artistCount: followed.artists.length,
      failures,
      truncated: followed.truncated
    };
  }

  function readAlbumCache() {
    try {
      const value = JSON.parse(localStorage.getItem(ALBUM_CACHE_KEY) || "{}");
      return value && typeof value === "object" ? value : {};
    } catch (_error) {
      return {};
    }
  }

  function writeAlbumCache(cache) {
    const entries = Object.entries(cache)
      .sort((a, b) => (b[1]?.at || 0) - (a[1]?.at || 0))
      .slice(0, MAX_ALBUM_CACHE_ENTRIES);
    try {
      localStorage.setItem(ALBUM_CACHE_KEY, JSON.stringify(Object.fromEntries(entries)));
    } catch (_error) {}
  }

  function trackIdentity(track) {
    return `${track.title.trim().toLowerCase()}::${track.artist.trim().toLowerCase()}`;
  }

  async function albumTracks(album) {
    const cache = readAlbumCache();
    const cached = cache[album.uri];
    if (cached && Date.now() - Number(cached.at || 0) < ARTIST_CACHE_TTL_MS && Array.isArray(cached.tracks) && cached.tracks.length && cached.tracks.every(track => /^spotify:track:[A-Za-z0-9]{22}$/.test(track?.uri || ""))) {
      return cached;
    }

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
      writeAlbumCache({ ...readAlbumCache(), [album.uri]: entry });
    }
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
    const workerCount = Math.min(5, releases.length);
    async function worker() {
      while (next < releases.length) {
        const release = releases[next];
        next += 1;
        try {
          const albumData = await albumTracks(release);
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
    await Promise.all(Array.from({ length: workerCount }, worker));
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

  async function playedReleases(albums, onProgress = () => {}) {
    const unique = [...new Map((Array.isArray(albums) ? albums : [])
      .filter(album => album?.kind === "album" && typeof album.uri === "string" && album.uri)
      .map(album => [album.uri, album])).values()];
    if (!unique.length) return new Map();

    const entries = [];
    let next = 0;
    let completed = 0;

    async function worker() {
      while (next < unique.length) {
        const album = unique[next];
        next += 1;
        try {
          entries.push({ album, tracks: (await albumTracks(album)).tracks });
        } catch (_error) {
          // One unreadable album must not hide the state of the rest.
        } finally {
          completed += 1;
          onProgress(completed, unique.length);
        }
      }
    }

    await Promise.all(Array.from({ length: Math.min(4, unique.length) }, worker));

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
