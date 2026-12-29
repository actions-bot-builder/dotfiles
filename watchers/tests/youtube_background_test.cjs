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

test("the service worker scrapes YouTube every 10 minutes and badges new uploads until acknowledged", async () => {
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
  const short = legacyVideo({
    videoId: "ddddddddddd",
    title: "A Short that should be ignored",
    author: "Shorts Channel",
    authorUrl: "/@shortschannel"
  });
  const fetchedStream = [
    { lockupViewModel: modern },
    { videoRenderer: legacy },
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
  assert.equal(extension.badge.text, "", "a fresh unread state starts without a badge");

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => extension.fetchCalls.length === 1 && extension.badge.text === "2");

  assert.equal(extension.fetchCalls[0].url, "https://www.youtube.com/feed/subscriptions");
  assert.equal(extension.fetchCalls[0].options.credentials, "include");
  assert.equal(extension.badge.backgroundColor, "#CC0000");

  const cache = extension.storage.data.yt_subscriptions_cache_v2;
  assert.equal(cache.schema_version, 1);
  assert.equal(cache.videos.length, 2, "Shorts and duplicate renderers are excluded");
  assert.deepEqual(
    cache.videos.map((video) => ({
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
  assert.deepEqual(extension.storage.data.yt_subs_unread_v2.video_ids, [
    "bbbbbbbbbbb",
    "ccccccccccc"
  ]);
  assert.equal(extension.storage.data.yt_subs_unread_v2.schema_version, 1);

  await extension.setTracker({
    bbbbbbbbbbb: { ack: 100 }
  });
  await waitFor(() => extension.badge.text === "1");

  await extension.setTracker({
    bbbbbbbbbbb: { ack: 100 },
    ccccccccccc: { seen: 200 }
  });
  await waitFor(() => extension.badge.text === "");
});

test("the first feed scrape is a baseline and existing alarms are not reset", async () => {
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
  assert.equal(extension.badge.text, "", "the first scrape seeds the feed without badging old videos");
  assert.deepEqual(extension.storage.data.yt_subs_unread_v2.video_ids, []);

  stream = [{ videoRenderer: first }, { videoRenderer: second }];
  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => extension.fetchCalls.length === 2 && extension.badge.text === "1");
  assert.deepEqual(extension.storage.data.yt_subs_unread_v2.video_ids, ["bbbbbbbbbbb"]);
});

test("the badge counts only cached top-list unread videos and clears when they are acknowledged", async () => {
  const secondVideo = {
    ...OLD_VIDEO,
    videoId: "bbbbbbbbbbb",
    title: "Second upload",
    author: "Second Channel",
    authorUrl: "https://www.youtube.com/@secondchannel",
    thumbnailUrl: "https://i.ytimg.com/vi/bbbbbbbbbbb/mqdefault.jpg",
    videoUrl: "https://www.youtube.com/watch?v=bbbbbbbbbbb"
  };
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO, secondVideo],
        updated_at_ms: 1
      },
      yt_subs_unread_v2: {
        schema_version: 1,
        video_ids: ["aaaaaaaaaaa", "bbbbbbbbbbb", "ddddddddddd"],
        updated_at_ms: 1
      },
      yt_subs_tracker_v2: {
        aaaaaaaaaaa: { ack: 100 },
        bbbbbbbbbbb: { ack: 200 }
      }
    }
  });

  await waitFor(() => extension.badge.textHistory.length > 0);
  assert.equal(extension.badge.text, "", "stale unread IDs outside the cached top list must not show a badge");

  await extension.setTracker({ aaaaaaaaaaa: { ack: 100 } });
  await waitFor(() => extension.badge.text === "1");

  await extension.setTracker({
    aaaaaaaaaaa: { ack: 100 },
    bbbbbbbbbbb: { seen: 200 }
  });
  await waitFor(() => extension.badge.text === "", "acknowledging every cached video clears the badge");
});

test("a failed scrape preserves the last feed cache and badge", async () => {
  const extension = await loadBackgroundExtension({
    stored: {
      yt_subscriptions_cache_v2: {
        schema_version: 1,
        videos: [OLD_VIDEO],
        updated_at_ms: 1
      },
      yt_subs_unread_v2: {
        schema_version: 1,
        video_ids: ["aaaaaaaaaaa"],
        updated_at_ms: 1
      }
    },
    fetchImpl: async () => feedResponse([], { ok: false, status: 503 })
  });

  await waitFor(() => extension.badge.text === "1");
  const previousCache = clone(extension.storage.data.yt_subscriptions_cache_v2);
  const previousUnread = clone(extension.storage.data.yt_subs_unread_v2);

  extension.emitAlarm(REFRESH_ALARM);
  await waitFor(() => extension.fetchCalls.length === 1);
  await waitFor(() => extension.logs.some((line) => line.includes("YouTube subscriptions refresh failed")));

  assert.deepEqual(extension.storage.data.yt_subscriptions_cache_v2, previousCache);
  assert.deepEqual(extension.storage.data.yt_subs_unread_v2, previousUnread);
  assert.equal(extension.badge.text, "1");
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
