.pragma library

// Pure Twitch embed helpers shared by Plasma widgets. They deliberately avoid
// Plasma and Qt globals so tests can exercise them directly.

function twitchUrl(login) {
    const name = String(login || "").trim();
    return name ? "https://www.twitch.tv/" + name : "";
}

// Twitch's non-interactive iframe embeds require a parent domain and at least
// 400x300 pixels. PlayerWindow loads its local page from TWITCH_EMBED_BASE_URL
// so parent=localhost matches the embedding origin.
const TWITCH_EMBED_PARENT = "localhost";
const TWITCH_EMBED_BASE_URL = "https://localhost/";
const TWITCH_EMBED_MIN_WIDTH = 400;
const TWITCH_EMBED_MIN_HEIGHT = 300;

function _twitchEmbedQuery(requiredParams, options, includeTime) {
    const opts = options && typeof options === "object" ? options : {};
    const parent = String(opts.parent || TWITCH_EMBED_PARENT).trim()
        || TWITCH_EMBED_PARENT;
    const params = requiredParams.slice();
    params.push("parent=" + encodeURIComponent(parent));
    if (opts.autoplay === true)
        params.push("autoplay=true");
    else if (opts.autoplay === false)
        params.push("autoplay=false");
    if (opts.muted === true)
        params.push("muted=true");
    else if (opts.muted === false)
        params.push("muted=false");
    if (includeTime && opts.time !== undefined && opts.time !== null) {
        const time = String(opts.time).trim();
        if (time.length > 0)
            params.push("time=" + encodeURIComponent(time));
    }
    return params.join("&");
}

// Live stream embed (channel). See
// https://dev.twitch.tv/docs/embed/video-and-clips/
function twitchEmbedUrl(login, options) {
    const name = String(login || "").trim();
    if (!name)
        return "";
    return "https://player.twitch.tv/?" + _twitchEmbedQuery(
        ["channel=" + encodeURIComponent(name)], options, true);
}

// VOD, highlight, or upload embed. The video query value requires a "v"
// prefix; accept either the raw numeric ID or the prefixed form.
function twitchVideoEmbedUrl(videoId, options) {
    const raw = String(videoId || "").trim();
    if (!raw)
        return "";
    const id = /^v\d+$/.test(raw) ? raw
        : (/^\d+$/.test(raw) ? "v" + raw : "");
    if (!id)
        return "";
    return "https://player.twitch.tv/?" + _twitchEmbedQuery(
        ["video=" + encodeURIComponent(id)], options, true);
}

// Clips use the separate clips embed endpoint and do not support the time
// parameter.
function twitchClipEmbedUrl(clipSlug, options) {
    const slug = String(clipSlug || "").trim();
    if (!slug)
        return "";
    return "https://clips.twitch.tv/embed?" + _twitchEmbedQuery(
        ["clip=" + encodeURIComponent(slug)], options, false);
}

// A full-window non-interactive iframe page: only the player is shown, with
// no Twitch chrome. Width and height percentages fill the player window, whose
// own minimum size enforces the 400x300 floor.
function twitchEmbedHtml(embedUrl) {
    const url = String(embedUrl || "").trim();
    if (!url)
        return "";
    const escaped = url.replace(/&/g, "&amp;")
        .replace(/"/g, "&quot;")
        .replace(/</g, "&lt;")
        .replace(/>/g, "&gt;");
    return "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        + "<style>html,body{margin:0;padding:0;width:100%;height:100%;"
        + "background:#000;overflow:hidden}"
        + "iframe{display:block;width:100%;height:100%;border:0;"
        + "min-width:" + TWITCH_EMBED_MIN_WIDTH + "px;"
        + "min-height:" + TWITCH_EMBED_MIN_HEIGHT + "px}</style></head><body>"
        + "<iframe src=\"" + escaped + "\" width=\"100%\" height=\"100%\" "
        + "allowfullscreen allow=\"autoplay\">"
        + "</iframe></body></html>";
}
