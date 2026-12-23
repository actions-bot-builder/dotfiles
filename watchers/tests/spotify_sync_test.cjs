const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

const extensionPath = join(__dirname, "..", "spotify", "Extensions", "watchers-sync.js");
const WATCHERS_URL = "http://127.0.0.1:8788/api/music";
const OUTBOX_KEY = "watchers.spotify.music.outbox.v1";
const REVISION_KEY = "watchers.spotify.music.revision";
const ROW_SELECTOR = '[data-testid="tracklist-row"], [data-encore-id="listRow"], [role="row"]';

function jsonResponse(data, status = 200) {
  return { ok: status >= 200 && status < 300, status, json: async () => data };
}

function defaultFetch(body) {
  if (body.action === "records") {
    return jsonResponse({
      success: true,
      version: 1,
      acks: body.payload.records.map((record) => record.request_id),
      revision: 2
    });
  }
  if (body.action === "match") {
    return jsonResponse({
      success: true,
      version: 1,
      results: body.payload.records.map((record) => ({ request_id: record.request_id, played: false }))
    });
  }
  return jsonResponse({ success: true, version: 1 });
}

class ClassList {
  constructor() {
    this.names = new Set();
  }

  add(...names) {
    names.forEach((name) => this.names.add(name));
  }

  remove(...names) {
    names.forEach((name) => this.names.delete(name));
  }

  contains(name) {
    return this.names.has(name);
  }

  toggle(name, force) {
    const active = force === undefined ? !this.names.has(name) : Boolean(force);
    if (active) this.names.add(name);
    else this.names.delete(name);
    return active;
  }
}

// Supports the simple selectors used by the current extension harness.
function selectorMatches(node, selector) {
  if (!node) return false;
  if (selector.startsWith("#")) return node.id === selector.slice(1);
  if (selector.startsWith(".")) return node.className.split(/\s+/).includes(selector.slice(1));
  const attribute = /^\[([\w-]+)="([^"]*)"\]$/.exec(selector);
  return attribute ? node.getAttribute(attribute[1]) === attribute[2] : false;
}

class MockNode {
  constructor(tagName = "div") {
    this.tagName = tagName.toUpperCase();
    this.id = "";
    this.className = "";
    this.textContent = "";
    this.children = [];
    this.attributes = new Map();
    this.parentNode = null;
    this.isConnected = true;
    this.classList = new ClassList();
    this.listeners = new Map();
  }

  appendChild(child) {
    child.parentNode = this;
    this.children.push(child);
    return child;
  }

  append(...children) {
    children.forEach(child => this.appendChild(child));
  }

  addEventListener(type, callback) {
    this.listeners.set(type, callback);
  }

  focus() {
    this.focused = true;
  }

  insertBefore(child, reference) {
    const index = this.children.indexOf(reference);
    if (index === -1) return this.appendChild(child);
    child.parentNode = this;
    this.children.splice(index, 0, child);
    return child;
  }

  remove() {
    if (this.parentNode) {
      this.parentNode.children = this.parentNode.children.filter((child) => child !== this);
      this.parentNode = null;
    }
    this.isConnected = false;
  }

  setAttribute(name, value) {
    this.attributes.set(name, String(value));
  }

  getAttribute(name) {
    return this.attributes.has(name) ? this.attributes.get(name) : null;
  }

  removeAttribute(name) {
    this.attributes.delete(name);
  }

  matches(selector) {
    return selectorMatches(this, selector);
  }

  querySelector(selector) {
    if (selector === '[id^="listrow-title-"]') return this.titleElement || null;
    if (selector === '[id^="listrow-subtitle-"]') return this.subtitleElement || null;
    if (selector === 'a[href*="/track/"]') return this.trackLink || null;
    if (selector === 'button[aria-label^="Pause"]') return this.pauseButton || null;
    if (selector === ".main-trackList-rowTitle") return this.nativeTitle || null;
    if (selector === ".main-trackList-rowSubTitle") return this.nativeSubtitle || null;
    for (const child of this.children) {
      if (child.matches(selector)) return child;
      const nested = child.querySelector(selector);
      if (nested) return nested;
    }
    return null;
  }

  querySelectorAll(selector) {
    if (selector === '.main-trackList-rowSubTitle a[href^="/artist/"]') return this.nativeArtistLinks || [];
    return selector === 'a[href*="/artist/"]' ? this.artistLinks || [] : [];
  }
}

function createHarness({ fetchImpl = defaultFetch, nowPlaying = true, spicetifyApis = {} } = {}) {
  let clock = 1_000;
  let nextTimer = 1;
  const timers = new Map();
  const storage = new Map();
  const playerListeners = new Map();
  const windowListeners = new Map();
  const calls = [];
  const warnings = [];
  const state = { playing: true, fetch: fetchImpl };
  let mutationCallback = null;

  const player = {
    data: {
      item: nowPlaying
        ? {
            uri: "spotify:track:seed",
            name: "Sample Track",
            artists: [{ name: "Example Artist" }]
          }
        : null
    },
    addEventListener(type, callback) {
      playerListeners.set(type, [...(playerListeners.get(type) || []), callback]);
    },
    dispatch(type) {
      for (const callback of playerListeners.get(type) || []) callback();
    },
    isPlaying() {
      return state.playing;
    }
  };

  const document = {
    head: new MockNode("head"),
    body: new MockNode("body"),
    documentElement: new MockNode("html"),
    rows: [],
    nowPlaying: null,
    getElementById(id) {
      return this.head.querySelector(`#${id}`) || this.body.querySelector(`#${id}`);
    },
    querySelector(selector) {
      const parts = selector.split(",").map((part) => part.trim());
      if (parts.some((part) => selectorMatches(this.nowPlaying, part))) return this.nowPlaying;
      return parts.map(part => this.body.querySelector(part)).find(Boolean) || null;
    },
    createElement(tagName) {
      return new MockNode(tagName);
    },
    querySelectorAll(selector) {
      return selector === ROW_SELECTOR ? this.rows : [];
    }
  };

  const window = {
    Spicetify: { Player: player, CosmosAsync: {}, ...spicetifyApis },
    addEventListener(type, callback) {
      windowListeners.set(type, [...(windowListeners.get(type) || []), callback]);
    },
    dispatch(type, event) {
      for (const callback of windowListeners.get(type) || []) callback(event);
    },
    dispatchEvent(event) {
      this.dispatch(event.type, event);
      return true;
    }
  };

  class CustomEvent {
    constructor(type, init = {}) {
      this.type = type;
      this.detail = init.detail;
    }
  }

  const context = {
    window,
    CustomEvent,
    Spicetify: window.Spicetify,
    document,
    localStorage: {
      getItem: (key) => (storage.has(key) ? storage.get(key) : null),
      setItem: (key, value) => storage.set(key, String(value))
    },
    fetch: (url, options) => {
      const body = JSON.parse(options.body);
      calls.push({ url, body });
      return state.fetch(body);
    },
    performance: { now: () => clock },
    setTimeout: (callback, delay = 0) => {
      const id = nextTimer++;
      timers.set(id, { callback, delay });
      return id;
    },
    clearTimeout: (id) => timers.delete(id),
    setInterval: (callback, delay) => {
      const id = nextTimer++;
      timers.set(id, { callback, delay });
      return id;
    },
    clearInterval: (id) => timers.delete(id),
    MutationObserver: class {
      constructor(callback) {
        this.callback = callback;
        mutationCallback = callback;
      }
      observe() {}
    },
    console: {
      warn: (...args) => warnings.push(args.join(" ")),
      error: (...args) => warnings.push(args.join(" "))
    },
    Math,
    Date
  };

  runInNewContext(readFileSync(extensionPath, "utf8"), context, { filename: extensionPath });

  let rowId = 0;
  return {
    calls,
    storage,
    warnings,
    document,
    window,
    player,
    state,
    addRow({ title, artist, playing = false }) {
      rowId += 1;
      const row = new MockNode("div");
      // Current Spotify builds carry the track URI in the row's aria labels and
      // render the text without <a href> links.
      row.setAttribute("aria-labelledby", `listrow-title-traits-list-row-spotify:track:row${rowId}`);
      row.titleElement = { textContent: title };
      row.subtitleElement = { textContent: `${artist} • Some Album` };
      if (playing) row.pauseButton = new MockNode("button");
      this.document.rows.push(row);
      return row;
    },
    addNowPlaying({ testId = "now-playing-widget-v2" } = {}) {
      const widget = new MockNode("div");
      widget.className = "main-nowPlayingWidget-nowPlaying";
      widget.setAttribute("data-testid", testId);
      const actions = new MockNode("div");
      actions.className = "main-nowPlayingWidget-actionButtonWrapper";
      widget.appendChild(actions);
      this.document.nowPlaying = widget;
      return widget;
    },
    nowPlayingBadge() {
      const widget = this.document.nowPlaying;
      return widget ? widget.querySelector(".watchers-now-playing-badge") : null;
    },
    nowPlayingBadges() {
      const widget = this.document.nowPlaying;
      return widget ? widget.children.filter((child) => child.matches(".watchers-now-playing-badge")) : [];
    },
    // Simulates a DOM mutation so the extension's observer rescans.
    mutate() {
      if (mutationCallback) mutationCallback();
    },
    addNativeRow({ title, artist }) {
      const row = new MockNode("div");
      // Native playlist/album tracklists render main-trackList-* markup only.
      row.nativeTitle = { textContent: title };
      row.nativeSubtitle = { textContent: artist };
      row.nativeArtistLinks = artist.split(",").map((name) => ({ textContent: name.trim() }));
      this.document.rows.push(row);
      return row;
    },
    advance(ms) {
      clock += ms;
    },
    runDelay(delay) {
      const due = [...timers].filter(([, timer]) => timer.delay === delay);
      for (const [id, timer] of due) {
        timers.delete(id);
        timer.callback();
      }
      return due.length;
    },
    async flush() {
      for (let index = 0; index < 4; index++) {
        await new Promise((resolve) => setImmediate(resolve));
      }
    }
  };
}

function outbox(harness) {
  return JSON.parse(harness.storage.get(OUTBOX_KEY) || "[]");
}

test("queues a play after the listen threshold and clears it once Watchers acknowledges", async () => {
  const harness = createHarness();
  await harness.flush();

  assert.equal(harness.calls.length, 0);
  harness.advance(3_000);
  assert.equal(harness.runDelay(3_010), 1);
  await harness.flush();

  assert.equal(harness.calls.length, 1);
  const [request] = harness.calls;
  assert.equal(request.url, WATCHERS_URL);
  assert.equal(request.body.action, "records");
  assert.equal(request.body.payload.version, 1);
  assert.equal(request.body.payload.records.length, 1);
  assert.equal(request.body.payload.records[0].track_id, "spotify:sample track::example artist");
  assert.equal(typeof request.body.payload.records[0].day, "number");
  assert.deepEqual(outbox(harness), []);
  assert.ok(Number(harness.storage.get(REVISION_KEY)) > 0);

  harness.advance(5_000);
  harness.player.dispatch("onprogress");
  assert.equal(harness.runDelay(3_010), 0);
  await harness.flush();
  assert.equal(harness.calls.length, 1);
  assert.deepEqual(outbox(harness), []);
});

test("marks the played row immediately instead of waiting for the next server match", async () => {
  const harness = createHarness({
    fetchImpl: (body) => {
      if (body.action === "match") {
        return jsonResponse({
          success: true,
          version: 1,
          results: body.payload.records.map((record) => ({ request_id: record.request_id, played: false }))
        });
      }
      return defaultFetch(body);
    }
  });
  let changes = 0;
  harness.window.addEventListener("watchers-music-changed", () => { changes += 1; });
  const row = harness.addNativeRow({ title: "Sample Track", artist: "Example Artist" });

  harness.runDelay(180);
  await harness.flush();
  assert.equal(row.getAttribute("data-watchers-played"), null);

  harness.advance(3_000);
  assert.equal(harness.runDelay(3_010), 1);
  await harness.flush();

  assert.equal(row.getAttribute("data-watchers-played"), "1");
  assert.ok(row.classList.contains("spotify-played-row"));
  assert.ok(Number(harness.storage.get(REVISION_KEY)) > 0);
  assert.equal(changes, 1);
});

test("keeps the outbox while Watchers is offline and drains it on the periodic retry", async () => {
  const harness = createHarness({
    fetchImpl: () => {
      throw new Error("connection refused");
    }
  });
  await harness.flush();

  harness.advance(3_000);
  harness.runDelay(3_010);
  await harness.flush();

  assert.equal(outbox(harness).length, 1);
  assert.match(harness.warnings.join("\n"), /queued until Watchers is available/);

  harness.state.fetch = defaultFetch;
  harness.runDelay(30_000);
  await harness.flush();

  assert.deepEqual(outbox(harness), []);
  assert.equal(harness.calls.at(-1).body.action, "records");
});

test("marks listened rows from listrow ids, caches the result and refreshes on publish", async () => {
  const harness = createHarness({
    fetchImpl: (body) =>
      jsonResponse({
        success: true,
        version: 1,
        results: body.payload.records.map((record) => ({
          request_id: record.request_id,
          played: record.title === "Sample Track" && record.artist === "Example Artist"
        }))
      })
  });
  const listened = harness.addRow({ title: "Sample Track", artist: "Example Artist", playing: true });
  const unheard = harness.addRow({ title: "Another Sample Track", artist: "Example Artist" });

  harness.runDelay(180);
  await harness.flush();

  assert.ok(listened.classList.contains("spotify-played-row"));
  assert.equal(listened.getAttribute("data-watchers-played"), "1");
  assert.ok(listened.classList.contains("spotify-currently-playing"));
  assert.equal(unheard.classList.contains("spotify-played-row"), false);
  assert.equal(unheard.getAttribute("data-watchers-played"), null);

  const matches = () => harness.calls.filter((call) => call.body.action === "match");
  assert.equal(matches().length, 1);
  assert.equal(matches()[0].body.payload.records.length, 2);
  assert.deepEqual(
    Array.from(matches()[0].body.payload.records, (record) => [record.title, record.artist]),
    [["Sample Track", "Example Artist"], ["Another Sample Track", "Example Artist"]]
  );

  harness.runDelay(180);
  await harness.flush();
  assert.equal(matches().length, 1);

  harness.storage.set(REVISION_KEY, String(Date.now()));
  harness.window.dispatch("storage", { key: REVISION_KEY });
  harness.runDelay(180);
  await harness.flush();
  assert.equal(matches().length, 2);
});

test("marks native trackList rows that carry no listrow ids", async () => {
  const harness = createHarness({
    nowPlaying: false,
    fetchImpl: (body) =>
      jsonResponse({
        success: true,
        version: 1,
        results: body.payload.records.map((record) => ({
          request_id: record.request_id,
          played: record.title === "Find Me"
        }))
      })
  });
  const listened = harness.addNativeRow({ title: "Find Me", artist: "Riverstone" });
  const unheard = harness.addNativeRow({ title: "Abort the Mission", artist: "LukHash" });

  harness.runDelay(180);
  await harness.flush();

  assert.ok(listened.classList.contains("spotify-played-row"));
  assert.equal(listened.getAttribute("data-watchers-played"), "1");
  assert.equal(unheard.classList.contains("spotify-played-row"), false);
  assert.equal(unheard.getAttribute("data-watchers-played"), null);

  const [match] = harness.calls.filter((call) => call.body.action === "match");
  assert.deepEqual(
    Array.from(match.body.payload.records, (record) => [record.title, record.artist]),
    [["Find Me", "Riverstone"], ["Abort the Mission", "LukHash"]]
  );
});

test("tags the playback bar for tracks already in Watchers history", async () => {
  const harness = createHarness({
    fetchImpl: (body) =>
      jsonResponse({
        success: true,
        version: 1,
        results: body.payload.records.map((record) => ({
          request_id: record.request_id,
          played: record.title === "Sample Track"
        }))
      })
  });
  const widget = harness.addNowPlaying();

  harness.runDelay(180);
  await harness.flush();

  const badge = harness.nowPlayingBadge();
  assert.ok(badge, "the playback bar gets a LISTENED badge");
  assert.equal(badge.textContent, "LISTENED");
  assert.ok(badge.classList.contains("watchers-now-playing-badge--visible"));
  assert.equal(widget.getAttribute("data-watchers-now-playing"), "1");

  const matches = harness.calls.filter((call) => call.body.action === "match");
  assert.equal(matches.length, 1);
  assert.deepEqual(
    Array.from(matches[0].body.payload.records, (record) => [record.title, record.artist]),
    [["Sample Track", "Example Artist"]]
  );
});

test("marks the playback bar as soon as the play is recorded and clears it on song change", async () => {
  const harness = createHarness({
    fetchImpl: (body) =>
      jsonResponse({
        success: true,
        version: 1,
        results: body.payload.records.map((record) => ({ request_id: record.request_id, played: false }))
      })
  });
  const widget = harness.addNowPlaying();

  harness.runDelay(180);
  await harness.flush();
  assert.equal(harness.nowPlayingBadge().classList.contains("watchers-now-playing-badge--visible"), false);
  assert.equal(widget.getAttribute("data-watchers-now-playing"), null);

  harness.advance(3_000);
  assert.equal(harness.runDelay(3_010), 1);
  await harness.flush();
  assert.ok(harness.nowPlayingBadge().classList.contains("watchers-now-playing-badge--visible"));
  assert.equal(widget.getAttribute("data-watchers-now-playing"), "1");

  harness.player.data.item = {
    uri: "spotify:track:next",
    name: "Fight or Flight",
    artists: [{ name: "Kick Puncher" }]
  };
  harness.player.dispatch("songchange");
  assert.equal(harness.nowPlayingBadge().classList.contains("watchers-now-playing-badge--visible"), false);
  assert.equal(widget.getAttribute("data-watchers-now-playing"), null);
});

test("keeps a single tag when Spotify re-renders the playback bar", async () => {
  const harness = createHarness({
    fetchImpl: (body) =>
      jsonResponse({
        success: true,
        version: 1,
        results: body.payload.records.map((record) => ({ request_id: record.request_id, played: true }))
      })
  });
  harness.addNowPlaying();

  harness.runDelay(180);
  await harness.flush();
  assert.equal(harness.nowPlayingBadges().length, 1);

  // React replaces the widget element on re-render, dropping the injected tag.
  harness.document.nowPlaying.remove();
  const widget = harness.addNowPlaying();
  harness.mutate();
  harness.runDelay(180);
  await harness.flush();

  assert.equal(harness.nowPlayingBadges().length, 1, "the tag is recreated, not duplicated");
  assert.equal(harness.nowPlayingBadge().parentNode, widget);
  assert.ok(harness.nowPlayingBadge().classList.contains("watchers-now-playing-badge--visible"));
  assert.equal(widget.getAttribute("data-watchers-now-playing"), "1");

  // Repeated scans reuse the cached match and keep a single tag.
  harness.mutate();
  harness.runDelay(180);
  await harness.flush();
  assert.equal(harness.nowPlayingBadges().length, 1);
  assert.equal(harness.calls.filter((call) => call.body.action === "match").length, 1);
});

test("matches the now-playing track once when it is also a tracklist row", async () => {
  const harness = createHarness({
    fetchImpl: (body) =>
      jsonResponse({
        success: true,
        version: 1,
        results: body.payload.records.map((record) => ({ request_id: record.request_id, played: true }))
      })
  });
  harness.addNowPlaying();
  const row = harness.addNativeRow({ title: "Sample Track", artist: "Example Artist" });

  harness.runDelay(180);
  await harness.flush();

  assert.ok(harness.nowPlayingBadge().classList.contains("watchers-now-playing-badge--visible"));
  assert.equal(row.getAttribute("data-watchers-played"), "1");

  const matches = harness.calls.filter((call) => call.body.action === "match");
  assert.equal(matches.length, 1);
  assert.deepEqual(
    Array.from(matches[0].body.payload.records, (record) => [record.title, record.artist]),
    [["Sample Track", "Example Artist"]]
  );
});

test("refreshes the playback bar when another document publishes a history revision", async () => {
  const harness = createHarness({
    fetchImpl: (body) =>
      jsonResponse({
        success: true,
        version: 1,
        results: body.payload.records.map((record) => ({ request_id: record.request_id, played: false }))
      })
  });
  harness.addNowPlaying();

  harness.runDelay(180);
  await harness.flush();
  assert.equal(harness.nowPlayingBadge().classList.contains("watchers-now-playing-badge--visible"), false);

  harness.state.fetch = (body) =>
    jsonResponse({
      success: true,
      version: 1,
      results: body.payload.records.map((record) => ({ request_id: record.request_id, played: true }))
    });
  harness.storage.set(REVISION_KEY, String(Date.now()));
  harness.window.dispatch("storage", { key: REVISION_KEY });
  harness.runDelay(180);
  await harness.flush();

  assert.ok(harness.nowPlayingBadge().classList.contains("watchers-now-playing-badge--visible"));
  assert.equal(harness.document.nowPlaying.getAttribute("data-watchers-now-playing"), "1");
  assert.equal(harness.calls.filter((call) => call.body.action === "match").length, 2);
});

// All three selectors the extension accepts must resolve the playback bar.
for (const testId of ["now-playing-widget-v2", "now-playing-widget"]) {
  test(`tags the playback bar rendered with data-testid=${testId}`, async () => {
    const harness = createHarness({
      fetchImpl: (body) =>
        jsonResponse({
          success: true,
          version: 1,
          results: body.payload.records.map((record) => ({ request_id: record.request_id, played: true }))
        })
    });
    const widget = harness.addNowPlaying({ testId });

    harness.runDelay(180);
    await harness.flush();

    assert.ok(harness.nowPlayingBadge());
    assert.equal(widget.getAttribute("data-watchers-now-playing"), "1");
  });
}

test("ignores rows without a track uri", async () => {
  const harness = createHarness({ nowPlaying: false });
  const row = new MockNode("div");
  row.titleElement = { textContent: "Liked Songs" };
  row.subtitleElement = { textContent: "Playlist • HKOlm" };
  harness.document.rows.push(row);

  harness.runDelay(180);
  await harness.flush();

  assert.equal(harness.calls.filter((call) => call.body.action === "match").length, 0);
  assert.equal(row.classList.contains("spotify-played-row"), false);
});

test("the Discovery topbar fills the center pane and restores it on navigation or close", () => {
  let toggle;
  let button;
  let onNavigate;
  let renders = 0;
  let unmounts = 0;
  const { document } = createHarness({
    spicetifyApis: {
      Topbar: {
        Button: class {
          constructor(label, icon, onClick) {
            assert.equal(label, "Watchers Discovery");
            assert.match(icon, /<svg/);
            this.element = new MockNode("div");
            this.button = new MockNode("button");
            button = this.button;
            toggle = () => onClick(this);
          }
        }
      },
      React: {
        Component: class {},
        createElement: (type, props, child) => ({ type, props, child })
      },
      ReactDOM: {
        createRoot: () => ({
          render(element) {
            renders++;
            assert.equal(element.child.type.name, "WatchersDiscovery");
          },
          unmount() { unmounts++; }
        })
      },
      Platform: { History: { listen(listener) {
        onNavigate = listener;
        return () => { onNavigate = null; };
      } } }
    }
  });

  const center = new MockNode();
  center.id = "main-view";
  const nativePage = center.appendChild(new MockNode("main"));
  const playbackBar = new MockNode("aside");
  document.body.append(center, playbackBar);

  assert.equal(renders, 0);
  toggle();
  const pane = document.getElementById("watchers-discovery-pane");
  assert.equal(pane.parentNode, center);
  assert.equal(playbackBar.parentNode, document.body);
  assert.equal(center.classList.contains("watchers-discovery-active"), true);
  assert.equal(button.getAttribute("aria-pressed"), "true");
  assert.equal(renders, 1);
  onNavigate();
  assert.equal(unmounts, 1);
  assert.deepEqual(center.children, [nativePage]);
  assert.equal(center.classList.contains("watchers-discovery-active"), false);
  assert.equal(button.getAttribute("aria-pressed"), "false");
  assert.equal(onNavigate, null);
  assert.equal(button.focused, undefined);

  toggle();
  toggle();
  assert.deepEqual(center.children, [nativePage]);
  assert.equal(unmounts, 2);
  assert.equal(button.focused, true);
});
