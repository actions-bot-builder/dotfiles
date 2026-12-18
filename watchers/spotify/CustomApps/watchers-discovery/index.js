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
