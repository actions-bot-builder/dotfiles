const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const {
  extensionDir,
  loadBackgroundExtension,
  createFakeTimers,
  waitFor,
  clone
} = require("./extension_harness.cjs");

const REFRESH_ALARM = "watchers_youtube_subscriptions_refresh";
const MINUTE_MS = 60 * 1000;
const HOUR_MS = 60 * MINUTE_MS;
const DAY_MS = 24 * 60 * MINUTE_MS;
const POPUP_SENDER = {
  id: "watchers-test-id",
  url: "chrome-extension://watchers-test-id/popup.html"
};

function sendPopupMessage(extension, message) {
  return new Promise((resolve) => {
    extension.runtimeMessage.emit(message, POPUP_SENDER, resolve);
  });
}

function lockupVideo({
  videoId,
  title,
  author,
  authorUrl,
  time = "2 hours ago",
  duration = "10:15",
  thumbnail = `//i.ytimg.com/vi/${videoId}/hqdefault.jpg`
}) {
  return {
    contentId: videoId,
    contentType: "LOCKUP_CONTENT_TYPE_VIDEO",
    metadata: {
      lockupMetadataViewModel: {
        title: { content: title },
        image: {
          decoratedAvatarViewModel: {
            a11yLabel: `Go to channel ${author}`,
            rendererContext: {
              commandContext: {
                onTap: {
                  innertubeCommand: {
                    browseEndpoint: { canonicalBaseUrl: authorUrl }
                  }
                }
              }
            }
          }
        },
        metadata: {
          contentMetadataViewModel: {
            metadataRows: [{
              metadataParts: [
                {
                  text: {
                    content: author,
                    commandRuns: [{
                      onTap: {
                        innertubeCommand: {
                          browseEndpoint: { canonicalBaseUrl: authorUrl }
                        }
                      }
                    }]
                  }
                },
                { text: { content: "12K views" } },
                { text: { content: time } }
              ]
            }]
          }
        }
      }
    },
    contentImage: {
      thumbnailViewModel: {
        image: { sources: [{ url: thumbnail, width: 480 }] },
        overlays: [{
          thumbnailBottomOverlayViewModel: {
            badges: [{ thumbnailBadgeViewModel: { text: duration } }]
          }
        }]
      }
    }
  };
}

function legacyVideo({
  videoId,
  title,
  author,
  authorUrl,
  time = "3 days ago",
  duration = "4:20",
  thumbnail = `https://i.ytimg.com/vi/${videoId}/mqdefault.jpg`
}) {
  return {
    videoId,
    title: { runs: [{ text: title }] },
    shortBylineText: {
      runs: [{
        text: author,
        navigationEndpoint: {
          commandMetadata: { webCommandMetadata: { url: authorUrl } }
        }
      }]
    },
    thumbnail: { thumbnails: [{ url: thumbnail, width: 320 }] },
    publishedTimeText: { simpleText: time },
    lengthText: { simpleText: duration }
  };
}

function feedHtml(contents) {
  const data = {
    contents: {
      twoColumnBrowseResultsRenderer: {
        tabs: [{
          tabRenderer: {
            content: {
              sectionListRenderer: {
                contents: [{
                  itemSectionRenderer: {
                    contents: [{
                      richGridRenderer: {
                        contents: contents.map((content) => ({ richItemRenderer: { content } }))
                      }
                    }]
                  }
                }]
              }
            }
          }
        }]
      }
    }
  };
  return `<!doctype html><html><body><script>var ytInitialData = ${JSON.stringify(data)};</script></body></html>`;
}

function feedResponse(contents, { ok = true, status = 200, url = "https://www.youtube.com/feed/subscriptions", html = null } = {}) {
  return {
    ok,
    status,
    url,
    text: async () => html ?? feedHtml(contents)
  };
}

const OLD_VIDEO = {
  videoId: "aaaaaaaaaaa",
  title: "Older upload",
  author: "Old Channel",
  authorUrl: "https://www.youtube.com/@oldchannel",
  thumbnailUrl: "https://i.ytimg.com/vi/aaaaaaaaaaa/mqdefault.jpg",
  time: "5 days ago",
  duration: "2:00",
  videoUrl: "https://www.youtube.com/watch?v=aaaaaaaaaaa"
};

test("the service worker scrapes YouTube every 10 minutes, badges newly discovered uploads, and never auto-ACKs videos", async () => {
  const modern = lockupVideo({
    videoId: "bbbbbbbbbbb",
    title: "Modern lockup upload",
    author: "Channel One",
    authorUrl: "/@channelone",
    time: "5 minutes ago",
    duration: "10:15"
  });
  const legacy = legacyVideo({
    videoId: "ccccccccccc",
    title: "Legacy upload",
    author: "Channel Two",
    authorUrl: "/@channeltwo",
    time: "5 minutes ago",
    duration: "4:20"
  });
  const extraVideos = [
    "11111111111",
    "22222222222",
    "33333333333",
    "44444444444"
  ].map((videoId, index) => legacyVideo({
    videoId,
    title: `Upload ${index + 3}`,
    author: `Channel ${index + 3}`,
    authorUrl: `/@channel${index + 3}`,
    time: "5 minutes ago"
  }));
  const short = legacyVideo({
    videoId: "ddddddddddd",
    title: "A Short that should be ignored",
    author: "Shorts Channel",
    authorUrl: "/@shortschannel"
  });
  const fetchedStream = [
    { lockupViewModel: modern },
    { videoRenderer: legacy },
    ...extraVideos.map((video) => ({ videoRenderer: video })),
    { reelShelfRenderer: { items: [{ videoRenderer: short }] } },
    { shortsLockupViewModel: { contentId: "eeeeeeeeeee" } }
  ];

  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: Date.now() - 4 * DAY_MS
      }
    },
    fetchImpl: async () => feedResponse(fetchedStream)
  });

  const refreshAlarm = extension.alarmCreations.find((alarm) => alarm.name === REFRESH_ALARM);
  assert.ok(refreshAlarm, "the YouTube refresh alarm must be registered");
  assert.equal(refreshAlarm.periodInMinutes, 10);
  assert.equal(extension.badge.text, "");

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() =>
    extension.fetchCalls.length === 1 &&
    extension.storage.data.yt_subscriptions_cache_v2?.updated_at_ms > 1 &&
    extension.badge.text === "6"
  );

  assert.equal(extension.fetchCalls[0].url, "https://www.youtube.com/feed/subscriptions");
  assert.equal(extension.fetchCalls[0].options.credentials, "include");
  assert.equal(extension.badge.text, "6");
  assert.equal(extension.badge.backgroundColor, "#CC0000");

  const cache = extension.storage.data.yt_subscriptions_cache_v2;
  assert.equal(cache.schema_version, 1);
  assert.equal(cache.videos.length, 6, "Shorts and duplicate renderers are excluded");
  assert.deepEqual(
    cache.videos.slice(0, 2).map((video) => ({
      videoId: video.videoId,
      title: video.title,
      author: video.author,
      authorUrl: video.authorUrl,
      thumbnailUrl: video.thumbnailUrl,
      time: video.time,
      duration: video.duration,
      videoUrl: video.videoUrl
    })),
    [
      {
        videoId: "bbbbbbbbbbb",
        title: "Modern lockup upload",
        author: "Channel One",
        authorUrl: "https://www.youtube.com/@channelone",
        thumbnailUrl: "https://i.ytimg.com/vi/bbbbbbbbbbb/hqdefault.jpg",
        time: "5 minutes ago",
        duration: "10:15",
        videoUrl: "https://www.youtube.com/watch?v=bbbbbbbbbbb"
      },
      {
        videoId: "ccccccccccc",
        title: "Legacy upload",
        author: "Channel Two",
        authorUrl: "https://www.youtube.com/@channeltwo",
        thumbnailUrl: "https://i.ytimg.com/vi/ccccccccccc/mqdefault.jpg",
        time: "5 minutes ago",
        duration: "4:20",
        videoUrl: "https://www.youtube.com/watch?v=ccccccccccc"
      }
    ]
  );
  assert.equal(extension.storage.data.yt_subs_unread_v4.schema_version, 1);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, [
    "bbbbbbbbbbb",
    "ccccccccccc",
    "11111111111",
    "22222222222",
    "33333333333",
    "44444444444"
  ]);
  assert.equal(extension.storage.data.yt_subs_tracker_v2, undefined, "background scraping must never auto-ACK videos");

  await extension.setTracker({ bbbbbbbbbbb: { ack: 100 } });
  await waitFor(() => extension.badge.text === "5");

  await extension.setTracker({
    bbbbbbbbbbb: { ack: 100 },
    ccccccccccc: { seen: Date.now() - 100 }
  });
  await waitFor(() => extension.badge.text === "4");
});

test("the first feed scrape is a baseline and later uploads are badged without auto-ACKing or resetting alarms", async () => {
  const first = legacyVideo({
    videoId: "aaaaaaaaaaa",
    title: "Baseline upload",
    author: "Channel One",
    authorUrl: "/@channelone"
  });
  const second = legacyVideo({
    videoId: "bbbbbbbbbbb",
    title: "Later upload",
    author: "Channel One",
    authorUrl: "/@channelone",
    time: "just now"
  });
  let stream = [{ videoRenderer: first }];

  const extension = await loadBackgroundExtension({
    existingAlarms: [{ name: REFRESH_ALARM, periodInMinutes: 10 }],
    fetchImpl: async () => feedResponse(stream)
  });

  assert.equal(
    extension.alarmCreations.some((alarm) => alarm.name === REFRESH_ALARM),
    false,
    "do not replace a live alarm on every service-worker wake"
  );
  assert.equal(extension.fetchCalls.length, 0);

  extension.onStartup.emit();
  await waitFor(() =>
    extension.fetchCalls.length === 1 &&
    Boolean(extension.storage.data.yt_subscriptions_cache_v2) &&
    Array.isArray(extension.storage.data.yt_subs_unread_v4?.video_ids)
  );
  assert.equal(extension.badge.text, "", "the first scrape seeds the feed without badging old videos");
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, []);
  assert.equal(extension.storage.data.yt_subs_tracker_v2, undefined);

  stream = [{ videoRenderer: first }, { videoRenderer: second }];
  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() =>
    extension.fetchCalls.length === 2 &&
    extension.storage.data.yt_subscriptions_cache_v2.videos.length === 2 &&
    extension.badge.text === "1"
  );
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, ["bbbbbbbbbbb"]);
  assert.equal(extension.storage.data.yt_subs_tracker_v2, undefined);
});

test("legacy ACK/SEEN state migrates once and still suppresses badges", async () => {
  const seenB = Date.now() - 200;
  const seenC = Date.now() - 100;
  const stream = [
    "aaaaaaaaaaa",
    "bbbbbbbbbbb",
    "ccccccccccc",
    "11111111111",
    "22222222222",
    "33333333333"
  ].map((videoId, index) => ({
    videoRenderer: legacyVideo({
      videoId,
      title: `Upload ${index + 1}`,
      author: `Channel ${index + 1}`,
      authorUrl: `/@channel${index + 1}`,
      time: "5 minutes ago"
    })
  }));
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: Date.now() - 4 * DAY_MS
      },
      yt_subs_unread_v4: {
        schema_version: 1,
        video_ids: ["aaaaaaaaaaa", "bbbbbbbbbbb", "ddddddddddd"],
        updated_at_ms: 1
      },
      yt_subs_tracker_v2: {
        "https://www.youtube.com/watch?v=aaaaaaaaaaa": { ack: 100 },
        bbbbbbbbbbb: { seen: seenB },
        ccccccccccc: { ack: 150, seen: seenC }
      }
    },
    fetchImpl: async () => feedResponse(stream)
  });

  let cacheWrites = 0;
  let trackerWrites = 0;
  extension.storage.onChanged.addListener((changes, areaName) => {
    if (areaName !== "local") return;
    if (changes.yt_subscriptions_cache_v2) cacheWrites += 1;
    if (changes.yt_subs_tracker_v3) trackerWrites += 1;
  });

  assert.equal(extension.badge.text, "", "stale unread IDs outside the cached feed must not badge");

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => cacheWrites === 1);
  await waitFor(() => extension.badge.text === "3");

  const tracker = extension.storage.data.yt_subs_tracker_v3;
  assert.deepEqual(tracker, {
    data_revision: 1,
    entries: {
      aaaaaaaaaaa: { ack: 100 },
      bbbbbbbbbbb: { seen: seenB, ack: seenB },
      ccccccccccc: { ack: 150, seen: seenC }
    }
  });
  assert.equal(extension.storage.data.yt_subs_tracker_v2, undefined);
  assert.equal(trackerWrites, 0);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, [
    "aaaaaaaaaaa",
    "bbbbbbbbbbb",
    "ccccccccccc",
    "11111111111",
    "22222222222",
    "33333333333"
  ]);

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => cacheWrites === 2);
  assert.equal(trackerWrites, 0);
  assert.equal(extension.badge.text, "3");

  await extension.setTracker({
    aaaaaaaaaaa: { ack: 100 },
    bbbbbbbbbbb: { seen: seenB },
    ccccccccccc: { ack: 150, seen: seenC },
    "11111111111": { ack: 300 },
    "22222222222": { ack: 300 },
    "33333333333": { ack: 300 }
  });
  await waitFor(() => extension.badge.text === "");
});

test("the YouTube page bridge owns tracker writes and refreshes the badge immediately", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [{ ...OLD_VIDEO, videoId: "aaaaaaaaaaa" }],
        updated_at_ms: Date.now()
      },
      yt_subs_unread_v4: {
        schema_version: 1,
        video_ids: ["aaaaaaaaaaa"],
        updated_at_ms: Date.now()
      }
    }
  });
  await waitFor(() => extension.badge.text === "1");

  const response = await new Promise((resolve) => {
    extension.runtimeMessage.emit(
      { type: "youtube_tracker_operation", operation: "seen", videoId: "aaaaaaaaaaa" },
      { id: "watchers-test-id", url: "https://www.youtube.com/feed/subscriptions" },
      resolve
    );
  });
  assert.equal(response.ok, true);
  assert.ok(response.state.entries.aaaaaaaaaaa.seen > 0);
  assert.equal(response.state.entries.aaaaaaaaaaa.ack, response.state.entries.aaaaaaaaaaa.seen);
  await waitFor(() => extension.badge.text === "");
  assert.deepEqual(Object.keys(response.state.entries), ["aaaaaaaaaaa"]);

  const before = clone(extension.storage.data.yt_subs_tracker_v3);
  const rejected = await new Promise((resolve) => {
    extension.runtimeMessage.emit(
      { type: "youtube_tracker_operation", operation: "seen", videoId: "bbbbbbbbbbb" },
      { id: "watchers-test-id", url: "https://example.com/" },
      resolve
    );
  });
  assert.equal(rejected.ok, false);
  assert.deepEqual(extension.storage.data.yt_subs_tracker_v3, before);
});

test("a failed scrape preserves the last feed cache, unread badge, and tracker state", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO, { ...OLD_VIDEO, videoId: "bbbbbbbbbbb", title: "Unread upload" }],
        updated_at_ms: 1
      },
      yt_subs_unread_v4: {
        schema_version: 1,
        video_ids: ["bbbbbbbbbbb"],
        updated_at_ms: 1
      },
      yt_subs_tracker_v2: {
        aaaaaaaaaaa: { ack: 100 }
      }
    },
    fetchImpl: async () => feedResponse([], { ok: false, status: 503 })
  });

  await waitFor(() => extension.badge.text === "1");
  const previousCache = clone(extension.storage.data.yt_subscriptions_cache_v2);
  const previousUnread = clone(extension.storage.data.yt_subs_unread_v4);
  const previousTracker = clone(extension.storage.data.yt_subs_tracker_v3);

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => extension.fetchCalls.length === 1);
  await waitFor(() => extension.logs.some((line) => line.includes("YouTube subscriptions refresh failed")));

  assert.deepEqual(extension.storage.data.yt_subscriptions_cache_v2, previousCache);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4, previousUnread);
  assert.deepEqual(extension.storage.data.yt_subs_tracker_v3, previousTracker);
  assert.equal(extension.badge.text, "1");
});

test("temporary Spotify badge restores the current YouTube unread count", async () => {
  const timers = createFakeTimers();
  const extension = await loadBackgroundExtension({
    timers,
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [{ videoId: "bbbbbbbbbbb" }],
        updated_at_ms: 1
      },
      yt_subs_unread_v4: {
        schema_version: 1,
        video_ids: ["bbbbbbbbbbb"],
        updated_at_ms: 1
      }
    }
  });
  await waitFor(() => extension.badge.text === "1");

  const response = await new Promise((resolve) => {
    extension.runtimeMessage.emit(
      { type: "spotify_download", clipboardText: "https://open.spotify.com/track/0123456789ab" },
      POPUP_SENDER,
      resolve
    );
  });
  assert.equal(response.ok, true);
  assert.equal(extension.badge.text, "DL");

  timers.advance(3000);
  await waitFor(() => extension.badge.text === "1");
});

test("stale unread IDs do not show a badge when no cached feed exists", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subs_unread_v4: {
        schema_version: 1,
        video_ids: ["aaaaaaaaaaa", "bbbbbbbbbbb"],
        updated_at_ms: 1
      }
    }
  });
  await waitFor(() => extension.badge.textHistory.length > 0);
  assert.equal(extension.badge.text, "", "unread IDs without cached videos must not badge");
});

test("legacy unread IDs are ignored instead of restoring stale badge alerts", async () => {
  let stream = [{ videoRenderer: legacyVideo({
    ...OLD_VIDEO,
    title: "Existing upload",
    author: "Channel",
    authorUrl: "/@channel",
    time: "5 days ago"
  }) }];
  const legacyUnread = {
    schema_version: 1,
    video_ids: ["aaaaaaaaaaa"],
    updated_at_ms: 1
  };
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: Date.now() - 10 * MINUTE_MS
      },
      yt_subs_unread_v2: legacyUnread,
      yt_subs_unread_v3: legacyUnread
    },
    fetchImpl: async () => feedResponse(stream)
  });

  await waitFor(() => extension.badge.textHistory.length > 0);
  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.storage.data.yt_subs_unread_v2, legacyUnread);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v3, legacyUnread);

  await requestSubscriptions(extension, true);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, []);
  assert.equal(extension.badge.text, "");

  stream = [...stream, { videoRenderer: legacyVideo({
    ...OLD_VIDEO,
    videoId: "fresh000001",
    title: "New upload",
    author: "Channel",
    authorUrl: "/@channel",
    time: "just now"
  }) }];
  await requestSubscriptions(extension, true);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, ["fresh000001"]);
  assert.equal(extension.badge.text, "1");
});

test("opening the popup clears the YouTube badge without ACKing and later uploads still badge", async () => {
  let stream = [
    { videoRenderer: legacyVideo({ ...OLD_VIDEO, videoId: "aaaaaaaaaaa", title: "Older upload", author: "Old Channel", authorUrl: "https://www.youtube.com/@oldchannel" }) },
    { videoRenderer: legacyVideo({ ...OLD_VIDEO, videoId: "bbbbbbbbbbb", title: "Unread upload", author: "Old Channel", authorUrl: "https://www.youtube.com/@oldchannel" }) }
  ];
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [
          { ...OLD_VIDEO },
          { ...OLD_VIDEO, videoId: "bbbbbbbbbbb", title: "Unread upload" }
        ],
        updated_at_ms: Date.now() - 10 * MINUTE_MS
      },
      yt_subs_unread_v4: {
        schema_version: 1,
        video_ids: ["aaaaaaaaaaa", "bbbbbbbbbbb"],
        updated_at_ms: 1
      },
      yt_subs_tracker_v2: {}
    },
    fetchImpl: async () => feedResponse(stream)
  });
  await waitFor(() => extension.badge.text === "2");

  const response = await sendPopupMessage(extension, { type: "youtube_popup_opened" });
  assert.equal(response.ok, true);
  await waitFor(() => extension.badge.text === "");
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, []);
  assert.deepEqual(extension.storage.data.yt_subs_tracker_v3, { data_revision: 1, entries: {} }, "opening the popup must not ACK videos");

  await requestSubscriptions(extension, true);
  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, []);

  stream = [
    ...stream,
    { videoRenderer: legacyVideo({ ...OLD_VIDEO, videoId: "ccccccccccc", title: "Future upload", author: "Old Channel", authorUrl: "https://www.youtube.com/@oldchannel", time: "just now" }) }
  ];
  await requestSubscriptions(extension, true);
  assert.equal(extension.badge.text, "1");
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, ["ccccccccccc"]);
  assert.deepEqual(extension.storage.data.yt_subs_tracker_v3, { data_revision: 1, entries: {} });
});

test("feed rotations do not badge old, live, watching, or undated videos", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: Date.now() - 10 * MINUTE_MS
      }
    },
    fetchImpl: async () => feedResponse([
      { videoRenderer: legacyVideo({ videoId: "oldvid00001", title: "Old rotated video", author: "Channel", authorUrl: "/@channel", time: "2 hours ago" }) },
      { videoRenderer: legacyVideo({ videoId: "live0000001", title: "Live stream", author: "Channel", authorUrl: "/@channel", time: "LIVE now" }) },
      { videoRenderer: legacyVideo({ videoId: "watch000001", title: "Currently watched", author: "Channel", authorUrl: "/@channel", time: "1.2K watching" }) },
      { videoRenderer: legacyVideo({ videoId: "unknown0001", title: "Unknown age", author: "Channel", authorUrl: "/@channel", time: "" }) },
      { videoRenderer: legacyVideo({ videoId: "fresh000001", title: "Recent upload", author: "Channel", authorUrl: "/@channel", time: "5 minutes ago" }) }
    ])
  });

  await requestSubscriptions(extension, true);

  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, ["fresh000001"]);
  assert.equal(extension.badge.text, "1");
});

test("a two-hour polling gap does not badge hour-old feed entries", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: Date.now() - 2 * HOUR_MS
      }
    },
    fetchImpl: async () => feedResponse([
      { videoRenderer: legacyVideo({ videoId: "oldvid00001", title: "Rotated upload", author: "Channel", authorUrl: "/@channel", time: "59 minutes ago" }) },
      { videoRenderer: legacyVideo({ videoId: "oldvid00002", title: "Another rotated upload", author: "Channel", authorUrl: "/@channel", time: "1 hour ago" }) }
    ])
  });

  await requestSubscriptions(extension, true);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, []);
  assert.equal(extension.badge.text, "");
});

test("a recently published upload still badges after a long polling gap", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: Date.now() - 2 * HOUR_MS
      }
    },
    fetchImpl: async () => feedResponse([{
      videoRenderer: legacyVideo({
        videoId: "fresh000001",
        title: "Recent upload",
        author: "Channel",
        authorUrl: "/@channel",
        time: "5 minutes ago"
      })
    }])
  });

  await requestSubscriptions(extension, true);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, ["fresh000001"]);
  assert.equal(extension.badge.text, "1");
});

test("a rotated old video does not become new again after it leaves and re-enters the feed", async () => {
  const rotated = legacyVideo({
    videoId: "oldvid00001",
    title: "Old rotated video",
    author: "Channel",
    authorUrl: "/@channel",
    time: "2 hours ago"
  });
  let stream = [{ videoRenderer: legacyVideo({
    ...OLD_VIDEO,
    title: "Baseline upload",
    author: "Channel",
    authorUrl: "/@channel"
  }) }];
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: Date.now() - 10 * MINUTE_MS
      }
    },
    fetchImpl: async () => feedResponse(stream)
  });

  await requestSubscriptions(extension, true);
  assert.equal(extension.badge.text, "");

  stream = [{ videoRenderer: legacyVideo({
    ...OLD_VIDEO,
    title: "Baseline upload",
    author: "Channel",
    authorUrl: "/@channel"
  }) }, { videoRenderer: rotated }];
  await requestSubscriptions(extension, true);
  assert.ok(extension.storage.data.yt_subscriptions_cache_v2.videos.some((video) => video.videoId === "oldvid00001"));

  stream = [{ videoRenderer: legacyVideo({
    ...OLD_VIDEO,
    title: "Baseline upload",
    author: "Channel",
    authorUrl: "/@channel"
  }) }];
  await requestSubscriptions(extension, true);
  assert.ok(!extension.storage.data.yt_subscriptions_cache_v2.videos.some((video) => video.videoId === "oldvid00001"));

  stream = [{ videoRenderer: legacyVideo({
    ...OLD_VIDEO,
    title: "Baseline upload",
    author: "Channel",
    authorUrl: "/@channel"
  }) }, { videoRenderer: rotated }];
  await requestSubscriptions(extension, true);
  assert.ok(extension.storage.data.yt_subscriptions_cache_v2.videos.some((video) => video.videoId === "oldvid00001"));

  assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, []);
  assert.equal(extension.badge.text, "");
});

test("missing or future cache timestamps cannot make feed churn look like new uploads", async () => {
  for (const updatedAt of [undefined, Date.now() + MINUTE_MS]) {
    const cache = { schema_version: 1, videos: [OLD_VIDEO] };
    if (updatedAt !== undefined) cache.updated_at_ms = updatedAt;
    const extension = await loadBackgroundExtension({
      stored: { yt_subscriptions_cache_v2: cache },
      fetchImpl: async () => feedResponse([{
        videoRenderer: legacyVideo({
          videoId: "fresh000001",
          title: "Recent upload",
          author: "Channel",
          authorUrl: "/@channel",
          time: "just now"
        })
      }])
    });

    await requestSubscriptions(extension, true);
    assert.deepEqual(extension.storage.data.yt_subs_unread_v4.video_ids, []);
    assert.equal(extension.badge.text, "");
  }
});

test("a popup badge refresh recomputes the count after all cached videos are ACKed", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [
          { videoId: "aaaaaaaaaaa" },
          { videoId: "bbbbbbbbbbb" }
        ],
        updated_at_ms: 1
      },
      yt_subs_unread_v4: {
        schema_version: 1,
        video_ids: ["aaaaaaaaaaa", "bbbbbbbbbbb"],
        updated_at_ms: 1
      }
    }
  });
  await waitFor(() => extension.badge.text === "2");

  extension.storage.data.yt_subs_tracker_v3 = {
    data_revision: 1,
    entries: {
      aaaaaaaaaaa: { ack: 100 },
      bbbbbbbbbbb: { ack: 100 }
    }
  };
  const response = await sendPopupMessage(extension, { type: "youtube_badge_refresh" });
  assert.equal(response.ok, true);
  assert.equal(extension.badge.text, "", "ACKing every cached video must clear the badge");
});

test("the extension manifest wires YouTube permissions, tracking, and alarms", () => {
  const manifest = JSON.parse(readFileSync(join(extensionDir, "manifest.json"), "utf8"));
  assert.ok(manifest.permissions.includes("alarms"));
  assert.ok(manifest.host_permissions.includes("https://www.youtube.com/*"));
  const tracker = manifest.content_scripts.find((entry) =>
    entry.js?.includes("youtube_tracker_sync.js")
  );
  assert.ok(tracker);
  assert.deepEqual(tracker.js, ["youtube_tracker_lib.js", "youtube_tracker_sync.js"]);
  assert.ok(tracker.matches.includes("https://www.youtube.com/*"));
  const popupHtml = readFileSync(join(extensionDir, "popup.html"), "utf8");
  assert.ok(popupHtml.indexOf("youtube_tracker_lib.js") < popupHtml.indexOf("popup.js"));
});

function requestSubscriptions(extension, force = false) {
  return sendPopupMessage(extension, { type: "youtube_subscriptions_get", force });
}

test("YouTube scraper bypasses HTTP cache, skips non-feed shelves and unselected tabs, and sorts newest first", async () => {
  const data = {
    contents: {
      twoColumnBrowseResultsRenderer: {
        tabs: [
          {
            tabRenderer: {
              selected: false,
              content: {
                richGridRenderer: {
                  contents: [{
                    richItemRenderer: {
                      content: {
                        videoRenderer: legacyVideo({
                          videoId: "zzzzzzzzzzz",
                          title: "Unselected tab video",
                          author: "Other Tab",
                          authorUrl: "/@othertab",
                          time: "1 min ago"
                        })
                      }
                    }
                  }]
                }
              }
            }
          },
          {
            tabRenderer: {
              selected: true,
              content: {
                richGridRenderer: {
                  contents: [
                    {
                      richSectionRenderer: {
                        content: {
                          richShelfRenderer: {
                            title: { runs: [{ text: "Most relevant" }] },
                            contents: [{
                              richItemRenderer: {
                                content: {
                                  videoRenderer: legacyVideo({
                                    videoId: "xxxxxxxxxxx",
                                    title: "Shelf promoted video",
                                    author: "Shelf Channel",
                                    authorUrl: "/@shelfchannel",
                                    time: "2 min ago"
                                  })
                                }
                              }
                            }]
                          }
                        }
                      }
                    },
                    {
                      richSectionRenderer: {
                        content: {
                          richShelfRenderer: {
                            title: { runs: [{ text: "Today" }] },
                            contents: [{
                              richItemRenderer: {
                                content: {
                                  videoRenderer: legacyVideo({
                                    videoId: "ttttttttttt",
                                    title: "Today shelf video",
                                    author: "Today Channel",
                                    authorUrl: "/@todaychannel",
                                    time: "10 min ago"
                                  })
                                }
                              }
                            }]
                          }
                        }
                      }
                    },
                    {
                      horizontalListRenderer: {
                        items: [{
                          videoRenderer: legacyVideo({
                            videoId: "yyyyyyyyyyy",
                            title: "Carousel video",
                            author: "Carousel Channel",
                            authorUrl: "/@carouselchannel",
                            time: "5 min ago"
                          })
                        }]
                      }
                    },
                    {
                      richItemRenderer: {
                        content: {
                          lockupViewModel: lockupVideo({
                            videoId: "aaaaaaaaaaa",
                            title: "Three days old",
                            author: "youtuber1",
                            authorUrl: "/@youtuber1",
                            time: "3d ago"
                          })
                        }
                      }
                    },
                    {
                      richItemRenderer: {
                        content: {
                          lockupViewModel: lockupVideo({
                            videoId: "bbbbbbbbbbb",
                            title: "Eight days old",
                            author: "youtuber2",
                            authorUrl: "/@youtuber2",
                            time: "8d ago"
                          })
                        }
                      }
                    },
                    {
                      richItemRenderer: {
                        content: {
                          lockupViewModel: lockupVideo({
                            videoId: "ccccccccccc",
                            title: "Thirty minutes old",
                            author: "streamer1",
                            authorUrl: "/@streamer1",
                            time: "30 min ago"
                          })
                        }
                      }
                    },
                    {
                      richItemRenderer: {
                        content: {
                          lockupViewModel: lockupVideo({
                            videoId: "ddddddddddd",
                            title: "Twelve hours old",
                            author: "streamer2",
                            authorUrl: "/@streamer2",
                            time: "12h ago"
                          })
                        }
                      }
                    },
                    {
                      richItemRenderer: {
                        content: {
                          lockupViewModel: lockupVideo({
                            videoId: "eeeeeeeeeee",
                            title: "Fourteen hours old",
                            author: "youtuber3",
                            authorUrl: "/@youtuber3",
                            time: "14h ago"
                          })
                        }
                      }
                    }
                  ]
                }
              }
            }
          }
        ]
      }
    }
  };
  const html = `<!doctype html><html><body><script>var ytInitialData = ${JSON.stringify(data)};</script></body></html>`;
  const extension = await loadBackgroundExtension({
    fetchImpl: async () => feedResponse([], { html })
  });

  const response = await requestSubscriptions(extension, false);
  assert.equal(response.ok, true);
  assert.equal(extension.fetchCalls[0].options.cache, "no-store");
  const expectedOrder = [
    "ttttttttttt",
    "ccccccccccc",
    "ddddddddddd",
    "eeeeeeeeeee",
    "aaaaaaaaaaa",
    "bbbbbbbbbbb"
  ];
  assert.deepEqual(Array.from(response.videos, (video) => video.videoId), expectedOrder);
  assert.deepEqual(
    extension.storage.data.yt_subscriptions_cache_v2.videos.map((video) => video.videoId),
    expectedOrder
  );
});

test("YouTube relative-age sorting handles multilingual timestamps, live streams, and undated items", async () => {
  const entries = [
    ["11111111111", ""],
    ["22222222222", "1y ago"],
    ["33333333333", "2mo ago"],
    ["44444444444", "1w ago"],
    ["55555555555", "hace 3 días"],
    ["66666666666", "hace 3 horas"],
    ["77777777777", "2 hours ago"],
    ["88888888888", "Streamed 45 minutes ago"],
    ["99999999999", "1.2K watching"],
    ["00000000000", "just now"]
  ].map(([videoId, time]) => ({
    videoRenderer: legacyVideo({
      videoId,
      title: `Video ${videoId}`,
      author: "Channel",
      authorUrl: "/@channel",
      time
    })
  }));
  const extension = await loadBackgroundExtension({
    fetchImpl: async () => feedResponse(entries)
  });

  const response = await requestSubscriptions(extension, true);
  assert.equal(response.ok, true);
  assert.deepEqual(
    Array.from(response.videos, (video) => video.videoId),
    [
      "99999999999",
      "00000000000",
      "88888888888",
      "77777777777",
      "66666666666",
      "55555555555",
      "44444444444",
      "33333333333",
      "22222222222",
      "11111111111"
    ]
  );
});

test("forced popup refresh starts a fresh no-store fetch and ignores stale in-flight responses", async () => {
  const deferred = [];
  const extension = await loadBackgroundExtension({
    fetchImpl: () => new Promise((resolve) => {
      deferred.push(resolve);
    })
  });

  const first = requestSubscriptions(extension, false);
  const deduped = requestSubscriptions(extension, false);
  assert.equal(extension.fetchCalls.length, 1);

  const forced = requestSubscriptions(extension, true);
  assert.equal(extension.fetchCalls.length, 2);
  assert.equal(extension.fetchCalls[0].options.cache, "no-store");
  assert.equal(extension.fetchCalls[1].options.cache, "no-store");

  deferred[1](feedResponse([{
    videoRenderer: legacyVideo({
      videoId: "newvid11111",
      title: "Fresh upload",
      author: "Channel",
      authorUrl: "/@channel",
      time: "5 min ago"
    })
  }]));
  const forcedResult = await forced;
  assert.equal(forcedResult.ok, true);
  assert.deepEqual(Array.from(forcedResult.videos, (video) => video.videoId), ["newvid11111"]);

  deferred[0](feedResponse([{
    videoRenderer: legacyVideo({
      videoId: "oldvid11111",
      title: "Stale upload",
      author: "Channel",
      authorUrl: "/@channel",
      time: "1d ago"
    })
  }]));
  await first;
  await deduped;

  assert.deepEqual(
    extension.storage.data.yt_subscriptions_cache_v2.videos.map((video) => video.videoId),
    ["newvid11111"],
    "a superseded in-flight fetch must not overwrite a newer forced refresh"
  );
});
