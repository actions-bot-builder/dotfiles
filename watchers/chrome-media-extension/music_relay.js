const MUSIC_REQUEST_SOURCE = "__watchers_music_request";
const MUSIC_RESPONSE_SOURCE = "__watchers_music_response";
const MUSIC_ACTIONS = new Set([
  "status",
  "tags",
  "records",
  "tags_set",
  "match",
  "flush_soon",
  "sync_now"
]);
const MAX_MUSIC_MESSAGE_BYTES = 1_048_576;

function allowedMusicOrigin(origin) {
  return origin === "https://soundcloud.com" || origin === "https://open.spotify.com";
}

window.addEventListener("message", (event) => {
  if (
    event.source !== window ||
    !allowedMusicOrigin(event.origin) ||
    event.data?.source !== MUSIC_REQUEST_SOURCE
  ) return;

  const { request_id: requestId, action, payload } = event.data;
  if (
    typeof requestId !== "string" || requestId.length < 1 || requestId.length > 128 ||
    !MUSIC_ACTIONS.has(action) || !payload || typeof payload !== "object" || Array.isArray(payload)
  ) return;

  let payloadBytes;
  try {
    payloadBytes = new TextEncoder().encode(JSON.stringify(payload)).length;
  } catch {
    return;
  }
  if (payloadBytes > MAX_MUSIC_MESSAGE_BYTES) return;

  chrome.runtime.sendMessage({ type: "music_request", request_id: requestId, action, payload })
    .catch(() => {});
});

chrome.runtime.onMessage.addListener((message) => {
  if (
    message?.type !== "music_response" ||
    typeof message.request_id !== "string" ||
    !message.response || typeof message.response !== "object"
  ) return;

  window.postMessage({
    source: MUSIC_RESPONSE_SOURCE,
    request_id: message.request_id,
    response: message.response
  }, location.origin);
});
