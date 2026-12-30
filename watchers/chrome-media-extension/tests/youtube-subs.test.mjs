import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import vm from "node:vm";

const backgroundSource = readFileSync(new URL("../background.js", import.meta.url), "utf8");
const popupSource = readFileSync(new URL("../popup.js", import.meta.url), "utf8");
const syncSource = readFileSync(new URL("../youtube_tracker_sync.js", import.meta.url), "utf8");
const trackerLibrarySource = readFileSync(new URL("../youtube_tracker_lib.js", import.meta.url), "utf8");

function makeStorage(initial = {}) {
  const data = new Map(Object.entries(initial).map(([k, v]) => [k, structuredClone(v)]));
  const listeners = new Set();
  const writes = [];
  return {
    data,
    writes,
    listeners,
    api: {
      async get(keys) {
        const out = {};
        if (typeof keys === "string") {
          if (data.has(keys)) out[keys] = structuredClone(data.get(keys));
        } else if (Array.isArray(keys)) {
          for (const k of keys) if (data.has(k)) out[k] = structuredClone(data.get(k));
        } else if (keys && typeof keys === "object") {
          for (const [k, fallback] of Object.entries(keys)) {
            out[k] = data.has(k) ? structuredClone(data.get(k)) : structuredClone(fallback);
          }
        }
        return out;
      },
      async set(obj) {
        const changes = {};
        for (const [k, v] of Object.entries(obj)) {
          writes.push({ key: k, value: structuredClone(v) });
          const oldValue = data.has(k) ? structuredClone(data.get(k)) : undefined;
          data.set(k, structuredClone(v));
          changes[k] = { oldValue, newValue: structuredClone(v) };
        }
        for (const fn of listeners) fn(changes, "local");
      },
      async remove(keys) {
        const list = Array.isArray(keys) ? keys : [keys];
        for (const k of list) data.delete(k);
      }
    },
    onChanged: {
      addListener(fn) { listeners.add(fn); }
    }
  };
}

function loadBackground({ fetchImpl = async () => ({ ok: false, status: 500 }), storage = makeStorage() } = {}) {
  const context = vm.createContext({
    importScripts: () => vm.runInContext(trackerLibrarySource, context, { filename: "youtube_tracker_lib.js" }),
    console,
    URL,
    URLSearchParams,
    TextEncoder,
    setTimeout,
    clearTimeout,
    fetch: fetchImpl,
    chrome: {
      runtime: {
        id: "test-ext",
        getURL: (p) => `chrome-extension://test-ext/${p}`,
        connectNative: () => ({ onMessage: { addListener() {} }, onDisconnect: { addListener() {} }, postMessage() {} }),
        onMessage: { addListener() {} },
        onStartup: { addListener() {} },
        onInstalled: { addListener() {} }
      },
      storage: { local: storage.api, onChanged: storage.onChanged },
      tabs: { onRemoved: { addListener() {} }, onUpdated: { addListener() {} }, query: async () => [], sendMessage: async () => {} },
      windows: { update() {} },
      alarms: { create() {}, onAlarm: { addListener() {} } },
      action: { setBadgeText() {}, setBadgeBackgroundColor() {} }
    }
  });
  vm.runInContext(backgroundSource, context, { filename: "background.js" });
  return { context, storage };
}

function loadSync({ localInitial = null, storage = makeStorage() } = {}) {
  const localValues = new Map(
    Object.entries(localInitial || {}).map(([key, value]) => [key, JSON.stringify(value)])
  );
  const localWrites = [];
  let messageHandler = null;
  const windowListeners = new Set();
  const windowObject = {
    location: { origin: "https://www.youtube.com" },
    addEventListener(type, callback) {
      if (type === "message") windowListeners.add(callback);
    },
    removeEventListener(type, callback) {
      if (type === "message") windowListeners.delete(callback);
    },
    postMessage(data, origin) {
      if (origin !== this.location.origin) return;
      queueMicrotask(() => {
        for (const callback of [...windowListeners]) {
          callback({ source: windowObject, origin, data });
        }
      });
    },
  };
  const localStorage = {
    getItem: (key) => localValues.has(key) ? localValues.get(key) : null,
    setItem: (key, value) => {
      localWrites.push(JSON.parse(value));
      localValues.set(key, String(value));
    },
    removeItem: (key) => localValues.delete(key)
  };
  let context;
  const contextRuntime = {
    async sendMessage(message) {
      if (message?.type !== "youtube_tracker_operation") return { ok: false, error: "Unexpected message" };
      const tracker = context.WatchersYouTubeTracker;
      const key = tracker.STORAGE_KEY;
      const current = tracker.normalize(storage.data.has(key) ? storage.data.get(key) : undefined);
      if (message.operation === "get") return { ok: true, state: current };
      if (!tracker.canWrite(current)) return { ok: false, error: "Unsupported tracker revision." };
      const next = message.operation === "merge"
        ? tracker.merge(current, message.state)
        : tracker.mark(current, message.videoId, message.operation);
      const state = next || current;
      await storage.api.set({ [key]: state });
      return { ok: true, state };
    },
    onMessage: {
      addListener(fn) { messageHandler = fn; }
    }
  };
  context = vm.createContext({
    localStorage,
    window: windowObject,
    URL,
    setTimeout,
    clearTimeout,
    chrome: {
      storage: { local: storage.api, onChanged: storage.onChanged },
      runtime: contextRuntime
    }
  });
  vm.runInContext(trackerLibrarySource, context, { filename: "youtube_tracker_lib.js" });
  vm.runInContext(syncSource, context, { filename: "youtube_tracker_sync.js" });
  return {
    storage,
    localWrites,
    getLocal: (key = context.WatchersYouTubeTracker.STORAGE_KEY) =>
      localValues.has(key) ? JSON.parse(localValues.get(key)) : null,
    requestPageOperation: (operation, videoId) =>
      context.WatchersYouTubeTracker.createPageBridge(windowObject, windowObject.location.origin, 200)
        .request(operation, videoId),
    pull() {
      return new Promise((resolve) => {
        messageHandler({ type: "yt_tracker_pull" }, {}, resolve);
      });
    }
  };
}

function makeFakeEl(tag = "div", id = "") {
  const listeners = new Map();
  const classes = new Set();
  const el = {
    tagName: tag.toUpperCase(),
    id,
    className: "",
    dataset: {},
    children: [],
    _text: "",
    href: "",
    src: "",
    title: "",
    alt: "",
    loading: "",
    disabled: false,
    hidden: false,
    checked: false,
    value: "",
    classList: {
      add: (...names) => names.forEach((n) => classes.add(n)),
      remove: (...names) => names.forEach((n) => classes.delete(n)),
      contains: (n) => classes.has(n)
    },
    get textContent() { return this._text; },
    set textContent(v) {
      this._text = String(v);
      if (v === "") this.children = [];
    },
    appendChild(child) {
      if (child && child.isFragment) {
        this.children.push(...child.children);
        return child;
      }
      this.children.push(child);
      return child;
    },
    querySelector(sel) {
      if (sel === ":scope > .yt-badge") {
        return this.children.find((c) => c.className === "yt-badge") || null;
      }
      return null;
    },
    addEventListener(type, fn) {
      if (!listeners.has(type)) listeners.set(type, []);
      listeners.get(type).push(fn);
    },
    dispatch(type, event = {}) {
      const evt = {
        preventDefault() {},
        stopPropagation() {},
        ...event
      };
      for (const fn of listeners.get(type) || []) fn(evt);
    }
  };
  return el;
}

function loadPopup({ videos = [], tracker = {}, youtubeTabs = [], onMessage } = {}) {
  const storage = makeStorage({
    yt_subscriptions_cache_v2: { videos, updated_at_ms: Date.now() },
    yt_subs_tracker_v2: tracker
  });
  const els = new Map();
  const ids = [
    "volume", "volume-value", "site", "status", "reset",
    "spotify-download", "spotify-download-status",
    "keyjump-activation-shortcut", "keyjump-new-tab-shortcut",
    "keyjump-auto-trigger", "keyjump-activate-new-tab",
    "keyjump-ignore-while-input-focused", "keyjump-config-status",
    "yt-subs-list", "yt-subs-status", "yt-refresh", "yt-sync", "yt-counts", "popout-btn"
  ];
  for (const id of ids) els.set(id, makeFakeEl("div", id));

  const docListeners = new Map();
  const winListeners = new Map();
  const createdTabs = [];
  const runtimeMessages = [];
  const tabMessages = [];
  const timers = new Map();
  let nextTimer = 1;

  const fakeSetTimeout = (fn, ms) => {
    const id = nextTimer++;
    timers.set(id, { fn, ms });
    return id;
  };
  const fakeClearTimeout = (id) => timers.delete(id);

  const document = {
    visibilityState: "visible",
    documentElement: makeFakeEl("html"),
    getElementById: (id) => els.get(id) || null,
    createElement: (tag) => makeFakeEl(tag),
    createDocumentFragment: () => ({ isFragment: true, children: [], appendChild(c) { this.children.push(c); } }),
    addEventListener(type, fn) {
      if (!docListeners.has(type)) docListeners.set(type, []);
      docListeners.get(type).push(fn);
    }
  };

  const context = vm.createContext({
    document,
    location: { search: "" },
    navigator: { platform: "Linux" },
    URL,
    URLSearchParams,
    setTimeout: fakeSetTimeout,
    clearTimeout: fakeClearTimeout,
    window: {
      close() {},
      addEventListener(type, fn) {
        if (!winListeners.has(type)) winListeners.set(type, []);
        winListeners.get(type).push(fn);
      }
    },
    chrome: {
      storage: { local: storage.api, onChanged: storage.onChanged },
      runtime: {
        getURL: (p) => `chrome-extension://test-ext/${p}`,
        async sendMessage(msg) {
          runtimeMessages.push(msg);
          if (onMessage) return onMessage(msg);
          if (msg.type === "youtube_tracker_operation") {
            const Tracker = context.WatchersYouTubeTracker;
            const current = storage.data.has(Tracker.STORAGE_KEY)
              ? Tracker.normalize(storage.data.get(Tracker.STORAGE_KEY))
              : Tracker.empty();
            const legacy = storage.data.get(Tracker.LEGACY_STORAGE_KEY);
            const state = legacy ? Tracker.merge(current, legacy) : current;
            if (msg.operation === "get") {
              if (legacy) {
                await storage.api.set({ [Tracker.STORAGE_KEY]: state });
                await storage.api.remove(Tracker.LEGACY_STORAGE_KEY);
              }
              return { ok: true, state };
            }
            const next = msg.operation === "reset"
              ? Tracker.reset(state, msg.videoId)
              : Tracker.mark(state, msg.videoId, msg.operation);
            const finalState = next || state;
            await storage.api.set({ [Tracker.STORAGE_KEY]: finalState });
            return { ok: true, state: finalState };
          }
          if (msg.type === "youtube_badge_refresh") return { ok: true };
          if (msg.type === "youtube_subscriptions_get") return { ok: true, videos };
          return { ok: false, error: "unhandled" };
        }
      },
      tabs: {
        query: async (q) => (q?.url ? youtubeTabs : [{ id: 1, url: "https://example.com" }]),
        get: async () => ({ id: 1, url: "https://example.com" }),
        create: async (opts) => { createdTabs.push(opts); },
        sendMessage: async (tabId, msg) => {
          tabMessages.push({ tabId, msg });
          return { ok: true };
        }
      },
      windows: { create: async () => {} }
    }
  });

  vm.runInContext(trackerLibrarySource, context, { filename: "youtube_tracker_lib.js" });
  vm.runInContext(popupSource, context, { filename: "popup.js" });

  const flushTimers = (ms = 500) => {
    for (const [id, t] of [...timers.entries()]) {
      if (t.ms <= ms) {
        timers.delete(id);
        t.fn();
      }
    }
  };

  return {
    els,
    storage,
    createdTabs,
    runtimeMessages,
    tabMessages,
    timers,
    flushTimers,
    fireWindow(type) { for (const fn of winListeners.get(type) || []) fn(); },
    fireDocument(type) { for (const fn of docListeners.get(type) || []) fn(); },
    ytCards: () => els.get("yt-subs-list").children
  };
}

const settled = () => new Promise((r) => setImmediate(r));

test("extractYtInitialData handles escaped quotes, braces, and }); inside JSON strings", () => {
  const { context } = loadBackground();
  const data = { note: 'close }); here { "nested" \\ end', ok: true };
  const html = `<script>var ytInitialData = ${JSON.stringify(data)};</script>`;
  const parsed = context.extractYtInitialData(html);
  assert.equal(parsed.ok, true);
  assert.equal(parsed.note, data.note);
});

test("parseYouTubeSubscriptionHtml extracts lockupViewModel, legacy renderers, ignores shorts/playlists, survives sibling reelShelfRenderer, and sorts newest-first", () => {
  const { context } = loadBackground();
  const data = {
    contents: {
      twoColumnBrowseResultsRenderer: {
        tabs: [{
          tabRenderer: {
            content: {
              richGridRenderer: {
                contents: [
                  {
                    richItemRenderer: {
                      content: {
                        lockupViewModel: {
                          contentId: "vidOLD00001",
                          contentType: "LOCKUP_CONTENT_TYPE_VIDEO",
                          contentImage: {
                            thumbnailViewModel: {
                              image: { sources: [{ url: "//i.ytimg.com/vi/vidOLD00001/mqdefault.jpg", width: 320 }] },
                              overlays: [{ thumbnailBottomOverlayViewModel: { badges: [{ thumbnailBadgeViewModel: { text: "12:34" } }] } }]
                            }
                          },
                          metadata: {
                            lockupMetadataViewModel: {
                              title: { content: "Older Video" },
                              image: {
                                decoratedAvatarViewModel: {
                                  a11yLabel: "Go to channel Empty Row Author",
                                  rendererContext: {
                                    commandContext: {
                                      onTap: { innertubeCommand: { commandMetadata: { webCommandMetadata: { url: "/@emptyrow" } } } }
                                    }
                                  }
                                }
                              },
                              metadata: {
                                contentMetadataViewModel: {
                                  metadataRows: [
                                    { metadataParts: [{ text: {} }] },
                                    { metadataParts: [{ text: { content: "10K views" } }, { text: { content: "2 days ago" } }] }
                                  ]
                                }
                              }
                            }
                          }
                        }
                      }
                    }
                  },
                  {
                    // Sibling reelShelfRenderer must NOT drop the adjacent videoRenderer.
                    reelShelfRenderer: { items: [] },
                    videoRenderer: {
                      videoId: "vidNEW00002",
                      title: { runs: [{ text: "Newest Legacy" }] },
                      ownerText: { runs: [{ text: "Legacy Chan", navigationEndpoint: { browseEndpoint: { canonicalBaseUrl: "/@legacy" } } }] },
                      publishedTimeText: { simpleText: "20m ago" },
                      lengthText: { simpleText: "5:00" },
                      thumbnail: { thumbnails: [{ url: "https://i.ytimg.com/vi/vidNEW00002/mqdefault.jpg", width: 320 }] }
                    }
                  },
                  {
                    lockupViewModel: {
                      contentId: "vidFALL0003",
                      contentType: "LOCKUP_CONTENT_TYPE_VIDEO",
                      metadata: {
                        lockupMetadataViewModel: {
                          title: {},
                          metadata: { contentMetadataViewModel: { metadataRows: [{ metadataParts: [{ text: { content: "Fallback Chan" } }, { text: { content: "hace 2 horas" } }] }] } }
                        }
                      },
                      rendererContext: { accessibilityContext: { label: "Fallback Accessible Title" } }
                    }
                  },
                  {
                    compactVideoRenderer: {
                      videoId: "vidCMP00004",
                      title: { simpleText: "Compact Video" },
                      shortBylineText: { runs: [{ text: "Compact Chan" }] },
                      publishedTimeText: { simpleText: "há 3 horas" }
                    }
                  },
                  {
                    lockupViewModel: {
                      contentId: "PLPLAYLIST1",
                      contentType: "LOCKUP_CONTENT_TYPE_PLAYLIST",
                      metadata: { lockupMetadataViewModel: { title: { content: "Skip Playlist" } } }
                    }
                  },
                  {
                    shortsLockupViewModel: {
                      entityId: "shorts-shelf-item-vidSHORT005",
                      accessibilityText: "Skip Short"
                    }
                  }
                ]
              }
            }
          }
        }]
      }
    }
  };
  const html = `<script>var ytInitialData = ${JSON.stringify(data)};</script>`;
  const videos = JSON.parse(JSON.stringify(context.parseYouTubeSubscriptionHtml(html)));
  assert.deepEqual(videos.map((v) => v.videoId), ["vidNEW00002", "vidFALL0003", "vidCMP00004", "vidOLD00001"]);
  assert.equal(videos[3].author, "Empty Row Author");
  assert.equal(videos[3].authorUrl, "https://www.youtube.com/@emptyrow");
  assert.equal(videos[3].thumbnailUrl, "https://i.ytimg.com/vi/vidOLD00001/mqdefault.jpg");
  assert.equal(videos[3].duration, "12:34");
  assert.equal(videos[1].title, "Fallback Accessible Title");
  assert.equal(videos[0].author, "Legacy Chan");
});

test("parseYouTubeSubscriptionHtml keeps real Today shelf videos while skipping Most relevant, horizontal carousels, shorts, and ads", () => {
  const { context } = loadBackground();
  const data = {
    contents: {
      twoColumnBrowseResultsRenderer: {
        tabs: [{
          tabRenderer: {
            selected: true,
            content: {
              richGridRenderer: {
                contents: [
                  {
                    richSectionRenderer: {
                      content: {
                        richShelfRenderer: {
                          title: { runs: [{ text: "Today" }] },
                          contents: [
                            {
                              richItemRenderer: {
                                content: {
                                  lockupViewModel: {
                                    contentId: "vidSHELF001",
                                    contentType: "LOCKUP_CONTENT_TYPE_VIDEO",
                                    metadata: {
                                      lockupMetadataViewModel: {
                                        title: { content: "Shelf Video" },
                                        metadata: { contentMetadataViewModel: { metadataRows: [{ metadataParts: [{ text: { content: "Shelf Chan" } }] }, { metadataParts: [{ text: { content: "1 hour ago" } }] }] } }
                                      }
                                    }
                                  }
                                }
                              }
                            },
                            {
                              reelShelfRenderer: {
                                items: [{ videoRenderer: { videoId: "vidSHORT002", title: { simpleText: "Skip Short" } } }]
                              }
                            },
                            {
                              adSlotRenderer: {
                                videoRenderer: { videoId: "vidAD000003", title: { simpleText: "Skip Ad" } }
                              }
                            }
                          ]
                        }
                      }
                    }
                  },
                  {
                    richSectionRenderer: {
                      content: {
                        richShelfRenderer: {
                          title: { runs: [{ text: "Most relevant" }] },
                          contents: [{ videoRenderer: { videoId: "vidPROMO005", title: { simpleText: "Skip Promoted" }, publishedTimeText: { simpleText: "2 minutes ago" } } }]
                        }
                      }
                    }
                  },
                  {
                    horizontalListRenderer: {
                      items: [{
                        videoCardRenderer: {
                          videoId: "vidCARD0004",
                          headline: { simpleText: "Skip Carousel" },
                          shortBylineText: { runs: [{ text: "Card Chan" }] },
                          publishedTimeText: { simpleText: "30 minutes ago" }
                        }
                      }]
                    }
                  }
                ]
              }
            }
          }
        }]
      }
    }
  };
  const html = `<script>var ytInitialData = ${JSON.stringify(data)};</script>`;
  const videos = JSON.parse(JSON.stringify(context.parseYouTubeSubscriptionHtml(html)));
  assert.deepEqual(videos.map((v) => v.videoId), ["vidSHELF001"]);
  assert.equal(videos[0].title, "Shelf Video");
});

test("fetchYouTubeSubscriptions bypasses HTTP cache, errors instead of fake placeholders, and never auto-ACKs videos", async () => {
  let seenInit = null;
  const { context } = loadBackground({
    fetchImpl: async (_url, init) => {
      seenInit = init;
      return { ok: true, status: 200, url: "https://www.youtube.com/feed/subscriptions", text: async () => "<html>" + '"videoId":"abc12345678"' + "</html>" };
    }
  });
  await assert.rejects(() => context.fetchYouTubeSubscriptions(), /Could not parse subscription videos/);
  assert.equal(seenInit.credentials, "include");
  assert.equal(seenInit.cache, "no-store");

  const validData = {
    contents: {
      twoColumnBrowseResultsRenderer: {
        tabs: [{
          tabRenderer: {
            selected: true,
            content: {
              richGridRenderer: {
                contents: [1, 2, 3, 4, 5, 6].map((n) => ({
                  videoRenderer: {
                    videoId: `vidAUTO000${n}`,
                    title: { simpleText: `Video ${n}` },
                    publishedTimeText: { simpleText: `${n} hours ago` }
                  }
                }))
              }
            }
          }
        }]
      }
    }
  };
  const storage = makeStorage({ yt_subs_tracker_v2: {} });
  const bg = loadBackground({
    storage,
    fetchImpl: async () => ({
      ok: true,
      status: 200,
      url: "https://www.youtube.com/feed/subscriptions",
      text: async () => `<script>var ytInitialData = ${JSON.stringify(validData)};</script>`
    })
  });
  const fetched = await bg.context.fetchYouTubeSubscriptions();
  assert.equal(fetched.length, 6);
  assert.deepEqual(storage.data.get("yt_subs_tracker_v3"), { data_revision: 1, entries: {} });
  assert.equal(storage.data.has("yt_subs_tracker_v2"), false);
  assert.equal(storage.data.get("yt_subs_tracker_v3").entries.aaaaaaaaaaa, undefined);
});

test("the tracker automatically imports legacy local state and normalizes URL keys to video IDs", async () => {
  const seenAt = Date.now() - 500;
  const extensionSeenAt = Date.now() - 300;
  const trackerKey = "yt_subs_tracker_v3";
  const legacyKey = "yt_subs_tracker_v2";
  const storage = makeStorage({
    [trackerKey]: {
      data_revision: 1,
      entries: {
        aaaaaaaaaaa: { ack: 100 },
        bbbbbbbbbbb: { seen: extensionSeenAt }
      }
    }
  });
  const sync = loadSync({
    localInitial: {
      [legacyKey]: {
        "https://www.youtube.com/watch?v=aaaaaaaaaaa": { ack: 300, seen: seenAt },
        ccccccccccc: { seen: "not-a-timestamp" }
      }
    },
    storage
  });
  await settled();
  await settled();

  assert.deepEqual(storage.data.get(trackerKey), {
    data_revision: 1,
    entries: {
      aaaaaaaaaaa: { ack: 100, seen: seenAt },
      bbbbbbbbbbb: { seen: extensionSeenAt, ack: extensionSeenAt }
    }
  });
  assert.deepEqual(sync.getLocal(), storage.data.get(trackerKey));
  assert.equal(sync.getLocal(legacyKey), null, "legacy URL-keyed state is removed only after migration succeeds");
  assert.deepEqual(sync.localWrites.at(-1), storage.data.get(trackerKey));
});

test("popup tracker updates are broadcast to the userscript page and page actions update central storage", async () => {
  const trackerKey = "yt_subs_tracker_v3";
  const storage = makeStorage();
  const sync = loadSync({ storage });
  await settled();
  await settled();

  await storage.api.set({
    [trackerKey]: { data_revision: 1, entries: { aaaaaaaaaaa: { ack: 100 } } }
  });
  await settled();
  assert.deepEqual(sync.getLocal(), storage.data.get(trackerKey));

  const response = await sync.requestPageOperation("seen", "bbbbbbbbbbb");
  assert.equal(response.ok, true);
  assert.equal(storage.data.get(trackerKey).entries.bbbbbbbbbbb.seen > 0, true);
  assert.equal(storage.data.get(trackerKey).entries.bbbbbbbbbbb.ack, storage.data.get(trackerKey).entries.bbbbbbbbbbb.seen);
});

test("popup does not auto-pull YouTube state or mass-ACK on open, scroll, or unmoved hover", async () => {
  const videos = [
    { videoId: "vid00000001", title: "One", author: "A", videoUrl: "https://www.youtube.com/watch?v=vid00000001" },
    { videoId: "vid00000002", title: "Two", author: "B", videoUrl: "https://www.youtube.com/watch?v=vid00000002" }
  ];
  const app = loadPopup({ videos, youtubeTabs: [{ id: 9, url: "https://www.youtube.com/feed/subscriptions" }] });
  await settled();
  await settled();

  assert.equal(app.tabMessages.length, 0, "popup must not silently pull YouTube localStorage on open");
  const [c1, c2] = app.ytCards();
  assert.equal(c1.dataset.status, "new");
  assert.equal(c2.dataset.status, "new");

  // Unmoved cursor mouseenter must not ACK.
  c1.dispatch("mouseenter");
  app.flushTimers(600);
  assert.equal(c1.dataset.status, "new");

  // Real pointermove + hover canceled by scroll must not ACK.
  c1.dispatch("mouseenter");
  c1.dispatch("pointermove", { clientX: 10, clientY: 10 });
  app.els.get("yt-subs-list").dispatch("scroll");
  app.flushTimers(600);
  assert.equal(c1.dataset.status, "new");

  // Hover under 400ms must NOT ACK.
  c1.dispatch("mouseenter");
  c1.dispatch("pointermove", { clientX: 10, clientY: 10 });
  app.flushTimers(399);
  assert.equal(c1.dataset.status, "new");
  app.flushTimers(400);
  assert.equal(c1.dataset.status, "ack");
  assert.equal(c2.dataset.status, "new");
  assert.equal(app.els.get("yt-counts").textContent, "2 (1 new, 1 ack, 0 seen)");

  // Clicking the ACK badge resets only that card to new and does not resurrect via storage.onChanged.
  c1.children[0].dispatch("click");
  await settled();
  await settled();
  assert.equal(c1.dataset.status, "new");
  assert.equal(app.storage.data.get("yt_subs_tracker_v3").entries.vid00000001, undefined);

  // Blur cancels pending hover-to-ACK.
  c1.dispatch("mouseenter");
  app.fireWindow("blur");
  app.flushTimers(600);
  assert.equal(c1.dataset.status, "new");

  // Clicking video title marks SEEN; clicking author link does not.
  c2.children[2].children[1].children[0].dispatch("click", { button: 0 });
  await settled();
  assert.equal(c2.dataset.status, "new");
  c2.children[2].children[0].dispatch("click", { button: 0 });
  await settled();
  assert.equal(c2.dataset.status, "seen");
  assert.equal(c1.dataset.status, "new");

  // Explicit Sync button pulls from open YouTube tab only when clicked.
  app.els.get("yt-sync").dispatch("click");
  await settled();
  assert.equal(app.tabMessages.length, 1);
  assert.equal(app.tabMessages[0].msg.type, "yt_tracker_pull");
});

test("manifest.json and popup.html contain no duplicated YouTube sync or popout blocks", () => {
  const manifest = JSON.parse(readFileSync(new URL("../manifest.json", import.meta.url), "utf8"));
  const ytScripts = manifest.content_scripts.filter((cs) => cs.js?.includes("youtube_tracker_sync.js"));
  assert.equal(ytScripts.length, 1);

  const popupHtml = readFileSync(new URL("../popup.html", import.meta.url), "utf8");
  assert.equal(popupHtml.match(/^\s*\.header-actions\s*\{/gm)?.length ?? 0, 1);
  assert.equal(popupHtml.match(/^\s*#popout-btn\s*\{/gm)?.length ?? 0, 1);
});
