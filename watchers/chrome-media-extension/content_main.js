// Runs in the page's MAIN world to mirror navigator.mediaSession metadata and
// expose site-registered nexttrack/previoustrack handlers to the isolated script.
(() => {
  if (window.__watchersMediaMainInstalled) return;
  window.__watchersMediaMainInstalled = true;

  // Prevent Chromium and websites from freezing or disabling video tracks in background tabs
  try {
    Object.defineProperty(document, 'hidden', {
      get: () => false,
      configurable: true
    });
    Object.defineProperty(document, 'visibilityState', {
      get: () => 'visible',
      configurable: true
    });
    window.addEventListener('visibilitychange', (e) => {
      e.stopImmediatePropagation();
    }, true);
  } catch (_e) {}

  const ms = navigator.mediaSession;
  if (!ms) return;

  const actionHandlers = new Map();
  let lastMeta = null;

  function serializeMeta(meta) {
    if (!meta) return null;
    const artwork = Array.isArray(meta.artwork)
      ? meta.artwork.map((a) => ({
          src: a?.src || "",
          sizes: a?.sizes || ""
        }))
      : [];
    return {
      title: meta.title || "",
      artist: meta.artist || "",
      album: meta.album || "",
      artwork
    };
  }

  function broadcast() {
    window.postMessage(
      {
        source: "__watchers_media_main",
        metadata: lastMeta,
        canNext: actionHandlers.has("nexttrack"),
        canPrev: actionHandlers.has("previoustrack")
      },
      "*"
    );
  }

  const origSetActionHandler = ms.setActionHandler.bind(ms);
  ms.setActionHandler = function (action, handler) {
    if (handler) {
      actionHandlers.set(action, handler);
    } else {
      actionHandlers.delete(action);
    }
    broadcast();
    return origSetActionHandler(action, handler);
  };

  const proto = Object.getPrototypeOf(ms);
  const desc = Object.getOwnPropertyDescriptor(proto, "metadata");
  if (desc && desc.set && desc.get) {
    Object.defineProperty(ms, "metadata", {
      configurable: true,
      enumerable: true,
      get() {
        return desc.get.call(this);
      },
      set(val) {
        const res = desc.set.call(this, val);
        lastMeta = serializeMeta(val);
        broadcast();
        return res;
      }
    });
  }

  window.addEventListener("message", (event) => {
    if (event.source !== window || !event.data || event.data.source !== "__watchers_media_cmd") {
      return;
    }
    const handler = actionHandlers.get(event.data.action);
    if (typeof handler === "function") {
      try {
        handler({ action: event.data.action });
      } catch (_err) {}
    }
  });
})();
