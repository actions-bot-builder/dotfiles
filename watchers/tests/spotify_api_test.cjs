const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

const appSrc = join(__dirname, "..", "spotify", "CustomApps", "watchers-discovery", "src");
const apiPath = join(appSrc, "api.js");
const libraryPath = join(appSrc, "watchers-music.js");

const ARTIST_CACHE_KEY = "watchers.spotify.artist-cache.v1";
const ALBUM_CACHE_KEY = "watchers.spotify.album-cache.v2";

function jsonResponse(data, status = 200, headers = {}) {
  return {
    ok: status >= 200 && status < 300,
    status,
    headers: { get: (name) => headers[String(name).toLowerCase()] ?? null },
    json: async () => data,
    text: async () => JSON.stringify(data)
  };
}

function pathfinderCall(url) {
  const parsed = new URL(url);
  const extensions = JSON.parse(parsed.searchParams.get("extensions"));
  return {
    url: parsed,
    operation: parsed.searchParams.get("operationName"),
    variables: JSON.parse(parsed.searchParams.get("variables")),
    hash: extensions.persistedQuery.sha256Hash
  };
}

function overviewBody(releases) {
  return {
    data: {
      artistUnion: {
        discography: {
          albums: { items: releases.map((release) => ({ releases: { items: [release] } })) },
          singles: { items: [] },
          compilations: { items: [] }
        }
      }
    }
  };
}

function release(id, days) {
  const date = new Date(Date.now() - days * 86_400_000);
  return {
    uri: `spotify:album:${id}`,
    id,
    name: `Release ${id}`,
    date: { year: date.getUTCFullYear(), month: date.getUTCMonth() + 1, day: date.getUTCDate(), precision: "DAY" },
    type: "ALBUM",
    tracks: { totalCount: 3 },
    coverArt: { sources: [{ url: `https://i.scdn.co/image/${id}`, width: 300, height: 300 }] },
    sharingInfo: { shareUrl: `https://open.spotify.com/album/${id}?si=share` }
  };
}

function loadApi({
  cosmosGet = async () => ({}),
  fetchImpl = async () => jsonResponse({ success: true, version: 1 }),
  library = { getContents: async () => ({ items: [], totalLength: 0 }) },
  playlists = { getContents: async () => ({ items: [], totalLength: 0 }) },
  onStorageSet = () => {}
} = {}) {
  const requests = { cosmos: [], fetch: [], library: [], playlist: [] };
  const storage = new Map();

  const cosmos = {
    get: async (url) => {
      requests.cosmos.push(url);
      return cosmosGet(url);
    }
  };

  const context = {
    window: {
      Spicetify: {
        CosmosAsync: cosmos,
        GraphQL: {
          Definitions: {
            searchModalResults: { name: "searchModalResults", sha256Hash: "hash-search" },
            queryArtistOverview: { name: "queryArtistOverview", sha256Hash: "hash-overview" },
            queryAlbumTracks: { name: "queryAlbumTracks", sha256Hash: "hash-album-tracks" }
          }
        },
        Platform: {
          AuthorizationAPI: { getState: () => ({ token: { accessToken: "token-1" } }) },
          LibraryAPI: {
            getContents: async (options) => {
              requests.library.push(options);
              return library.getContents(options);
            }
          },
          PlaylistAPI: {
            getContents: async (uri, options) => {
              requests.playlist.push({ uri, options });
              return playlists.getContents(uri, options);
            }
          }
        }
      }
    },
    fetch: async (url, options) => {
      requests.fetch.push({ url, options });
      return fetchImpl(url, options);
    },
    localStorage: {
      getItem: (key) => (storage.has(key) ? storage.get(key) : null),
      setItem: (key, value) => {
        onStorageSet(key, String(value));
        storage.set(key, String(value));
      }
    },
    setTimeout,
    clearTimeout,
    URL,
    URLSearchParams,
    console
  };

  // The app loads the vendored shared library as a manifest subfile.
  runInNewContext(readFileSync(libraryPath, "utf8"), context, { filename: libraryPath });
  runInNewContext(readFileSync(apiPath, "utf8"), context, { filename: apiPath });
  return { api: context.WatchersDiscoveryApi, requests, storage };
}

test("followed releases use the library artists and the artist overview query, then cache", async () => {
  const fetched = [];
  const artists = [
    { type: "artist", uri: "spotify:artist:a", name: "Artist A", images: [{ url: "https://i.scdn.co/image/a", width: 300 }] },
    { type: "artist", uri: "spotify:artist:b", name: "Artist B", images: [] },
    { type: "artist", uri: "spotify:artist:c", name: "Artist C", images: [] }
  ];

  const { api, requests } = loadApi({
    library: { getContents: async () => ({ items: artists, totalLength: artists.length }) },
    fetchImpl: async (url) => {
      const call = pathfinderCall(String(url));
      fetched.push(call);
      assert.equal(call.operation, "queryArtistOverview");
      assert.equal(call.hash, "hash-overview");
      assert.equal(call.variables.locale, "");
      if (call.variables.uri === "spotify:artist:a") return jsonResponse(overviewBody([release("shared", 5), release("a-recent", 10)]));
      if (call.variables.uri === "spotify:artist:b") throw new Error("artist b is unavailable");
      return jsonResponse(overviewBody([release("shared", 3), release("c-old", 200)]));
    }
  });

  const result = await api.followedReleases(90);

  assert.equal(result.artistCount, 3);
  assert.equal(result.failures, 1);
  assert.equal(result.truncated, false);
  assert.deepEqual(Array.from(result.items, (item) => item.id).sort(), ["a-recent", "shared"]);
  assert.ok(result.items.every((item) => item.kind === "album"));
  assert.ok(result.items.every((item) => item.artistNames.length > 0));
  assert.equal(result.items[0].id, "shared");
  assert.equal(result.items[0].release_date.length, 10);
  assert.equal(result.items[0].external_urls.spotify, "https://open.spotify.com/album/shared");
  assert.deepEqual(Array.from(requests.library[0].filters), ["1"]);
  assert.equal(requests.library[0].limit, 50);
  assert.equal(requests.library[0].offset, 0);

  const before = fetched.length;
  const cached = await api.followedReleases(90);
  // Only the artist whose lookup failed is queried again; the rest are cached.
  assert.equal(fetched.length, before + 1);
  assert.deepEqual(Array.from(cached.items, (item) => item.id).sort(), ["a-recent", "shared"]);
});

test("followed releases query artists in parallel and persist the artist cache once", async () => {
  const artistCount = 16;
  const artists = Array.from({ length: artistCount }, (_, index) => ({
    type: "artist",
    uri: `spotify:artist:${index}`,
    name: `Artist ${index}`,
    images: []
  }));
  let active = 0;
  let maxActive = 0;
  let fetches = 0;
  const storageWrites = [];

  const { api } = loadApi({
    library: { getContents: async () => ({ items: artists, totalLength: artists.length }) },
    onStorageSet: (key) => storageWrites.push(key),
    fetchImpl: async (url) => {
      const call = pathfinderCall(String(url));
      assert.equal(call.operation, "queryArtistOverview");
      fetches += 1;
      active += 1;
      maxActive = Math.max(maxActive, active);
      await new Promise(resolve => setTimeout(resolve, 5));
      active -= 1;
      const id = call.variables.uri.split(":").pop();
      return jsonResponse(overviewBody([release(`release-${id}`, 3)]));
    }
  });

  const result = await api.followedReleases(30);

  assert.equal(result.items.length, artistCount);
  assert.equal(result.failures, 0);
  assert.ok(maxActive > 3, `expected parallel artist lookups, saw ${maxActive}`);
  assert.equal(storageWrites.filter((key) => key === ARTIST_CACHE_KEY).length, 1);

  await api.followedReleases(30);
  assert.equal(fetches, artistCount, "the warm in-memory cache should not re-query artists");
});

test("played track lookup batches matches and maps request ids back to track URIs", async () => {
  const bodies = [];
  const tracks = Array.from({ length: 301 }, (_, index) => ({
    uri: `spotify:track:${index}`,
    name: `Track ${index}`,
    artists: [{ name: "Artist" }]
  }));
  tracks.push({ ...tracks[0] });

  const { api } = loadApi({
    fetchImpl: async (_url, options) => {
      const body = JSON.parse(options.body);
      bodies.push(body);
      return jsonResponse({
        success: true,
        version: 1,
        results: body.payload.records.map((record) => ({
          request_id: record.request_id,
          played: record.title === "Track 7" || record.title === "Track 250"
        }))
      });
    }
  });

  const played = await api.playedTracks(tracks);

  assert.equal(bodies.length, 2);
  assert.equal(bodies[0].action, "match");
  assert.equal(bodies[0].payload.version, 1);
  assert.equal(bodies[0].payload.records.length, 300);
  assert.equal(bodies[1].payload.records.length, 1);
  assert.ok(bodies[0].payload.records.every((record) => record.kind === "spotify"));
  assert.ok(bodies[0].payload.records.every((record) => record.artist === "Artist"));
  assert.ok(bodies[0].payload.records.every((record) => record.request_id.length <= 128));
  assert.deepEqual([...played].sort(), ["spotify:track:250", "spotify:track:7"]);
});

test("release rows match their album tracklists once and cache them", async () => {
  const operations = [];
  const matchBodies = [];

  const { api, storage } = loadApi({
    fetchImpl: async (url, options) => {
      if (options?.body) {
        const body = JSON.parse(options.body);
        matchBodies.push(body);
        return jsonResponse({
          success: true,
          version: 1,
          results: body.payload.records.map((record) => ({
            request_id: record.request_id,
            played: record.title === "Find Me" || record.title === "Second"
          }))
        });
      }
      const call = pathfinderCall(String(url));
      operations.push(call.operation);
      assert.equal(call.operation, "queryAlbumTracks");
      assert.equal(call.hash, "hash-album-tracks");
      if (call.variables.uri === "spotify:album:one") {
        return jsonResponse({
          data: {
            albumUnion: {
              tracksV2: {
                totalCount: 2,
                items: [
                  { track: { uri: "spotify:track:0000000000000000000001", name: "Find Me", artists: { items: [{ profile: { name: "Riverstone" } }] } } },
                  { track: { uri: "spotify:track:0000000000000000000002", name: "Other", artists: { items: [{ profile: { name: "Riverstone" } }] } } }
                ]
              }
            }
          }
        });
      }
      return jsonResponse({
        data: {
          albumUnion: {
            tracksV2: { totalCount: 1, items: [{ track: { uri: "spotify:track:0000000000000000000003", name: "Second", artists: { items: [{ profile: { name: "Artist B" } }] } } }] }
          }
        }
      });
    }
  });

  const albums = [
    { kind: "album", uri: "spotify:album:one", total_tracks: 2 },
    { kind: "album", uri: "spotify:album:two", total_tracks: 1 },
    { kind: "track", uri: "spotify:track:ignored" }
  ];

  const played = await api.playedReleases(albums);

  // Values come from the vm context, so compare fields rather than prototypes.
  const one = played.get("spotify:album:one");
  const two = played.get("spotify:album:two");
  assert.deepEqual([one.played, one.listened, one.total], [true, 1, 2]);
  assert.deepEqual([two.played, two.listened, two.total], [true, 1, 1]);
  assert.equal(played.has("spotify:track:ignored"), false);
  assert.equal(operations.length, 2);
  assert.equal(matchBodies.length, 1);
  assert.equal(matchBodies[0].action, "match");
  assert.deepEqual(
    Array.from(matchBodies[0].payload.records, (record) => [record.title, record.artist]).sort(),
    [["Find Me", "Riverstone"], ["Other", "Riverstone"], ["Second", "Artist B"]]
  );
  assert.ok(storage.has(ALBUM_CACHE_KEY));

  const fetched = operations.length;
  await api.playedReleases(albums);
  assert.equal(operations.length, fetched);
});

test("watchers requests surface server errors and malformed responses", async () => {
  const { api } = loadApi({
    fetchImpl: async () => jsonResponse({ success: false, error: "music store exploded" }, 500)
  });
  await assert.rejects(() => api.watchersRequest("status"), /music store exploded/);

  const { api: broken } = loadApi({
    fetchImpl: async () => ({
      ok: true,
      status: 200,
      json: async () => {
        throw new SyntaxError("Unexpected token");
      }
    })
  });
  await assert.rejects(() => broken.watchersRequest("status"), /invalid JSON \(200\)/);
});

test("radio resolves the seed playlist and normalizes its tracks", async () => {
  const { api, requests } = loadApi({
    cosmosGet: async () => ({ total: 1, mediaItems: [{ uri: "spotify:playlist:radio-1" }] }),
    playlists: {
      getContents: async () => ({
        items: [
          {
            uri: "spotify:track:seed",
            name: "Seed",
            identityTrait: {
              name: "Seed",
              contributors: [{ name: "Artist" }, { name: "Feature" }],
              contentHierarchyParent: { name: "Seed album" }
            },
            album: { name: "Seed album", images: [{ url: "spotify:image:abc123", width: 300 }] }
          },
          { uri: "spotify:album:ignored", name: "Album" },
          { uri: "spotify:track:seed", name: "Seed" },
          { uri: "spotify:track:other", name: "Other", identityTrait: { contributors: [{ name: "Other artist" }] } }
        ],
        totalLength: 4
      })
    }
  });

  const tracks = await api.radio("spotify:track:seed");

  assert.deepEqual(Array.from(tracks, (track) => track.uri), ["spotify:track:seed", "spotify:track:other"]);
  assert.ok(tracks.every((track) => track.kind === "track"));
  assert.equal(tracks[0].name, "Seed");
  assert.equal(tracks[0].album.name, "Seed album");
  assert.equal(tracks[0].album.images[0].url, "https://i.scdn.co/image/abc123");
  assert.deepEqual(Array.from(tracks[0].artists, (artist) => artist.name), ["Artist", "Feature"]);
  assert.ok(requests.cosmos[0].includes(encodeURIComponent("spotify:track:seed")), requests.cosmos[0]);
  assert.equal(requests.playlist[0].uri, "spotify:playlist:radio-1");
  assert.equal(requests.playlist[0].options.limit, 50);

  const { api: empty } = loadApi({ cosmosGet: async () => ({}) });
  await assert.rejects(() => empty.radio("spotify:track:seed"), /no radio playlist/);

  const { api: noTracks } = loadApi({
    cosmosGet: async () => ({ mediaItems: [{ uri: "spotify:playlist:radio-1" }] })
  });
  await assert.rejects(() => noTracks.radio("spotify:track:seed"), /empty or unfamiliar/);
});

test("search and artist albums use the pathfinder operations", async () => {
  const { api, requests } = loadApi({
    fetchImpl: async (url) => {
      const call = pathfinderCall(String(url));
      if (call.operation === "searchModalResults") {
        assert.equal(call.hash, "hash-search");
        assert.equal(call.variables.searchTerm, "blue monday");
        assert.equal(call.variables.includeAuthors, false);
        assert.equal(call.variables.limit, 10);
        return jsonResponse({
          data: {
            searchV2: {
              topResultsV2: {
                itemsV2: [
                  { item: { data: { __typename: "Artist", uri: "spotify:artist:1", profile: { name: "Example Artist" }, visuals: { avatarImage: { sources: [{ url: "https://i.scdn.co/image/artist", width: 320 }] } } } } },
                  { item: { data: { __typename: "Track", uri: "spotify:track:1", name: "Sample Track", artists: { items: [{ profile: { name: "Example Artist" } }] }, albumOfTrack: { name: "Example Album", coverArt: { sources: [{ url: "https://i.scdn.co/image/track", width: 300 }] } } } } },
                  { item: { data: { __typename: "Album", uri: "spotify:album:ignored", name: "Ignored" } } }
                ]
              }
            }
          }
        });
      }
      assert.equal(call.operation, "queryArtistOverview");
      assert.equal(call.variables.uri, "spotify:artist:with slash");
      return jsonResponse(overviewBody([release("one", 1), release("two", 2), release("three", 3)]));
    }
  });

  const artists = await api.search("blue monday", "artist");
  assert.equal(artists.length, 1);
  assert.equal(artists[0].uri, "spotify:artist:1");
  assert.equal(artists[0].id, "1");
  assert.equal(artists[0].images[0].url, "https://i.scdn.co/image/artist");

  const tracks = await api.search("blue monday", "track");
  assert.equal(tracks.length, 1);
  assert.equal(tracks[0].name, "Sample Track");
  assert.deepEqual(Array.from(tracks[0].artists, (artist) => artist.name), ["Example Artist"]);
  assert.equal(tracks[0].album.name, "Example Album");

  const page = await api.artistAlbums("with slash", 0);
  assert.equal(page.total, 3);
  assert.deepEqual(Array.from(page.items, (item) => item.id), ["one", "two", "three"]);
  assert.equal(page.items[0].artistNames, "");

  const next = await api.artistAlbums("with slash", 2);
  assert.deepEqual(Array.from(next.items, (item) => item.id), ["three"]);
  assert.equal(requests.fetch.filter((entry) => pathfinderCall(String(entry.url)).operation === "queryArtistOverview").length, 1);
});
