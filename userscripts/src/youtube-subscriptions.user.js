// ==UserScript==
// @name         YouTube Subscriptions - Clean Grid & Ack/Seen Tracker
// @namespace    https://www.youtube.com/
// @version      6.1.0
// @downloadURL  https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest/youtube-subscriptions.user.js
// @updateURL    https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest/youtube-subscriptions.user.js
// @bundle-dependency libs/youtube-tracker.js
// @description  Generic, redesign-resilient grid for YouTube Subscriptions keeping native hover previews, uniform cards, author links, relative-time sorting, 500ms hover-to-ack, and click-to-seen.
// @match        https://www.youtube.com/*
// @run-at       document-idle
// @grant        none
// ==/UserScript==

(function () {
  'use strict';

  const Tracker = globalThis.WatchersYouTubeTracker;
  const STORAGE_KEY = Tracker.STORAGE_KEY;
  const LEGACY_STORAGE_KEY = Tracker.LEGACY_STORAGE_KEY;
  const TOOLBAR_ID = 'yt-sub-tracker-toolbar';
  const STYLE_ID = 'yt-sub-tracker-v6-style';
  const HOVER_ACK_MS = 500;
  const bridge = Tracker.createPageBridge(window);

  let localStateWritable = true;
  let stateMap = loadStateMap();
  let currentFilter = 'all'; // 'all' | 'new' | 'unseen' | 'ack' | 'seen'
  let observer = null;
  let scanTimer = null;

  let activeHoverCard = null;
  let activeHoverVideoId = null;
  let hoverAckTimer = null;
  let warnedLegacyScript = false;

  const cardByVideoId = new Map();
  saveStateMap();

  function loadStateMap() {
    try {
      const currentRaw = localStorage.getItem(STORAGE_KEY);
      const legacyRaw = localStorage.getItem(LEGACY_STORAGE_KEY);
      const current = currentRaw ? JSON.parse(currentRaw) : Tracker.empty();
      const legacy = legacyRaw ? JSON.parse(legacyRaw) : null;
      localStateWritable = Tracker.canWrite(current) && (!legacy || Tracker.canWrite(legacy));
      return legacy ? Tracker.merge(current, legacy) : Tracker.normalize(current);
    } catch (error) {
      localStateWritable = false;
      console.warn('[YT Sub Tracker] Stored tracker data is unreadable; preserving it.', error);
      return Tracker.empty();
    }
  }

  function saveStateMap() {
    if (!localStateWritable || !Tracker.canWrite(stateMap)) return false;
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(stateMap));
      localStorage.removeItem(LEGACY_STORAGE_KEY);
      return true;
    } catch (error) {
      console.warn('[YT Sub Tracker] Failed saving to localStorage:', error);
      return false;
    }
  }

  function applyTrackerState(next) {
    stateMap = Tracker.normalize(next);
    saveStateMap();
    applyFiltersAndStats();
  }

  function syncTrackerWithExtension() {
    const operation = localStateWritable ? 'merge' : 'get';
    bridge.request(operation, null, operation === 'merge' ? stateMap : undefined).then((response) => {
      if (response?.ok && response.state) applyTrackerState(response.state);
      else if (response?.error) console.warn('[YT Sub Tracker] Extension tracker sync failed:', response.error);
    });
  }

  bridge.onState(applyTrackerState);

  function getStatus(videoId) {
    return Tracker.status(stateMap, videoId);
  }

  function markAcknowledged(videoId) {
    const next = Tracker.mark(stateMap, videoId, 'ack');
    if (!next) return false;
    stateMap = next;
    saveStateMap();
    bridge.request('ack', videoId).then((response) => {
      if (response?.ok && response.state) applyTrackerState(response.state);
      else if (response?.error) console.warn('[YT Sub Tracker] Could not sync ACK:', response.error);
    });
    return true;
  }

  function markSeen(videoId) {
    const next = Tracker.mark(stateMap, videoId, 'seen');
    if (!next) return false;
    stateMap = next;
    saveStateMap();
    bridge.request('seen', videoId).then((response) => {
      if (response?.ok && response.state) applyTrackerState(response.state);
      else if (response?.error) console.warn('[YT Sub Tracker] Could not sync SEEN:', response.error);
    });
    return true;
  }

  function isSubscriptionsPage() {
    return location.pathname === '/feed/subscriptions';
  }

  function injectStyles() {
    if (document.getElementById(STYLE_ID)) return;
    const style = document.createElement('style');
    style.id = STYLE_ID;
    style.textContent = `
      #${TOOLBAR_ID} {
        display: flex;
        flex-wrap: wrap;
        align-items: center;
        gap: 8px;
        margin: 12px 12px 0 12px;
        padding: 10px 12px;
        border-radius: 10px;
        box-sizing: border-box;
        width: calc(100% - 24px);
        background: var(--yt-spec-badge-chip-background, rgba(255, 255, 255, 0.08));
        font-family: "Roboto", "Arial", sans-serif;
        color: var(--yt-spec-text-primary, #f1f1f1);
      }

      .ytst-stats {
        font-size: 13px;
        font-weight: 500;
        margin-right: auto;
        color: var(--yt-spec-text-secondary, #aaa);
      }

      .ytst-btn {
        appearance: none;
        border: 1px solid rgba(128, 128, 128, 0.35);
        background: transparent;
        color: inherit;
        font-size: 12px;
        font-weight: 500;
        padding: 6px 12px;
        border-radius: 999px;
        cursor: pointer;
      }

      .ytst-btn:hover {
        background: rgba(128, 128, 128, 0.2);
      }

      .ytst-btn.active {
        background: var(--yt-spec-text-primary, #f1f1f1);
        color: var(--yt-spec-base-background, #0f0f0f);
        border-color: transparent;
      }

      ytd-browse[page-subtype="subscriptions"] ytd-rich-grid-renderer[data-ytst-active="1"] {
        width: 100% !important;
        max-width: none !important;
      }

      ytd-browse[page-subtype="subscriptions"] ytd-rich-grid-renderer > #contents[data-ytst-active="1"] {
        display: grid !important;
        grid-template-columns: repeat(auto-fill, minmax(min(100%, max(280px, 20vw)), 1fr)) !important;
        grid-auto-rows: auto !important;
        gap: 16px !important;
        align-items: start !important;
        padding: 12px !important;
        width: 100% !important;
        max-width: none !important;
        box-sizing: border-box !important;
      }

      /* Hide shelves/Shorts, any stray non-video elements (including legacy #yt-sub-tracker-root), duplicates, filtered cards, and original non-thumbnail metadata */
      #contents[data-ytst-active="1"] > *:not(ytd-rich-item-renderer):not(ytd-continuation-item-renderer),
      #contents[data-ytst-active="1"] > ytd-rich-item-renderer[data-ytst-dup="1"],
      #contents[data-ytst-active="1"] > ytd-rich-item-renderer[data-ytst-hidden="1"],
      #contents[data-ytst-active="1"] [data-ytst-hide="1"],
      #yt-sub-tracker-root {
        display: none !important;
      }

      /* Keep infinite scroll sentinel at the bottom */
      #contents[data-ytst-active="1"] > ytd-continuation-item-renderer {
        grid-column: 1 / -1 !important;
        order: 999999 !important;
        display: block !important;
        min-height: 24px !important;
        margin: 0 !important;
      }

      #contents[data-ytst-active="1"] > ytd-continuation-item-renderer #ghost-cards {
        display: none !important;
      }

      /* Clean uniform card container (no internal YT class names) */
      #contents[data-ytst-active="1"] > ytd-rich-item-renderer {
        display: flex !important;
        flex-direction: column !important;
        width: 100% !important;
        min-width: 0 !important;
        max-width: none !important;
        height: auto !important;
        margin: 0 !important;
        padding: 0 !important;
        border-radius: 10px !important;
        overflow: hidden !important;
        background: var(--yt-spec-badge-chip-background, rgba(255, 255, 255, 0.05)) !important;
        position: relative !important;
        box-sizing: border-box !important;
      }

      #contents[data-ytst-active="1"] [data-ytst-wrap="1"] {
        display: block !important;
        width: 100% !important;
        max-width: none !important;
        min-width: 0 !important;
        height: auto !important;
        margin: 0 !important;
        padding: 0 !important;
        box-sizing: border-box !important;
      }

      #contents[data-ytst-active="1"] a[data-ytst-thumb="1"] {
        display: block !important;
        position: relative !important;
        width: 100% !important;
        aspect-ratio: 16 / 9 !important;
        margin: 0 !important;
        padding: 0 !important;
        overflow: hidden !important;
        background: #181818 !important;
      }

      #contents[data-ytst-active="1"] a[data-ytst-thumb="1"] img {
        width: 100% !important;
        height: 100% !important;
        object-fit: cover !important;
        display: block !important;
      }

      /* Uniform custom caption bar */
      .ytst-caption {
        padding: 10px 12px 12px;
        display: flex;
        flex-direction: column;
        gap: 6px;
        box-sizing: border-box;
        font-family: "Roboto", "Arial", sans-serif;
        color: var(--yt-spec-text-primary, #f1f1f1);
      }

      .ytst-title {
        color: inherit;
        text-decoration: none;
        font-size: 14px;
        font-weight: 500;
        line-height: 1.35;
        height: calc(2 * 1.35em);
        display: -webkit-box;
        -webkit-line-clamp: 2;
        -webkit-box-orient: vertical;
        overflow: hidden;
      }

      .ytst-title:hover {
        text-decoration: underline;
      }

      .ytst-meta-row {
        display: flex;
        align-items: center;
        justify-content: flex-start;
        gap: 6px;
        font-size: 12px;
        line-height: 1.3;
        height: 1.3em;
        color: var(--yt-spec-text-secondary, #aaa);
        min-width: 0;
        overflow: hidden;
        white-space: nowrap;
      }

      .ytst-author {
        color: inherit;
        text-decoration: none;
        overflow: hidden;
        text-overflow: ellipsis;
        white-space: nowrap;
        min-width: 0;
      }

      a.ytst-author:hover {
        color: var(--yt-spec-text-primary, #fff);
        text-decoration: underline;
      }

      .ytst-dot,
      .ytst-time {
        flex-shrink: 0;
        white-space: nowrap;
      }

      /* Instant ACK / SEEN dimming (keep badge crisp & un-grayed) */
      #contents[data-ytst-active="1"] > ytd-rich-item-renderer[data-ytst-status="ack"] > :not(.ytst-badge) {
        filter: grayscale(1) !important;
        opacity: 0.56 !important;
      }

      #contents[data-ytst-active="1"] > ytd-rich-item-renderer[data-ytst-status="seen"] > :not(.ytst-badge) {
        filter: grayscale(1) !important;
        opacity: 0.34 !important;
      }

      .ytst-badge {
        display: none;
        position: absolute;
        top: 8px;
        left: 8px;
        z-index: 25;
        color: #fff;
        font-family: "Roboto", "Arial", sans-serif;
        font-size: 10px;
        font-weight: 700;
        letter-spacing: 0.04em;
        padding: 3px 7px;
        border-radius: 4px;
        pointer-events: none;
      }

      ytd-rich-item-renderer[data-ytst-status="ack"] > .ytst-badge {
        display: block;
        background: rgba(0, 0, 0, 0.82);
      }

      ytd-rich-item-renderer[data-ytst-status="seen"] > .ytst-badge {
        display: block;
        background: rgba(35, 134, 54, 0.94);
      }
    `;
    document.head.appendChild(style);
  }

  function extractVideoId(href) {
    if (!href) return null;
    return Tracker.videoIdFrom(href);
  }

  function parseRelativeAgeSeconds(text) {
    if (!text) return Number.MAX_SAFE_INTEGER;
    const str = text.trim().toLowerCase();
    if (str.includes('just now')) return 0;

    const match = str.match(
      /(\d+)\s*(s|sec|secs|second|seconds|m|min|mins|minute|minutes|h|hr|hrs|hour|hours|d|day|days|w|wk|wks|week|weeks|mo|mos|month|months|y|yr|yrs|year|years)\s+ago/i
    );
    if (!match) return Number.MAX_SAFE_INTEGER;

    const value = parseInt(match[1], 10);
    const unit = match[2].toLowerCase();

    if (unit === 's' || unit.startsWith('sec')) return value;
    if (unit === 'm' || unit.startsWith('min')) return value * 60;
    if (unit === 'h' || unit.startsWith('h')) return value * 3600;
    if (unit === 'd' || unit.startsWith('day')) return value * 86400;
    if (unit === 'w' || unit.startsWith('w')) return value * 604800;
    if (unit.startsWith('mo')) return value * 2592000;
    if (unit.startsWith('y')) return value * 31536000;

    return Number.MAX_SAFE_INTEGER;
  }

  function findThumbAnchor(card) {
    const anchors = card.querySelectorAll('a[href*="/watch?v="]');
    for (const a of anchors) {
      if (a.closest('.ytst-caption')) continue;
      if (a.querySelector('img')) return a;
    }
    return anchors[0] || null;
  }

  function findTitle(card) {
    const anchors = card.querySelectorAll('a[href*="/watch?v="]');
    for (const a of anchors) {
      if (a.closest('.ytst-caption')) continue;
      if (a.querySelector('img')) continue;
      const txt = a.textContent.trim();
      if (txt && !/^\d{1,2}(:\d{2}){1,2}$/.test(txt)) return txt;
    }
    const heading = card.querySelector('h3[title]');
    if (heading && heading.getAttribute('title')) {
      return heading.getAttribute('title').trim();
    }
    return '';
  }

  function findChannel(card) {
    const links = card.querySelectorAll(
      'a[href^="/@"], a[href^="/channel/"], a[href^="/c/"], a[href^="/user/"]'
    );
    for (const a of links) {
      if (a.closest('.ytst-caption')) continue;
      const txt = a.textContent.trim();
      if (txt) return { name: txt, href: a.getAttribute('href') || '' };
    }

    const title = findTitle(card);
    const spans = card.querySelectorAll('span, div');
    for (const el of spans) {
      if (el.closest('.ytst-caption')) continue;
      if (el.children.length > 0) continue;
      const txt = el.textContent.trim();
      if (!txt) continue;
      if (/\bago\b/i.test(txt)) continue;
      if (/^\d{1,2}(:\d{2}){1,2}$/.test(txt)) continue;
      if (/^[\d.,]+\s*[KMB]?\s*(views)?$/i.test(txt)) continue;
      if (txt.startsWith('#')) continue;
      if (txt === title) continue;
      return { name: txt, href: '' };
    }

    return { name: '', href: '' };
  }

  function findRelativeTime(card) {
    const candidates = card.querySelectorAll('span, yt-formatted-string, div');
    for (const el of candidates) {
      if (el.closest('.ytst-caption')) continue;
      const aria = el.getAttribute('aria-label') || '';
      const txt = el.children.length === 0 ? el.textContent.trim() : '';

      if (/\bago\b/i.test(aria)) {
        const s = parseRelativeAgeSeconds(aria);
        if (s < Number.MAX_SAFE_INTEGER) {
          return { label: txt || aria, seconds: s };
        }
      }
      if (txt && /\bago\b/i.test(txt)) {
        const s = parseRelativeAgeSeconds(txt);
        if (s < Number.MAX_SAFE_INTEGER) {
          return { label: txt, seconds: s };
        }
      }
    }
    return { label: '', seconds: Number.MAX_SAFE_INTEGER };
  }

  function ensureThumbnailLoaded(thumbAnchor, videoId) {
    const img = thumbAnchor.querySelector('img');
    if (!img) return;
    const src = img.getAttribute('src') || '';
    if (!src.includes('i.ytimg.com')) {
      img.setAttribute('src', `https://i.ytimg.com/vi/${videoId}/hq720.jpg`);
      if (!img.dataset.ytstErrBound) {
        img.dataset.ytstErrBound = '1';
        img.addEventListener('error', () => {
          const fb = `https://i.ytimg.com/vi/${videoId}/mqdefault.jpg`;
          if (img.getAttribute('src') !== fb) img.setAttribute('src', fb);
        });
      }
    }
  }

  function isolateThumbnailAndWrap(card, thumbAnchor) {
    thumbAnchor.dataset.ytstThumb = '1';
    let node = thumbAnchor;
    while (node && node.parentElement && node.parentElement !== card) {
      const parent = node.parentElement;
      parent.dataset.ytstWrap = '1';
      for (const sibling of parent.children) {
        if (sibling === node) continue;
        if (sibling.classList.contains('ytst-caption') || sibling.classList.contains('ytst-badge')) {
          continue;
        }
        sibling.dataset.ytstHide = '1';
      }
      node = parent;
    }
    for (const sibling of card.children) {
      if (sibling === node) continue;
      if (sibling.classList.contains('ytst-caption') || sibling.classList.contains('ytst-badge')) {
        continue;
      }
      sibling.dataset.ytstHide = '1';
    }
  }

  function ensureCaptionAndBadge(card, videoId, info) {
    let badge = card.querySelector(':scope > .ytst-badge');
    if (!badge) {
      badge = document.createElement('span');
      badge.className = 'ytst-badge';
      card.appendChild(badge);
    }
    updateBadgeText(card, getStatus(videoId));

    let caption = card.querySelector(':scope > .ytst-caption');
    const key = `${videoId}|${info.title}|${info.channel}|${info.channelHref}|${info.timeLabel}`;
    if (caption && caption.dataset.ytstKey === key) return;

    if (!caption) {
      caption = document.createElement('div');
      caption.className = 'ytst-caption';
      card.appendChild(caption);
    }
    caption.dataset.ytstKey = key;

    const titleLink = document.createElement('a');
    titleLink.className = 'ytst-title';
    titleLink.href = `/watch?v=${videoId}`;
    titleLink.textContent = info.title || '';
    titleLink.title = info.title || '';

    const metaRow = document.createElement('div');
    metaRow.className = 'ytst-meta-row';

    if (info.channel) {
      const authorEl = info.channelHref
        ? document.createElement('a')
        : document.createElement('span');
      if (info.channelHref) authorEl.href = info.channelHref;
      authorEl.className = 'ytst-author';
      authorEl.textContent = info.channel;
      authorEl.title = info.channel;
      metaRow.appendChild(authorEl);
    }

    if (info.channel && info.timeLabel) {
      const dot = document.createElement('span');
      dot.className = 'ytst-dot';
      dot.textContent = '•';
      metaRow.appendChild(dot);
    }

    if (info.timeLabel) {
      const timeEl = document.createElement('span');
      timeEl.className = 'ytst-time';
      timeEl.textContent = info.timeLabel;
      metaRow.appendChild(timeEl);
    }

    caption.replaceChildren(titleLink, metaRow);
  }

  function updateBadgeText(card, status) {
    const badge = card.querySelector(':scope > .ytst-badge');
    if (!badge) return;
    if (status === 'seen') badge.textContent = 'SEEN';
    else if (status === 'ack') badge.textContent = 'ACK';
    else badge.textContent = '';
  }

  function ensureToolbar(grid) {
    let toolbar = grid.querySelector(`#${TOOLBAR_ID}`);
    if (!toolbar) {
      toolbar = document.createElement('div');
      toolbar.id = TOOLBAR_ID;

      const stats = document.createElement('div');
      stats.className = 'ytst-stats';
      toolbar.appendChild(stats);

      const filters = [
        { key: 'all', label: 'All' },
        { key: 'new', label: 'New' },
        { key: 'unseen', label: 'Unseen' },
        { key: 'ack', label: 'Ack' },
        { key: 'seen', label: 'Seen' },
      ];

      for (const f of filters) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'ytst-btn';
        btn.dataset.filter = f.key;
        btn.textContent = f.label;
        btn.addEventListener('click', () => {
          currentFilter = f.key;
          updateToolbarUI(toolbar);
          applyFiltersAndStats();
        });
        toolbar.appendChild(btn);
      }

      const contents = grid.querySelector(':scope > #contents');
      if (contents) grid.insertBefore(toolbar, contents);
      else grid.prepend(toolbar);
    }
    updateToolbarUI(toolbar);
  }

  function updateToolbarUI(toolbar) {
    if (!toolbar) return;
    for (const btn of toolbar.querySelectorAll('.ytst-btn')) {
      btn.classList.toggle('active', btn.dataset.filter === currentFilter);
    }
  }

  function updateStats() {
    const toolbar = document.getElementById(TOOLBAR_ID);
    if (!toolbar) return;
    const statsEl = toolbar.querySelector('.ytst-stats');
    if (!statsEl) return;

    let total = 0;
    let newCount = 0;
    let ackCount = 0;
    let seenCount = 0;

    for (const videoId of cardByVideoId.keys()) {
      total++;
      const st = getStatus(videoId);
      if (st === 'seen') seenCount++;
      else if (st === 'ack') ackCount++;
      else newCount++;
    }

    statsEl.textContent = `${total} videos (${newCount} new, ${ackCount} ack, ${seenCount} seen)`;
  }

  function shouldShowCard(status, videoId) {
    if (videoId && videoId === activeHoverVideoId) return true;
    if (currentFilter === 'new') return status === 'new';
    if (currentFilter === 'unseen') return status !== 'seen';
    if (currentFilter === 'ack') return status === 'ack';
    if (currentFilter === 'seen') return status === 'seen';
    return true;
  }

  function applyFiltersAndStats() {
    for (const [videoId, card] of cardByVideoId.entries()) {
      const status = getStatus(videoId);
      card.dataset.ytstStatus = status;
      updateBadgeText(card, status);
      if (shouldShowCard(status, videoId)) {
        delete card.dataset.ytstHidden;
      } else {
        card.dataset.ytstHidden = '1';
      }
    }
    updateStats();
  }

  function setCardStatusInstant(videoId, status) {
    const card = cardByVideoId.get(videoId);
    if (card) {
      card.dataset.ytstStatus = status;
      updateBadgeText(card, status);
    }
    updateStats();
  }

  function findSubscriptionsGrid() {
    const browses = document.querySelectorAll('ytd-browse[page-subtype="subscriptions"]');
    for (const browse of browses) {
      if (browse.hasAttribute('hidden')) continue;
      const grid = browse.querySelector('ytd-rich-grid-renderer');
      const contents = grid && grid.querySelector(':scope > #contents');
      if (grid && contents) return { grid, contents };
    }
    const fallbackGrid = document.querySelector('ytd-browse[page-subtype="subscriptions"] ytd-rich-grid-renderer');
    const fallbackContents = fallbackGrid && fallbackGrid.querySelector(':scope > #contents');
    if (fallbackGrid && fallbackContents) return { grid: fallbackGrid, contents: fallbackContents };
    return null;
  }

  function scanAndSort() {
    if (!isSubscriptionsPage()) {
      stopObserver();
      clearHoverTimer();
      return;
    }

    if (!warnedLegacyScript && document.getElementById('yt-sub-tracker-root')) {
      warnedLegacyScript = true;
      console.warn(
        '[YT Sub Tracker] Detected #yt-sub-tracker-root from an older v1/v2 userscript. Hiding it via CSS — please disable/remove the duplicate script from your userscript manager.'
      );
    }

    injectStyles();
    const found = findSubscriptionsGrid();
    if (!found) return;

    const { grid, contents } = found;
    grid.dataset.ytstActive = '1';
    contents.dataset.ytstActive = '1';
    ensureToolbar(grid);
    ensureObserver(contents);

    const items = contents.querySelectorAll(':scope > ytd-rich-item-renderer');
    const unique = [];
    const seenInDom = new Set();
    cardByVideoId.clear();

    for (let i = 0; i < items.length; i++) {
      const card = items[i];
      const thumbAnchor = findThumbAnchor(card);
      const videoId = thumbAnchor ? extractVideoId(thumbAnchor.getAttribute('href')) : null;

      if (!videoId || seenInDom.has(videoId)) {
        card.dataset.ytstDup = '1';
        continue;
      }

      delete card.dataset.ytstDup;
      seenInDom.add(videoId);
      cardByVideoId.set(videoId, card);
      card.dataset.ytstVideoId = videoId;

      const title = findTitle(card);
      const channelInfo = findChannel(card);
      const timeInfo = findRelativeTime(card);

      isolateThumbnailAndWrap(card, thumbAnchor);
      ensureThumbnailLoaded(thumbAnchor, videoId);
      ensureCaptionAndBadge(card, videoId, {
        title,
        channel: channelInfo.name,
        channelHref: channelInfo.href,
        timeLabel: timeInfo.label,
      });

      unique.push({ card, videoId, ageSeconds: timeInfo.seconds, index: i });
    }

    unique.sort((a, b) => {
      if (a.ageSeconds !== b.ageSeconds) return a.ageSeconds - b.ageSeconds;
      return a.index - b.index;
    });

    for (let pos = 0; pos < unique.length; pos++) {
      if (unique[pos].card.style.order !== String(pos)) {
        unique[pos].card.style.order = String(pos);
      }
    }

    applyFiltersAndStats();
  }

  function scheduleScan() {
    clearTimeout(scanTimer);
    scanTimer = setTimeout(scanAndSort, 150);
  }

  function ensureObserver(contents) {
    if (observer && observer._target === contents) return;
    stopObserver();

    observer = new MutationObserver((mutations) => {
      for (const m of mutations) {
        if (m.type === 'childList') {
          scheduleScan();
          break;
        }
      }
    });

    observer._target = contents;
    observer.observe(contents, { childList: true });
  }

  function stopObserver() {
    if (observer) {
      observer.disconnect();
      observer = null;
    }
  }

  function clearHoverTimer() {
    clearTimeout(hoverAckTimer);
    hoverAckTimer = null;
  }

  document.addEventListener(
    'mouseover',
    (e) => {
      if (!isSubscriptionsPage()) return;
      const target = e.target;
      if (!(target instanceof Element)) return;

      const previewEl = target.closest('ytd-video-preview, #video-preview');
      if (previewEl) {
        const pLink = previewEl.querySelector('a[href*="/watch?v="]');
        const pId = pLink ? extractVideoId(pLink.getAttribute('href')) : null;
        if (pId && pId !== activeHoverVideoId) {
          activeHoverVideoId = pId;
          activeHoverCard = cardByVideoId.get(pId) || null;
          clearHoverTimer();
          hoverAckTimer = setTimeout(() => {
            if (activeHoverVideoId === pId && markAcknowledged(pId)) {
              setCardStatusInstant(pId, getStatus(pId));
            }
          }, HOVER_ACK_MS);
        }
        return;
      }

      const card = target.closest('#contents[data-ytst-active="1"] > ytd-rich-item-renderer');
      if (card) {
        if (card === activeHoverCard) return;
        const vid = card.dataset.ytstVideoId;
        if (!vid) return;

        activeHoverCard = card;
        activeHoverVideoId = vid;
        clearHoverTimer();
        hoverAckTimer = setTimeout(() => {
          if (activeHoverVideoId === vid && markAcknowledged(vid)) {
            setCardStatusInstant(vid, getStatus(vid));
          }
        }, HOVER_ACK_MS);
      } else {
        activeHoverCard = null;
        activeHoverVideoId = null;
        clearHoverTimer();
      }
    },
    true
  );

  function handleOpenAction(e) {
    if (!isSubscriptionsPage()) return;
    if (e.type === 'auxclick' && e.button !== 1) return;

    const target = e.target;
    if (!(target instanceof Element)) return;

    if (target.closest('a[href^="/@"], a[href^="/channel/"], a[href^="/c/"], a[href^="/user/"]')) {
      return;
    }

    const previewEl = target.closest('ytd-video-preview, #video-preview');
    if (previewEl) {
      const pLink = previewEl.querySelector('a[href*="/watch?v="]');
      const vid = (pLink && extractVideoId(pLink.getAttribute('href'))) || activeHoverVideoId;
      if (vid && markSeen(vid)) setCardStatusInstant(vid, 'seen');
      return;
    }

    const watchLink = target.closest(
      '#contents[data-ytst-active="1"] > ytd-rich-item-renderer a[href*="/watch?v="]'
    );
    if (watchLink) {
      const vid = extractVideoId(watchLink.getAttribute('href'));
      if (vid && markSeen(vid)) setCardStatusInstant(vid, 'seen');
    }
  }

  document.addEventListener('click', handleOpenAction, true);
  document.addEventListener('auxclick', handleOpenAction, true);

  window.addEventListener('yt-navigate-finish', () => {
    activeHoverCard = null;
    activeHoverVideoId = null;
    clearHoverTimer();
    setTimeout(scanAndSort, 200);
  });

  window.addEventListener('yt-page-data-updated', () => {
    scheduleScan();
  });

  const bootObserver = new MutationObserver(() => {
    if (isSubscriptionsPage() && findSubscriptionsGrid()) {
      scheduleScan();
    }
  });
  bootObserver.observe(document.documentElement, { childList: true, subtree: true });

  scanAndSort();
  syncTrackerWithExtension();
})();
