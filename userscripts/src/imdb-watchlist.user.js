// ==UserScript==
// @name         IMDb Shared Watchlist Quick Actions
// @namespace    http://tampermonkey.net/
// @version      2.5.2
// @downloadURL  https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest/imdb-watchlist.user.js
// @updateURL    https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest/imdb-watchlist.user.js
// @bundle-dependency libs/core-utils.js
// @bundle-dependency libs/dom-utils.js
// @bundle-dependency libs/api-client.js
// @bundle-dependency libs/watchlist-api.js
// @bundle-dependency libs/ui-components.js
// @description  IMDb Watchlist, Ignore, Hide, and MyMedia actions backed by watchlistd
// @match        https://*.imdb.com/*
// @grant        GM_xmlhttpRequest
// @run-at       document-end
// @connect      127.0.0.1
// @connect      localhost
// @connect      v3.sg.media-imdb.com
// ==/UserScript==

(function () {
  'use strict';

  const { debounce, ready, observeChanges } = globalThis.UserScriptLib.core;
  const { el, setText } = globalThis.UserScriptLib.dom;
  const { createClient } = globalThis.UserScriptLib.watchlistApi;
  const { undoToast, createListModal } = globalThis.UserScriptLib.ui;

  const LEGACY_HIDDEN_KEY = 'tm_locally_hidden_ids';
  const api = createClient(GM_xmlhttpRequest);
  let watchlistIds = new Set();
  let ignoredIds = new Set();
  let hiddenIds = readLegacyHiddenIds();
  let hiddenWork = Promise.resolve();
  let serverOnline = false;
  let hideIgnored = localStorage.getItem('tm_hide_ignored') === 'true';
  let hideInWatchlist = localStorage.getItem('tm_hide_watchlist') === 'true';
  let listModal = null;
  const titleNameCache = new Map();

  function imdbIds(ids) {
    return new Set(ids.filter(id => typeof id === 'string' && /^tt\d+$/i.test(id)).map(id => id.toLowerCase()));
  }

  function readLegacyHiddenIds() {
    try {
      const stored = JSON.parse(localStorage.getItem(LEGACY_HIDDEN_KEY) || '{}');
      if (!stored || typeof stored !== 'object') return new Set();
      return imdbIds(Array.isArray(stored) ? stored : Object.keys(stored).filter(id => stored[id] === true));
    } catch (_) {
      return new Set();
    }
  }

  function forgetLegacyHiddenId(id) {
    const pending = readLegacyHiddenIds();
    if (!pending.delete(id)) return;
    if (pending.size) localStorage.setItem(LEGACY_HIDDEN_KEY, JSON.stringify([...pending]));
    else localStorage.removeItem(LEGACY_HIDDEN_KEY);
  }

  // A focus refresh can return while the user is hiding a title. Keep it in
  // the same queue as edits so an earlier response cannot undo a later edit.
  function queueHiddenWork(action) {
    const result = hiddenWork.then(action);
    hiddenWork = result.catch(() => {});
    return result;
  }

  function refreshHiddenIds() {
    return queueHiddenWork(async () => {
      const stored = await api.getHiddenList().catch(() => null);
      if (!Array.isArray(stored)) return;
      const next = imdbIds(stored);
      for (const id of readLegacyHiddenIds()) {
        if (!next.has(id)) {
          try {
            await api.addHidden(id);
            next.add(id);
          } catch (err) {
            console.error('Failed to import hidden title:', err);
            continue;
          }
        }
        forgetLegacyHiddenId(id);
      }
      for (const id of readLegacyHiddenIds()) next.add(id);
      const changed = next.size !== hiddenIds.size || [...next].some(id => !hiddenIds.has(id));
      hiddenIds = next;
      updateAllButtons();
      if (changed && listModal?.element.dataset.hidden === 'true') {
        listModal.close();
        openListModal(true);
      }
    });
  }

  function setHidden(id, hidden) {
    return queueHiddenWork(async () => {
      if (hidden) await api.addHidden(id);
      else await api.removeHidden(id);
      forgetLegacyHiddenId(id);
      if (hidden) hiddenIds.add(id);
      else hiddenIds.delete(id);
      updateAllButtons();
    });
  }

  async function fetchWatchlistIds() {
    try {
      const [items, ignored] = await Promise.all([
        api.listItems().catch(() => null),
        api.getIgnoredList().catch(() => null)
      ]);
      serverOnline = Array.isArray(items) || Array.isArray(ignored);
      if (Array.isArray(items)) {
        watchlistIds = new Set(items.map(item => String(item.id).toLowerCase()));
      }
      if (Array.isArray(ignored)) {
        ignoredIds = new Set(ignored.map(id => String(id).toLowerCase()));
      }
    } catch (_) {
      serverOnline = false;
    }
    updateAllButtons();
  }

  function showUndoToast(imdbId, title) {
    undoToast({ containerId: 'tm-undo-container', title, onUndo: async () => {
      try {
        await api.restoreItem(imdbId);
        watchlistIds.add(imdbId);
        ignoredIds.delete(imdbId);
        updateAllButtons();
      } catch (err) {
        console.error('Failed to restore show:', err);
      }
    } });
  }

  function styleActionButton(btn, { isChart, margin = 8, background, label, title }) {
    btn.style.cssText = isChart
      ? `padding:0 8px;height:32px;min-width:42px;font-size:11px;font-weight:700;border-radius:4px;border:none;white-space:nowrap;display:inline-flex;align-items:center;justify-content:center;vertical-align:middle;flex-shrink:0;margin-left:6px;cursor:pointer;background:${background};color:#ffffff;`
      : `margin-left:${margin}px;padding:6px 14px;font-size:13px;font-weight:bold;border-radius:4px;cursor:pointer;vertical-align:middle;transition:all 0.2s ease;border:none;background:${background};color:#ffffff;`;
    setText(btn, label);
    btn.title = title;
  }

  function styleButton(btn, isOnList, isChart = false) {
    styleActionButton(btn, {
      isChart, margin: 14, background: isOnList ? '#c62828' : '#2e7d32',
      label: isChart ? (isOnList ? '✕ WL' : '+ WL') : (isOnList ? '✕ Remove' : '+ Watchlist'),
      title: isOnList ? 'Remove from Watchlist' : 'Add to Watchlist'
    });
  }

  function styleIgnoreButton(btn, isIgnored, isChart = false) {
    styleActionButton(btn, {
      isChart, background: isIgnored ? '#616161' : '#333333',
      label: isChart ? (isIgnored ? '✕ Ign' : '⊘ Ign') : (isIgnored ? '✕ Unignore' : '⊘ Ignore'),
      title: isIgnored ? 'Unignore title' : 'Mark title as Ignored'
    });
  }

  function styleHideButton(btn, isHidden, isChart = false) {
    styleActionButton(btn, {
      isChart, background: isHidden ? '#546e7a' : '#37474f',
      label: isHidden ? 'Unhide' : 'Hide',
      title: isHidden ? 'Unhide title' : 'Hide title from IMDb results'
    });
  }

  function createHideButton(imdbId, isChart, title) {
    const btn = el('button', { type: 'button' });
    if (isChart) btn.className = 'tm-chart-hide-btn';
    else btn.id = 'tm-title-hide-btn';
    btn.dataset.id = imdbId;
    styleHideButton(btn, hiddenIds.has(imdbId), isChart);
    btn.onclick = async (e) => {
      e.preventDefault();
      e.stopPropagation();
      const hidden = !hiddenIds.has(imdbId);
      if (title && title !== 'Unknown') titleNameCache.set(imdbId, title);
      btn.disabled = true;
      try {
        await setHidden(imdbId, hidden);
        if (hidden) undoToast({
          containerId: 'tm-undo-container', prefix: 'Hidden', title,
          color: '#607d8b', onUndo: () => setHidden(imdbId, false).catch(reportHideError)
        });
      } catch (err) {
        reportHideError(err);
      } finally {
        btn.disabled = false;
      }
    };
    return btn;
  }

  function createOpenMymediaButton(imdbId, isChart) {
    const btn = el('button', { type: 'button' });
    if (isChart) btn.className = 'tm-chart-open-mymedia-btn';
    else btn.id = 'tm-title-open-mymedia-btn';
    btn.dataset.id = imdbId;
    styleActionButton(btn, {
      isChart, background: '#1565c0', label: 'Open in mymedia',
      title: 'Open this IMDb title in MyMedia'
    });
    btn.onclick = (e) => {
      e.preventDefault();
      e.stopPropagation();
      window.location.href = `mymedia://${imdbId}/view`;
    };
    return btn;
  }

  function ensureOpenMymediaButton(hideBtn, isChart) {
    const selector = isChart ? '.tm-chart-open-mymedia-btn' : '#tm-title-open-mymedia-btn';
    if (hideBtn.nextElementSibling?.matches(selector)) return;
    hideBtn.after(createOpenMymediaButton(hideBtn.dataset.id, isChart));
  }

  function ensureHideButton(ignoreBtn, isChart) {
    const selector = isChart ? '.tm-chart-hide-btn' : '#tm-title-hide-btn';
    let hideBtn = ignoreBtn.nextElementSibling?.matches(selector) ? ignoreBtn.nextElementSibling : null;
    if (!hideBtn) {
      const { id, title } = ignoreBtn.dataset;
      hideBtn = createHideButton(id, isChart, title || id);
      ignoreBtn.after(hideBtn);
    }
    ensureOpenMymediaButton(hideBtn, isChart);
  }

  function groupActionButtons(watchlistBtn, ignoreBtn) {
    const actions = el('span', {
      style: 'display:inline-flex;flex-wrap:wrap;align-items:center;row-gap:4px;min-width:0;max-width:100%;vertical-align:middle;'
    }, watchlistBtn, ignoreBtn);
    return actions;
  }

  function applyRowVisibility(row, imdbId) {
    if (!row) return;
    const isWl = watchlistIds.has(imdbId);
    const isIgn = ignoredIds.has(imdbId);

    const shouldHide = hiddenIds.has(imdbId) || (isWl && hideInWatchlist) || (isIgn && hideIgnored);
    const targetDisplay = shouldHide ? 'none' : '';
    if (row.style.display !== targetDisplay) {
      row.style.display = targetDisplay;
    }

    const targetFilter = isIgn ? 'grayscale(1) opacity(0.4)' : '';
    if (row.style.filter !== targetFilter) {
      row.style.filter = targetFilter;
    }
  }

  function updateFloatingToggle() {
    const hiddenBtn = document.getElementById('tm-floating-show-hidden');
    if (hiddenBtn) setText(hiddenBtn, `📋 Show hidden titles (${hiddenIds.size})`);
    const wlBtn = document.getElementById('tm-floating-watchlist-toggle');
    if (wlBtn) {
      setText(wlBtn, hideInWatchlist ? '✓ Watchlist: Hidden' : '✓ Watchlist: Visible');
      wlBtn.style.background = hideInWatchlist ? '#1b3a24' : '#1c1c1c';
      wlBtn.style.borderColor = hideInWatchlist ? '#4caf50' : '#444';
      wlBtn.style.color = hideInWatchlist ? '#4caf50' : '#ccc';
    }

    const ignBtn = document.getElementById('tm-floating-ignore-toggle');
    if (ignBtn) {
      setText(ignBtn, hideIgnored ? '⊘ Ignored: Hidden' : '⊘ Ignored: Visible');
      ignBtn.style.background = hideIgnored ? '#263238' : '#1c1c1c';
      ignBtn.style.borderColor = hideIgnored ? '#f5c518' : '#444';
      ignBtn.style.color = hideIgnored ? '#f5c518' : '#ccc';
    }
  }

  async function fetchTitleName(id) {
    if (titleNameCache.has(id)) {
      return titleNameCache.get(id);
    }
    const firstLetter = id.charAt(0).toLowerCase();
    const url = `https://v3.sg.media-imdb.com/suggestion/${firstLetter}/${encodeURIComponent(id.toLowerCase())}.json`;
    try {
      const res = await fetch(url);
      if (res.ok) {
        const data = await res.json();
        const match = (data.d || []).find(item => item.id && item.id.toLowerCase() === id.toLowerCase()) || (data.d && data.d[0]);
        if (match && match.l) {
          const yr = match.y ? ` (${match.y})` : '';
          const full = `${match.l}${yr}`;
          titleNameCache.set(id, full);
          return full;
        }
      }
    } catch (_) { }
    return id;
  }

  function reportHideError(err) {
    console.error('Failed to change hidden title:', err);
    alert('Could not update hidden titles in watchlistd.');
  }

  function openListModal(hidden) {
    if (listModal && document.contains(listModal.element)) {
      const wasHidden = listModal.element.dataset.hidden === 'true';
      listModal.close();
      if (wasHidden === hidden) return;
    }
    listModal = createListModal({
      id: 'tm-ignored-modal-overlay',
      title: hidden ? 'Hidden Titles' : 'Ignored Shows',
      items: hidden ? hiddenIds : ignoredIds,
      emptyText: hidden ? 'No hidden titles.' : 'No ignored shows in the list.',
      actionLabel: hidden ? 'Unhide' : '✕ Unignore',
      getUrl: id => `https://www.imdb.com/title/${id}/`,
      getLabel: fetchTitleName,
      onAction: async id => {
        if (hidden) await setHidden(id, false);
        else {
          await api.removeIgnored(id);
          ignoredIds.delete(id);
          updateAllButtons();
        }
      },
      onError: hidden ? reportHideError : err => console.error('Failed to unignore show:', err),
      onClose: () => { listModal = null; }
    });
    listModal.element.dataset.hidden = String(hidden);
  }

  function injectFloatingToggle() {
    if (document.getElementById('tm-floating-container')) {
      updateFloatingToggle();
      return;
    }

    const container = document.createElement('div');
    container.id = 'tm-floating-container';
    container.style.cssText = `
      position: fixed;
      bottom: 24px;
      right: 24px;
      z-index: 2147483640;
      display: flex;
      flex-direction: column;
      gap: 8px;
      align-items: flex-end;
      pointer-events: none;
    `;

    const commonBtnStyle = `
      pointer-events: auto;
      background: #1c1c1c;
      color: #ccc;
      border: 1px solid #444;
      border-radius: 20px;
      padding: 7px 14px;
      font-size: 12px;
      font-weight: bold;
      font-family: Roboto, Helvetica, Arial, sans-serif;
      cursor: pointer;
      box-shadow: 0 4px 14px rgba(0,0,0,0.6);
      transition: all 0.2s ease;
      display: inline-flex;
      align-items: center;
      gap: 6px;
    `;

    const wlBtn = document.createElement('button');
    wlBtn.id = 'tm-floating-watchlist-toggle';
    wlBtn.style.cssText = commonBtnStyle;
    wlBtn.onclick = () => {
      hideInWatchlist = !hideInWatchlist;
      localStorage.setItem('tm_hide_watchlist', hideInWatchlist ? 'true' : 'false');
      updateFloatingToggle();
      updateAllButtons();
    };

    const ignBtn = document.createElement('button');
    ignBtn.id = 'tm-floating-ignore-toggle';
    ignBtn.style.cssText = commonBtnStyle;
    ignBtn.onclick = () => {
      hideIgnored = !hideIgnored;
      localStorage.setItem('tm_hide_ignored', hideIgnored ? 'true' : 'false');
      updateFloatingToggle();
      updateAllButtons();
    };
    const modalBtn = document.createElement('button');
    modalBtn.id = 'tm-floating-show-ignored';
    setText(modalBtn, '📋 Show ignored shows');
    modalBtn.style.cssText = commonBtnStyle;
    modalBtn.onclick = () => openListModal(false);

    const hiddenBtn = document.createElement('button');
    hiddenBtn.id = 'tm-floating-show-hidden';
    hiddenBtn.style.cssText = commonBtnStyle;
    hiddenBtn.onclick = () => openListModal(true);

    container.appendChild(wlBtn);
    container.appendChild(ignBtn);
    container.appendChild(modalBtn);
    container.appendChild(hiddenBtn);
    document.body.appendChild(container);

    updateFloatingToggle();
  }

  function applyTitlePageIgnoredStyle(isIgnored) {
    const titlePageTarget = document.querySelector('section[data-testid="Hero"]') ||
      document.querySelector('section.ipc-page-section--base') ||
      document.querySelector('h1[data-testid="hero__pageTitle"]')?.closest('section');
    if (titlePageTarget) {
      titlePageTarget.style.transition = 'filter 0.2s ease';
      titlePageTarget.style.filter = isIgnored ? 'grayscale(1) opacity(0.4)' : '';
    }
  }

  function detectTitlePageMediaType() {
    try {
      const scripts = document.querySelectorAll('script[type="application/ld+json"]');
      for (const script of scripts) {
        const data = JSON.parse(script.textContent || '{}');
        const t = data['@type'];
        if (t === 'Movie') return 'movie';
        if (t === 'TVSeries' || t === 'TVMiniSeries' || t === 'TVEpisode') return 'tv';
      }
    } catch (_) { }
    const hero = document.querySelector('section[data-testid="Hero"]')?.textContent || '';
    if (hero.includes('TV Series') || hero.includes('TV Mini Series')) return 'tv';
    return 'movie';
  }

  function detectRowMediaType(row) {
    const path = window.location.pathname;
    if (path.includes('/chart/toptv') || path.includes('/chart/tvmeter')) return 'tv';
    if (path.includes('/chart/top') || path.includes('/chart/moviemeter') || path.includes('/chart/boxoffice')) return 'movie';
    const text = row?.textContent || '';
    if (text.includes('TV Series') || text.includes('TV Mini Series')) return 'tv';
    return 'movie';
  }

  function handleActionClick(imdbId, title, mediaType = 'tv') {
    if (watchlistIds.has(imdbId)) {
      if (!serverOnline) {
        alert('Watchlist server is offline at 127.0.0.1:8787');
        return;
      }
      const forgetRemoved = () => {
        watchlistIds.delete(imdbId);
        ignoredIds.delete(imdbId);
        updateAllButtons();
      };
      api.deleteItem(imdbId)
        .then(() => {
          forgetRemoved();
          showUndoToast(imdbId, title);
        })
        .catch((err) => {
          // Another client already removed it, which is the state this click
          // asked for: drop the row here too instead of leaving the button
          // offering to remove a title the daemon no longer has. There is
          // nothing to undo, so no toast.
          if (err.status === 404) {
            forgetRemoved();
            return;
          }
          console.error('Delete failed:', err);
        });
    } else {
      if (ignoredIds.has(imdbId)) {
        api.removeIgnored(imdbId)
          .then(() => {
            ignoredIds.delete(imdbId);
            updateAllButtons();
          })
          .catch(() => { });
      }
      window.location.href = `mymedia://${imdbId}`;
    }
  }

  function handleIgnoreClick(imdbId, title, btn, isChart) {
    if (!serverOnline) {
      alert('Watchlist server is offline at 127.0.0.1:8787');
      return;
    }

    if (ignoredIds.has(imdbId)) {
      api.removeIgnored(imdbId)
        .then(() => {
          ignoredIds.delete(imdbId);
          updateAllButtons();
        })
        .catch((err) => console.error('Unignore failed:', err));
    } else {
      api.addIgnored(imdbId)
        .then(() => {
          ignoredIds.add(imdbId);
          updateAllButtons();
        })
        .catch((err) => console.error('Ignore failed:', err));
    }
  }

  function injectChartButtons() {
    const rows = document.querySelectorAll('li.ipc-metadata-list-summary-item');
    if (!rows || rows.length === 0) return;

    rows.forEach(row => {
      const existingIgnore = row.querySelector('.tm-chart-ignore-btn');
      if (existingIgnore) {
        ensureHideButton(existingIgnore, true);
        return;
      }

      const titleLink = row.querySelector('a.ipc-title-link-wrapper, a.ipc-lockup-overlay');
      if (!titleLink) return;

      const match = titleLink.getAttribute('href')?.match(/\/title\/(tt\d+)/);
      if (!match) return;
      const imdbId = match[1];

      const titleElem = row.querySelector('.cli-title h4, .ipc-title__text');
      const titleText = titleElem ? titleElem.innerText.replace(/^\d+\.\s*/, '').trim() : 'Unknown';

      const watchedBtn = row.querySelector('button[data-testid^="inline-watched-button"]');
      if (!watchedBtn) return;

      const btn = document.createElement('button');
      btn.className = 'tm-chart-watchlist-btn';
      btn.dataset.id = imdbId;
      btn.dataset.title = titleText;
      styleButton(btn, watchlistIds.has(imdbId), true);

      const mediaType = detectRowMediaType(row);
      btn.onclick = (e) => {
        e.preventDefault();
        e.stopPropagation();
        handleActionClick(imdbId, titleText, mediaType);
      };

      const ignoreBtn = document.createElement('button');
      ignoreBtn.className = 'tm-chart-ignore-btn';
      ignoreBtn.dataset.id = imdbId;
      ignoreBtn.dataset.title = titleText;
      const isIgnored = ignoredIds.has(imdbId);
      styleIgnoreButton(ignoreBtn, isIgnored, true);

      ignoreBtn.onclick = (e) => {
        e.preventDefault();
        e.stopPropagation();
        handleIgnoreClick(imdbId, titleText, ignoreBtn, true);
      };

      watchedBtn.after(groupActionButtons(btn, ignoreBtn));
      ensureHideButton(ignoreBtn, true);
      applyRowVisibility(row, imdbId);
    });
  }

  function injectTitlePageButton() {
    const pathMatch = window.location.pathname.match(/\/title\/(tt\d+)/);
    if (!pathMatch) return;
    const imdbId = pathMatch[1];

    const heading = document.querySelector('h1[data-testid="hero__pageTitle"]');
    if (!heading) return;
    const existingIgnore = heading.querySelector('#tm-title-ignore-btn');
    if (existingIgnore) {
      ensureHideButton(existingIgnore, false);
      return;
    }

    const showTitle = heading.innerText.trim();
    const btn = document.createElement('button');
    btn.id = 'tm-title-watchlist-btn';
    btn.dataset.id = imdbId;
    btn.dataset.title = showTitle;
    styleButton(btn, watchlistIds.has(imdbId), false);

    const mediaType = detectTitlePageMediaType();
    btn.onclick = (e) => {
      e.preventDefault();
      handleActionClick(imdbId, showTitle, mediaType);
    };

    const ignoreBtn = document.createElement('button');
    ignoreBtn.id = 'tm-title-ignore-btn';
    ignoreBtn.dataset.id = imdbId;
    ignoreBtn.dataset.title = showTitle;
    const isIgnored = ignoredIds.has(imdbId);
    styleIgnoreButton(ignoreBtn, isIgnored, false);
    applyTitlePageIgnoredStyle(isIgnored);

    ignoreBtn.onclick = (e) => {
      e.preventDefault();
      handleIgnoreClick(imdbId, showTitle, ignoreBtn, false);
    };

    heading.appendChild(groupActionButtons(btn, ignoreBtn));
    ensureHideButton(ignoreBtn, false);
  }

  function updateAllButtons() {
    updateFloatingToggle();

    document.querySelectorAll('.tm-chart-watchlist-btn').forEach(btn => {
      const imdbId = btn.dataset.id;
      const isWl = watchlistIds.has(imdbId);
      styleButton(btn, isWl, true);

      const row = btn.closest('li.ipc-metadata-list-summary-item');
      if (row) {
        applyRowVisibility(row, imdbId);
      }
    });

    document.querySelectorAll('.tm-chart-ignore-btn').forEach(btn => {
      const isIgnored = ignoredIds.has(btn.dataset.id);
      styleIgnoreButton(btn, isIgnored, true);
    });

    document.querySelectorAll('.tm-chart-hide-btn').forEach(btn => {
      styleHideButton(btn, hiddenIds.has(btn.dataset.id), true);
    });
    const titleHideBtn = document.getElementById('tm-title-hide-btn');
    if (titleHideBtn) styleHideButton(titleHideBtn, hiddenIds.has(titleHideBtn.dataset.id), false);

    const titleBtn = document.getElementById('tm-title-watchlist-btn');
    if (titleBtn) {
      styleButton(titleBtn, watchlistIds.has(titleBtn.dataset.id), false);
    }

    const titleIgnoreBtn = document.getElementById('tm-title-ignore-btn');
    if (titleIgnoreBtn) {
      const isIgnored = ignoredIds.has(titleIgnoreBtn.dataset.id);
      styleIgnoreButton(titleIgnoreBtn, isIgnored, false);
      applyTitlePageIgnoredStyle(isIgnored);
    }
  }

  const scheduleInjections = debounce(() => {
    injectChartButtons();
    injectTitlePageButton();
    injectFloatingToggle();
  }, 150);

  function refreshLists() {
    fetchWatchlistIds();
    refreshHiddenIds().catch(err => console.error('Failed to refresh hidden titles:', err));
  }

  function init() {
    injectFloatingToggle();
    injectChartButtons();
    injectTitlePageButton();
    refreshLists();

    observeChanges(document.body, scheduleInjections);
    window.addEventListener('focus', refreshLists);
  }

  ready(init);
})();
