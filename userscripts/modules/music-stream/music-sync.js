(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  const music = lib.music ??= {};

  const PLAY_OUTBOX_PREFIX = 'musicOutbox:';
  const TAG_OUTBOX_PREFIX = 'musicTagOutbox:';
  const MAX_RECORDS_PER_REQUEST = 100;
  const MAX_MATCHES_PER_REQUEST = 200;
  const MAX_QUEUED_MATCHES = 600;
  const MATCH_CACHE_LIMIT = 1024;
  const MATCH_CACHE_TTL_MS = 5 * 60 * 1000;
  const FAILED_MATCH_TTL_MS = 3000;

  function createMusicSync({ window, gmGet, gmSet, gmDelete, gmList, onMatches, onStatus }) {
    const matchCache = new Map();
    const queuedMatches = new Map();
    let matchFlushTimer = null;
    let matching = false;
    let draining = false;
    let retryTimer = null;
    let retryAttempt = 0;
    let serverRevision = null;
    let lastStatus = null;
    let lastError = null;
    let available = false;

    function uuid() {
      if (globalThis.crypto?.randomUUID) return globalThis.crypto.randomUUID();
      const bytes = new Uint8Array(16);
      globalThis.crypto.getRandomValues(bytes);
      return [...bytes].map(value => value.toString(16).padStart(2, '0')).join('');
    }

    function request(action, body = {}) {
      const requestId = uuid();
      return new Promise((resolve, reject) => {
        const finish = callback => value => {
          window.removeEventListener('message', onMessage);
          clearTimeout(timeout);
          callback(value);
        };
        const fail = finish(reject);
        const succeed = finish(resolve);
        const onMessage = event => {
          const response = event.data;
          if (
            event.source !== window || event.origin !== window.location.origin ||
            response?.source !== '__watchers_music_response' ||
            response.request_id !== requestId
          ) return;
          const value = response.response;
          if (!value?.success || value.version !== 1) {
            fail(new Error(value?.error || 'Watchers returned an invalid music response.'));
            return;
          }
          succeed(value);
        };
        const timeout = setTimeout(() => fail(new Error('Watchers music request timed out.')), 10_000);
        window.addEventListener('message', onMessage);
        try {
          window.postMessage({
            source: '__watchers_music_request',
            request_id: requestId,
            action,
            payload: { version: 1, ...body }
          }, window.location.origin);
        } catch (error) {
          fail(error);
        }
      });
    }

    function setError(error) {
      lastError = String(error?.message || error);
      available = false;
      onStatus?.({ available: false, error: lastError });
    }

    function markCacheStale() {
      for (const entry of matchCache.values()) entry.stale = true;
    }

    function setAvailable(status) {
      const recovered = !available;
      available = true;
      retryAttempt = 0;
      lastError = null;
      lastStatus = status;
      const prevRevision = serverRevision;
      if (Number.isSafeInteger(status?.revision)) setRevision(status.revision);
      if (recovered && serverRevision === prevRevision) {
        markCacheStale();
        onMatches?.();
      }
      onStatus?.({ available: true, status, error: null });
    }

    function setRevision(revision) {
      if (!Number.isSafeInteger(revision) || revision < 0 || revision === serverRevision) return;
      serverRevision = revision;
      markCacheStale();
      try { gmSet('musicLocalRevision', revision); } catch (_) { }
      onMatches?.();
    }

    function scheduleRetry() {
      if (retryTimer) return;
      const delay = Math.min(60_000, 1000 * (2 ** retryAttempt));
      retryAttempt++;
      retryTimer = setTimeout(() => {
        retryTimer = null;
        void drainOutbox().then(refresh);
      }, delay);
    }

    function storePlay(trackId, day, requestId = uuid()) {
      if (typeof trackId !== 'string' || !trackId || !Number.isSafeInteger(day) || day <= 0) {
        throw new Error('Invalid music history record.');
      }
      const key = `${PLAY_OUTBOX_PREFIX}${requestId}`;
      gmSet(key, { request_id: requestId, track_id: trackId, day });
      void drainOutbox();
      return requestId;
    }

    function storeTag(tag, blocked, requestId = uuid()) {
      const normalized = String(tag || '').trim().toLowerCase();
      if (!normalized || normalized.length > 128 || typeof blocked !== 'boolean') {
        throw new Error('Invalid music tag change.');
      }
      const key = `${TAG_OUTBOX_PREFIX}${requestId}`;
      gmSet(key, {
        request_id: requestId,
        tag: normalized,
        blocked,
        clock: Date.now()
      });
      void drainOutbox();
      return requestId;
    }

    function mergeRemoteTags(remoteTags) {
      const pendingTagRecords = readOutbox(TAG_OUTBOX_PREFIX).map(([, record]) => record);
      const tags = new Set(Array.isArray(remoteTags) ? remoteTags : []);
      for (const record of pendingTagRecords.sort((a, b) => a.clock - b.clock)) {
        if (record.blocked) tags.add(record.tag);
        else tags.delete(record.tag);
      }
      const value = [...tags];
      gmSet('blacklistedTags', value);
      return value;
    }

    async function refresh() {
      try {
        const [response, tagResponse] = await Promise.all([
          request('status'),
          request('tags')
        ]);
        const status = response.status;
        setAvailable(status);
        const tags = mergeRemoteTags(tagResponse.tags);
        return { available: true, status, tags };
      } catch (error) {
        setError(error);
        scheduleRetry();
        return {
          available: false,
          status: lastStatus,
          tags: [],
          error: lastError
        };
      }
    }

    async function initialize() {
      const result = await refresh();
      if (result.available) await drainOutbox();
      return result;
    }

    function readOutbox(prefix) {
      const records = [];
      for (const key of gmList()) {
        if (!key.startsWith(prefix)) continue;
        const record = gmGet(key, null);
        if (record && typeof record.request_id === 'string') records.push([key, record]);
      }
      return records;
    }

    async function sendOutbox(prefix, action) {
      const records = readOutbox(prefix).slice(0, MAX_RECORDS_PER_REQUEST);
      if (records.length === 0) return 0;
      const payload = await request(action, { records: records.map(([, record]) => record) });
      if (!Array.isArray(payload.acks)) throw new Error(`Watchers did not acknowledge ${action}.`);
      const acknowledged = new Set(payload.acks);
      if (records.some(([, record]) => !acknowledged.has(record.request_id))) {
        throw new Error(`Watchers only partially acknowledged ${action}; pending data was retained.`);
      }
      for (const [key, record] of records) {
        if (acknowledged.has(record.request_id)) gmDelete(key);
      }
      setRevision(payload.revision);
      return records.length;
    }

    async function drainOutbox() {
      if (draining) return;
      draining = true;
      try {
        while (true) {
          const sentPlays = await sendOutbox(PLAY_OUTBOX_PREFIX, 'records');
          const sentTags = await sendOutbox(TAG_OUTBOX_PREFIX, 'tags_set');
          if (sentPlays === 0 && sentTags === 0) break;
        }
        const response = await request('status');
        setAvailable(response.status);
      } catch (error) {
        setError(error);
        scheduleRetry();
      } finally {
        draining = false;
        if (!retryTimer && (readOutbox(PLAY_OUTBOX_PREFIX).length || readOutbox(TAG_OUTBOX_PREFIX).length)) {
          queueMicrotask(() => void drainOutbox());
        }
      }
    }

    function candidateKey(candidate) {
      return JSON.stringify(candidate);
    }

    function lookup(candidate) {
      const key = candidateKey(candidate);
      const now = Date.now();
      const cached = matchCache.get(key);
      if (cached && !cached.stale && cached.expiresAt > now) {
        matchCache.delete(key);
        matchCache.set(key, cached);
        return cached.played;
      }
      if (!queuedMatches.has(key) && queuedMatches.size < MAX_QUEUED_MATCHES) {
        queuedMatches.set(key, { ...candidate, request_id: uuid(), cache_key: key });
        if (!matchFlushTimer) matchFlushTimer = setTimeout(flushMatches, 20);
      }
      return cached ? cached.played : false;
    }

    async function flushMatches() {
      matchFlushTimer = null;
      if (matching) return;
      const candidates = [...queuedMatches.values()].slice(0, MAX_MATCHES_PER_REQUEST);
      for (const candidate of candidates) queuedMatches.delete(candidate.cache_key);
      if (candidates.length === 0) return;

      matching = true;
      let changed = false;
      try {
        const response = await request('match', {
          records: candidates.map(({ cache_key, ...candidate }) => candidate)
        });
        setRevision(response.revision);
        if (!Array.isArray(response.results)) throw new Error('Watchers returned invalid match results.');
        const results = new Map(response.results.map(result => [result.request_id, result.played === true]));
        const expiresAt = Date.now() + MATCH_CACHE_TTL_MS;
        for (const candidate of candidates) {
          const played = results.get(candidate.request_id);
          if (played === undefined) continue;
          const prev = matchCache.get(candidate.cache_key);
          if (prev ? prev.played !== played : played) changed = true;
          cacheMatch(candidate.cache_key, played, expiresAt);
        }
      } catch (error) {
        setError(error);
        scheduleRetry();
        const expiresAt = Date.now() + FAILED_MATCH_TTL_MS;
        for (const candidate of candidates) {
          const prev = matchCache.get(candidate.cache_key);
          if (!prev) cacheMatch(candidate.cache_key, false, expiresAt);
          else prev.expiresAt = Math.min(prev.expiresAt, expiresAt);
        }
      } finally {
        matching = false;
      }

      if (changed) onMatches?.();
      if (queuedMatches.size > 0 && !matchFlushTimer) matchFlushTimer = setTimeout(flushMatches, 20);
    }

    function cacheMatch(key, played, expiresAt) {
      matchCache.delete(key);
      matchCache.set(key, { played, expiresAt, stale: false });
      while (matchCache.size > MATCH_CACHE_LIMIT) {
        matchCache.delete(matchCache.keys().next().value);
      }
    }

    async function syncNow() {
      await drainOutbox();
      const response = await request('sync_now');
      setAvailable(response.status);
      return { published: response.published_records || 0, status: response.status };
    }

    function flushSoon() {
      return request('flush_soon');
    }

    function invalidate() {
      markCacheStale();
      onMatches?.();
    }

    function status() {
      return {
        available,
        status: lastStatus,
        error: lastError,
        pendingPlays: readOutbox(PLAY_OUTBOX_PREFIX).length,
        pendingTags: readOutbox(TAG_OUTBOX_PREFIX).length,
        revision: serverRevision
      };
    }

    const revisionListener = (_key, _oldValue, revision, remote) => {
      if (remote) setRevision(revision);
    };

    return {
      initialize,
      refresh,
      record: storePlay,
      setTag: storeTag,
      lookup,
      syncNow,
      flushSoon,
      invalidate,
      status,
      onRevisionChange: revisionListener
    };
  }

  music.sync = { createMusicSync };
})();
