.pragma library

// Pure helpers for the MyToolbox plasmoid. They deliberately avoid Plasma and
// Qt globals so tests/tst_mytoolboxutils.qml can exercise them directly.

// Only populated servers are listed; quieter ones would bury the active games.
const L4D2_MIN_PLAYERS = 10;

// Boot-time and service-restart gaps can leave the MyToolbox status files
// unavailable for a few seconds. Show the waiting callout during this grace
// period before surfacing the existing offline/error callouts.
const STARTUP_GRACE_MS = 20000;

// Track when unavailability began. A new unavailable streak keeps its first
// timestamp; becoming available again clears it.
function updateUnavailableSince(unavailable, previousSinceMs, nowMs) {
    if (!unavailable)
        return 0;
    const previous = Number(previousSinceMs);
    if (isFinite(previous) && previous > 0)
        return previous;
    const now = Number(nowMs);
    return isFinite(now) && now > 0 ? now : 0;
}

function remainingStartupGraceMs(unavailableSinceMs, nowMs) {
    const since = Number(unavailableSinceMs);
    const now = Number(nowMs);
    if (!isFinite(since) || since <= 0 || !isFinite(now))
        return 0;
    const elapsed = Math.max(0, now - since);
    return Math.max(0, STARTUP_GRACE_MS - elapsed);
}

function isWaitingForDaemon(unavailableSinceMs, nowMs) {
    return remainingStartupGraceMs(unavailableSinceMs, nowMs) > 0;
}

function relativeTimestamp(timestampMs, nowMs) {
    if (!timestampMs || !isFinite(Number(timestampMs)))
        return "";
    const now = Number(nowMs);
    if (!isFinite(now))
        return "";

    const ageMs = Math.max(0, now - Number(timestampMs));
    const seconds = Math.floor(ageMs / 1000);

    if (seconds < 5)
        return "Just now";
    if (seconds < 60)
        return seconds + "s ago";
    if (seconds < 3600)
        return Math.floor(seconds / 60) + "m ago";
    if (seconds < 86400)
        return Math.floor(seconds / 3600) + "h ago";
    return Math.floor(seconds / 86400) + "d ago";
}

// Go and rclone timestamps carry nanosecond fractions, which JavaScript's
// Date.parse rejects, so keep only the millisecond part before parsing.
function parseTimestampMs(value) {
    const text = String(value || "").trim();
    if (!text)
        return 0;
    const parsed = Date.parse(text.replace(/(\.\d{3})\d+/, "$1"));
    return isFinite(parsed) ? parsed : 0;
}

function parseRcloneDurationMs(text) {
    const units = {
        "ns": 1e-6, "us": 1e-3, "µs": 1e-3, "ms": 1, "s": 1000,
        "m": 60000, "h": 3600000, "d": 86400000, "w": 604800000, "y": 31536000000
    };
    const source = String(text || "").trim();
    const pattern = /(\d+(?:\.\d+)?)(ns|us|µs|ms|s|m|h|d|w|y)/g;
    let lastIndex = 0;
    let total = 0;
    let match;
    while ((match = pattern.exec(source)) !== null) {
        if (match.index !== lastIndex)
            return 0;
        total += parseFloat(match[1]) * units[match[2]];
        lastIndex = pattern.lastIndex;
    }
    return lastIndex > 0 && lastIndex === source.length && isFinite(total) ? total : 0;
}

// Link records store the requested rclone lifetime ("24h", "7d"), not the
// moment it expires, so resolve it against the recorded creation time.
function linkExpiryMs(link) {
    if (!link)
        return 0;
    const createdMs = parseTimestampMs(link.created_at);
    const durationMs = parseRcloneDurationMs(link.expire);
    return createdMs > 0 && durationMs > 0 ? createdMs + durationMs : 0;
}

function pad2(value) {
    return value < 10 ? "0" + value : String(value);
}

function formatDate(ms) {
    const date = new Date(ms);
    return date.getFullYear() + "-" + pad2(date.getMonth() + 1) + "-" + pad2(date.getDate());
}

function formatDateTime(ms) {
    const date = new Date(ms);
    return formatDate(ms) + " " + pad2(date.getHours()) + ":" + pad2(date.getMinutes());
}

function linkExpiryText(link, nowMs) {
    const expiryMs = linkExpiryMs(link);
    if (!expiryMs)
        return "no expiry";
    if (expiryMs <= Number(nowMs))
        return "expired " + formatDate(expiryMs);
    return formatDateTime(expiryMs);
}

function linkTarget(link) {
    if (!link)
        return "";
    return String(link.target || link.remote_path || link.url || "");
}

// The share URL lives on the remote provider, where the link can be edited or
// revoked, so opening it is the row's action.
function linkUrl(link) {
    return String((link && link.url) || "").trim();
}

function twitchUrl(login) {
    const name = String(login || "").trim();
    return name ? "https://www.twitch.tv/" + name : "";
}

// Twitch's non-interactive iframe embeds require a parent domain and at least
// 400x300 pixels. The player window loads its local page from
// TWITCH_EMBED_BASE_URL so parent=localhost matches the embedding origin.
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

// The RSS plugin keeps at most 60 items; enforce the same bound and ordering in
// the widget so a stale or hand-written status file cannot grow the panel.
const RSS_MAX_ITEMS = 60;
const RSS_MAX_VISIBLE_ROWS = 7;
// Wait for a sustained show-desktop/peek before dimming headlines so a quick
// Meta+D flick does not mark them read.
const RSS_DESKTOP_PEEK_DELAY_MS = 5000;

function normalizeRssNews(items) {
    const list = asList(items);
    const normalized = [];
    for (let i = 0; i < list.length; ++i) {
        const item = list[i];
        if (!item || typeof item !== "object" || Array.isArray(item))
            continue;
        const title = String(item.title || "").trim();
        if (title.length === 0)
            continue;
        const published = String(item.published || "");
        normalized.push({
            title: title,
            url: String(item.url || "").trim(),
            source: String(item.source || "").trim(),
            highlighted: item.highlighted === true,
            published: published,
            publishedMs: parseTimestampMs(published)
        });
    }
    normalized.sort(function(a, b) {
        if (a.publishedMs !== b.publishedMs)
            return b.publishedMs - a.publishedMs;
        if (a.title !== b.title)
            return a.title < b.title ? -1 : 1;
        return 0;
    });
    return normalized.slice(0, RSS_MAX_ITEMS);
}

function rssNewsUrl(item) {
    const url = String((item && item.url) || "").trim();
    return /^https?:\/\//i.test(url) ? url : "";
}

function mergeRssReadNewsKeys(readKeys, news) {
    const items = asList(news);
    return mergeRssViewedNewsKeys(readKeys, items.slice(0, RSS_MAX_VISIBLE_ROWS));
}

// Scrolling can reveal items anywhere in the feed, unlike desktop peek which
// only marks the first screen. Preserve existing read keys and append the rows
// that actually scrolled into view.
function mergeRssViewedNewsKeys(readKeys, viewedNews) {
    const result = [];
    const seen = Object.create(null);
    const existing = asList(readKeys);
    for (let i = 0; i < existing.length; ++i) {
        const key = rssNewsUrl({ url: existing[i] });
        if (!key || seen[key])
            continue;
        seen[key] = true;
        result.push(key);
    }

    const viewed = asList(viewedNews);
    for (let i = 0; i < viewed.length; ++i) {
        const key = rssNewsUrl(viewed[i]);
        if (!key || seen[key])
            continue;
        seen[key] = true;
        result.push(key);
    }
    return result.slice(-RSS_MAX_ITEMS);
}

function pruneRssReadNewsKeys(readKeys, news) {
    const existing = asList(readKeys);
    const active = Object.create(null);
    const items = asList(news);
    for (let i = 0; i < items.length; ++i) {
        const key = rssNewsUrl(items[i]);
        if (key)
            active[key] = true;
    }

    const result = [];
    const seen = Object.create(null);
    for (let i = 0; i < existing.length; ++i) {
        const key = rssNewsUrl({ url: existing[i] });
        if (!key || !active[key] || seen[key])
            continue;
        seen[key] = true;
        result.push(key);
    }
    return result.slice(-RSS_MAX_ITEMS);
}

function isRssNewsRead(item, readKeys) {
    const key = rssNewsUrl(item);
    return key.length > 0 && asList(readKeys).indexOf(key) >= 0;
}

function filterRssNews(items, searchText) {
    const list = asList(items);
    const query = String(searchText || "").trim().toLowerCase();
    if (!query)
        return list;
    return list.filter(function(item) {
        if (!item || typeof item !== "object")
            return false;
        const title = String(item.title || "").toLowerCase();
        const source = String(item.source || "").toLowerCase();
        return title.indexOf(query) >= 0 || source.indexOf(query) >= 0;
    });
}

function normalizeL4D2Servers(servers) {
    if (!Array.isArray(servers))
        throw new Error("Expected an L4D2 server array");
    return servers.map(function(server) {
        if (typeof server === "string") {
            // Older Watchers builds stringified object records while copying
            // MyToolbox's export. Decode those records without reordering or
            // classifying them; Go owns both decisions.
            try {
                const decoded = JSON.parse(server);
                if (decoded && typeof decoded === "object" && !Array.isArray(decoded))
                    server = decoded;
            } catch (e) {
                // Continue with the legacy "server - map" shape below.
            }
        }
        if (typeof server === "string") {
            const separator = server.lastIndexOf(" - ");
            return {
                name: separator >= 0 ? server.slice(0, separator) : server,
                map: separator >= 0 ? server.slice(separator + 3) : "",
                players: 0,
                ip: "",
                port: 0,
                highlight: true
            };
        }
        if (!server || typeof server !== "object" || Array.isArray(server))
            throw new Error("Invalid L4D2 server entry");
        const players = Number(server.players);
        const rawPort = Number(server.port);
        const port = isFinite(rawPort) && rawPort > 0 && rawPort <= 65535
            && Math.floor(rawPort) === rawPort ? rawPort : 0;
        return {
            name: String(server.name || ""),
            map: String(server.map || ""),
            players: isFinite(players) && players >= 0 ? Math.floor(players) : 0,
            ip: String(server.ip || "").trim(),
            port: port,
            highlight: server.highlight !== false
        };
    });
}

function visibleL4D2Servers(servers) {
    if (!Array.isArray(servers))
        return [];
    return servers.filter(function(server) {
        const players = Number(server && server.players);
        return isFinite(players) && players >= L4D2_MIN_PLAYERS;
    });
}

// Invoke Steam directly: KDE's generic URL handler does not reliably forward
// this protocol on the Arch Plasma setup used by the user.
function shellQuote(value) {
    return "'" + String(value).replace(/'/g, "'\\''") + "'"
}

function l4d2ConnectCommand(server) {
    if (!server)
        return "";
    const ip = String(server.ip || "").trim();
    const port = Number(server.port);
    if (!ip || !isFinite(port) || port <= 0 || port > 65535 || Math.floor(port) !== port)
        return "";
    const host = ip.indexOf(":") >= 0 && ip.charAt(0) !== "[" ? "[" + ip + "]" : ip;
    return "steam " + shellQuote("steam://connect/" + host + ":" + port);
}

// The collapsed Twitch row spaces its avatars by a small gap and lets them
// overlap once they no longer fit the widget: the step shrinks from
// diameter + gap down to the width available for the last avatar. Each avatar
// is offset by index * step, so the first stays on top of the second, the
// second on top of the third, and so on.
function avatarRowStep(count, availableWidth, diameter, gap) {
    const items = Number(count);
    const width = Number(availableWidth);
    const size = Number(diameter);
    const spacing = Number(gap);
    if (!isFinite(items) || items < 2 || !isFinite(size) || size <= 0 || !isFinite(width))
        return 0;
    const natural = size + (isFinite(spacing) && spacing > 0 ? spacing : 0);
    const fitted = Math.max(0, width - size) / (items - 1);
    return Math.max(0, Math.min(natural, fitted));
}

// FileStatus serializes as a byte, so accept both the letter and its code.
function fileStatusCode(status) {
    const code = String(status);
    if (code === "A" || code === "65")
        return "A";
    if (code === "D" || code === "68")
        return "D";
    return "M";
}

function fileGlyph(status) {
    return { "A": "+", "D": "-", "M": "~" }[fileStatusCode(status)];
}

// A deleted file no longer exists locally, so opening it can only fail.
function isDeleted(status) {
    return fileStatusCode(status) === "D";
}

function remoteStatusLabel(remote) {
    if (!remote || !remote.status)
        return "Idle";
    const st = remote.status;
    const text = String(st.display_text || "").trim();
    const pathName = String(st.path_name || remote.name || "").trim();
    if (pathName && text.startsWith(pathName + ":"))
        return text.slice(pathName.length + 1).trim() || "Idle";
    return text || "Idle";
}

// Failure statuses open the rclone plugin's Follow live log action. Transient
// retries are warnings; definitive failures are critical.
function remoteStatusFailure(remote) {
    const label = remoteStatusLabel(remote);
    if (/^failing\b/i.test(label))
        return "failing";
    if (/^failed\b/i.test(label))
        return "failed";
    return "";
}

function remoteStatusTone(remote) {
    const failure = remoteStatusFailure(remote);
    if (failure === "failing")
        return "warning";
    if (failure === "failed")
        return "danger";
    return "";
}

function hasStorageInfo(st) {
    return !!st && Number(st.total_space) > 0 && Number(st.used_space) >= 0;
}

function storageFraction(st) {
    if (!hasStorageInfo(st))
        return 0;
    return Math.max(0, Math.min(1, Number(st.used_space) / Number(st.total_space)));
}

function storageFreeBytes(st) {
    if (!hasStorageInfo(st))
        return 0;
    const free = Number(st.free_space);
    return isFinite(free) && free >= 0 ? free : Number(st.total_space) - Number(st.used_space);
}

function storageText(st) {
    if (!hasStorageInfo(st))
        return "";
    const units = ["B", "KiB", "MiB", "GiB", "TiB"];
    let used = Number(st.used_space);
    let total = Number(st.total_space);
    let unit = 0;
    while (total >= 1024 && unit < units.length - 1) {
        used /= 1024;
        total /= 1024;
        ++unit;
    }
    const decimals = unit === 0 ? 0 : 1;
    return used.toFixed(decimals) + "/" + total.toFixed(decimals) + " " + units[unit];
}

// Repeater delegates receive nested JSON lists as list-like wrappers, not as
// JavaScript Arrays, so Array.isArray is false inside a delegate even though
// the same list is an Array on the root object. Normalise before using it.
function asList(value) {
    if (!value)
        return [];
    if (Array.isArray(value))
        return value;
    if (value instanceof String || typeof value === "string")
        return [];
    if (typeof value.length !== "number")
        return [];
    const items = [];
    for (let i = 0; i < value.length; ++i)
        items.push(value[i]);
    return items;
}

function latestFiles(remote) {
    return asList(remote && remote.latest_files);
}

// The synced folder on this machine, as the status export reports it.
function remoteLocalPath(remote) {
    return String((remote && remote.local_path) || "").trim();
}

// Plasmoids hand paths to the desktop's default handlers as file URLs, so the
// click opens the user's file manager or viewer instead of a path string.
function localFileUrl(path) {
    const text = String(path || "").trim();
    if (text.length === 0)
        return "";
    const absolute = text.charAt(0) === "/" ? text : "/" + text;
    return "file://" + absolute.split("/").map(function(part) {
        return encodeURIComponent(part);
    }).join("/");
}

function dolphinSelectCommand(path) {
    const text = String(path || "").trim();
    if (text.length === 0 || text.charAt(0) !== "/")
        return "";
    return "exec dolphin --select " + shellQuote(text);
}

// The MyToolbox CLI reuses the rclone plugin's Follow live log action so the
// log path and default-terminal selection stay in one place.
function followLiveLogCommand(localPath) {
    const path = String(localPath || "").trim();
    if (path.length === 0 || path.charAt(0) !== "/")
        return "";
    return "exec mytoolbox follow-log --local-path " + shellQuote(path);
}

// lsjson reports paths relative to the remote root, so re-root them under the
// remote's local folder before opening them.
function fileLocalPath(remote, file) {
    const remotePath = remoteLocalPath(remote);
    const isRoot = remotePath === "/";
    const base = isRoot ? "" : remotePath.replace(/\/+$/, "");
    const relative = String((file && file.path) || "").trim().replace(/^\/+/, "");
    if (isRoot)
        return "/" + relative;
    if (base.length === 0)
        return relative;
    return relative.length === 0 ? base : base + "/" + relative;
}
