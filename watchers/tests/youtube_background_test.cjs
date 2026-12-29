const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const {
  extensionDir,
  loadBackgroundExtension,
  waitFor,
  clone
} = require("./extension_harness.cjs");

const REFRESH_ALARM = "watchers_youtube_subscriptions_refresh";

function lockupVideo({
  videoId,
  title,
  author,
  authorUrl,
  time = "2 hours ago",
  duration = "10:15",
  thumbnail = `https://i.ytimg.com/vi/${videoId}/hqdefault.jpg`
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

test("the service worker scrapes YouTube every 10 minutes, auto-ACKs the first 5 videos, and sets no badge", async () => {
  const modern = lockupVideo({
    videoId: "bbbbbbbbbbb",
    title: "Modern lockup upload",
    author: "Channel One",
    authorUrl: "/@channelone",
    time: "2 hours ago",
    duration: "10:15"
  });
  const legacy = legacyVideo({
    videoId: "ccccccccccc",
    title: "Legacy upload",
    author: "Channel Two",
    authorUrl: "/@channeltwo",
    time: "3 days ago",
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
    authorUrl: `/@channel${index + 3}`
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
        updated_at_ms: 1
      }
    },
    fetchImpl: async () => feedResponse(fetchedStream)
  });

  const refreshAlarm = extension.alarmCreations.find((alarm) => alarm.name === REFRESH_ALARM);
  assert.ok(refreshAlarm, "the YouTube refresh alarm must be registered");
  assert.equal(refreshAlarm.periodInMinutes, 10);
  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.badge.textHistory, []);

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() =>
    extension.fetchCalls.length === 1 &&
    extension.storage.data.yt_subscriptions_cache_v2?.updated_at_ms > 1
  );

  assert.equal(extension.fetchCalls[0].url, "https://www.youtube.com/feed/subscriptions");
  assert.equal(extension.fetchCalls[0].options.credentials, "include");
  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.badge.textHistory, []);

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
        time: "2 hours ago",
        duration: "10:15",
        videoUrl: "https://www.youtube.com/watch?v=bbbbbbbbbbb"
      },
      {
        videoId: "ccccccccccc",
        title: "Legacy upload",
        author: "Channel Two",
        authorUrl: "https://www.youtube.com/@channeltwo",
        thumbnailUrl: "https://i.ytimg.com/vi/ccccccccccc/mqdefault.jpg",
        time: "3 days ago",
        duration: "4:20",
        videoUrl: "https://www.youtube.com/watch?v=ccccccccccc"
      }
    ]
  );
  assert.equal(extension.storage.data.yt_subs_unread_v2, undefined);

  const tracker = extension.storage.data.yt_subs_tracker_v2;
  for (const id of ["bbbbbbbbbbb", "ccccccccccc", "11111111111", "22222222222", "33333333333"]) {
    assert.ok(tracker[id]?.ack > 0, `${id} should be auto-ACKed`);
    assert.equal(tracker[id]?.seen, undefined, `${id} should not be marked seen`);
  }
  assert.equal(tracker["44444444444"], undefined, "videos after the first 5 must remain unacknowledged");
});

test("the first feed scrape auto-ACKs visible uploads and existing alarms are not reset", async () => {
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
    authorUrl: "/@channelone"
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
  await waitFor(() => extension.fetchCalls.length === 1 && Boolean(extension.storage.data.yt_subscriptions_cache_v2));
  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.badge.textHistory, []);
  assert.equal(extension.storage.data.yt_subs_unread_v2, undefined);
  const firstAck = extension.storage.data.yt_subs_tracker_v2.aaaaaaaaaaa.ack;
  assert.ok(firstAck > 0);

  stream = [{ videoRenderer: first }, { videoRenderer: second }];
  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() =>
    extension.fetchCalls.length === 2 &&
    extension.storage.data.yt_subscriptions_cache_v2.videos.length === 2
  );
  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.badge.textHistory, []);
  assert.equal(extension.storage.data.yt_subs_tracker_v2.aaaaaaaaaaa.ack, firstAck);
  assert.ok(extension.storage.data.yt_subs_tracker_v2.bbbbbbbbbbb.ack > 0);
});

test("auto-ACK preserves existing ACK and SEEN timestamps and never sets a badge for stale unread state", async () => {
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
      authorUrl: `/@channel${index + 1}`
    })
  }));
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: 1
      },
      yt_subs_unread_v2: {
        schema_version: 1,
        video_ids: ["aaaaaaaaaaa", "bbbbbbbbbbb", "ddddddddddd"],
        updated_at_ms: 1
      },
      yt_subs_tracker_v2: {
        aaaaaaaaaaa: { ack: 100 },
        bbbbbbbbbbb: { seen: 200 },
        ccccccccccc: { ack: 150, seen: 250 }
      }
    },
    fetchImpl: async () => feedResponse(stream)
  });

  let cacheWrites = 0;
  let trackerWrites = 0;
  extension.storage.onChanged.addListener((changes, areaName) => {
    if (areaName !== "local") return;
    if (changes.yt_subscriptions_cache_v2) cacheWrites += 1;
    if (changes.yt_subs_tracker_v2) trackerWrites += 1;
  });

  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.badge.textHistory, []);

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => cacheWrites === 1);

  const tracker = extension.storage.data.yt_subs_tracker_v2;
  assert.deepEqual(tracker.aaaaaaaaaaa, { ack: 100 });
  assert.deepEqual(tracker.bbbbbbbbbbb, { ack: 200, seen: 200 });
  assert.deepEqual(tracker.ccccccccccc, { ack: 150, seen: 250 });
  assert.ok(tracker["11111111111"]?.ack > 0);
  assert.ok(tracker["22222222222"]?.ack > 0);
  assert.equal(tracker["33333333333"], undefined);
  assert.equal(trackerWrites, 1);

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => cacheWrites === 2);
  assert.equal(trackerWrites, 1, "skip rewriting yt_subs_tracker_v2 when the first 5 videos are already ACKed");

  await extension.setTracker({ aaaaaaaaaaa: { ack: 100 } });
  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.badge.textHistory, []);
});

test("a failed scrape preserves the last feed cache and tracker state", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: 1
      },
      yt_subs_tracker_v2: {
        aaaaaaaaaaa: { ack: 100 }
      }
    },
    fetchImpl: async () => feedResponse([], { ok: false, status: 503 })
  });

  const previousCache = clone(extension.storage.data.yt_subscriptions_cache_v2);
  const previousTracker = clone(extension.storage.data.yt_subs_tracker_v2);

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => extension.fetchCalls.length === 1);
  await waitFor(() => extension.logs.some((line) => line.includes("YouTube subscriptions refresh failed")));

  assert.deepEqual(extension.storage.data.yt_subscriptions_cache_v2, previousCache);
  assert.deepEqual(extension.storage.data.yt_subs_tracker_v2, previousTracker);
  assert.equal(extension.badge.text, "");
  assert.deepEqual(extension.badge.textHistory, []);
});

test("the extension manifest wires YouTube permissions, tracking, and alarms", () => {
  const manifest = JSON.parse(readFileSync(join(extensionDir, "manifest.json"), "utf8"));
  assert.ok(manifest.permissions.includes("alarms"));
  assert.ok(manifest.host_permissions.includes("https://www.youtube.com/*"));
  const tracker = manifest.content_scripts.find((entry) =>
    entry.js?.includes("youtube_tracker_sync.js")
  );
  assert.ok(tracker);
  assert.ok(tracker.matches.includes("https://www.youtube.com/*"));
});
