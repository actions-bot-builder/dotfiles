const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

function loadExtension(url, { origin, title = "Track" } = {}) {
  class MockMedia extends EventTarget {
    isConnected = false;
    paused = true;
    ended = false;
    played = { length: 0 };
    currentTime = 18;
    duration = 120;
    volume = 1;
    playbackRate = 1;

    async play() {
      this.paused = false;
      this.dispatchEvent(new Event("play"));
      this.dispatchEvent(new Event("playing"));
      this.played.length = 1;
    }

    pause() {
      this.paused = true;
      this.dispatchEvent(new Event("pause"));
    }
  }
  class MockVideo extends MockMedia {
    videoWidth = 1280;
    videoHeight = 720;
    readyState = 1;
  }
  const location = new URL(url);
  const reports = [];
  let onCommand;
  let onMutation;
  let mainVideo;
  const window = new EventTarget();
  window.origin = origin || location.origin;
  window.postMessage = (data) => {
    const event = new Event("message");
    event.source = window;
    event.data = data;
    window.dispatchEvent(event);
  };
  const document = new EventTarget();
  Object.assign(document, {
    title,
    createElement: () => ({}),
    querySelector: (selector) => selector === "#movie_player video.html5-main-video" ? mainVideo : null,
    querySelectorAll: () => []
  });

  const context = {
    AbortController,
    Element: MockMedia,
    HTMLMediaElement: MockMedia,
    HTMLVideoElement: MockVideo,
    MutationObserver: class {
      constructor(callback) { onMutation = callback; }
      observe() {}
    },
    URL, URLSearchParams, document, location, window,
    setInterval: () => 1,
    chrome: { runtime: {
      sendMessage: async (message) => { reports.push(message); },
      onMessage: { addListener: (callback) => { onCommand = callback; } }
    } }
  };
  for (const file of ["content_relay.js", "content.js"]) {
    runInNewContext(readFileSync(join(__dirname, "..", "chrome-media-extension", file), "utf8"), context);
  }

  return {
    reports,
    audio: () => new MockMedia(),
    video: () => new MockVideo(),
    chooseMainVideo: (el) => { mainVideo = el; },
    mutate: (addedNodes, removedNodes) => onMutation([{ addedNodes, removedNodes }]),
    toggle: (localId) => onCommand({ type: "media_command", localId, action: "play_pause" })
  };
}

test("Spotify and SoundCloud report offscreen playback and route controls to the same audio", async () => {
  for (const [url, origin, site] of [
    ["about:blank", "https://open.spotify.com", "spotify"],
    ["https://soundcloud.com/artist/track", undefined, "soundcloud"]
  ]) {
    const extension = loadExtension(url, { origin });
    const audio = extension.audio();
    assert.equal(extension.reports.length, 0);
    await audio.play();

    const [started] = extension.reports;
    assert.equal(started.type, "player_upsert");
    assert.equal(started.player.site, site);
    assert.equal(started.player.playing, true);
    assert.equal(started.player.position, 18);
    assert.ok(started.player.last_played_at_ms > 0);

    extension.toggle(started.player.localId);
    assert.equal(audio.paused, true);
    assert.equal(extension.reports.at(-1).player.paused, true);
  }
});

test("the YouTube main player keeps its ID through DOM moves and excludes previews", async () => {
  const extension = loadExtension("https://www.youtube.com/watch?v=video");
  const main = extension.video();
  const preview = extension.video();
  main.isConnected = preview.isConnected = true;
  extension.chooseMainVideo(main);
  extension.mutate([main, preview], []);

  await preview.play();
  assert.equal(extension.reports.length, 0);
  await main.play();
  const id = extension.reports[0].player.localId;

  extension.mutate([main], [main]);
  extension.toggle(id);
  assert.equal(main.paused, true);
  assert.equal(extension.reports.length, 2);
  assert.equal(extension.reports[1].player.localId, id);

  main.isConnected = false;
  extension.mutate([], [main]);
  assert.equal(extension.reports.at(-1).type, "player_remove");
  assert.equal(extension.reports.at(-1).localId, id);
  await main.play();
  assert.equal(extension.reports.length, 3);
});
