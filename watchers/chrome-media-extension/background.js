importScripts("youtube_tracker_lib.js");

const HOST_NAME = "com.dotfiles.watchers_media";
const MUSIC_ORIGINS = new Set(["https://soundcloud.com", "https://open.spotify.com"]);
const MUSIC_ACTION_LIMITS = {
  records: 500,
  tags_set: 200,
  match: 300
};
const SPOTIFY_REGEX = /https?:\/\/open\.spotify\.com\/(?:[a-zA-Z_-]+\/)?track\/([a-zA-Z0-9]+)(\?[^\s"'>]*)?|spotify:track:([a-zA-Z0-9]+)/i;
const DOWNLOADER_HOSTS = ["spotidown.app", "ost-songs.app"];

const BOOKMARK_SNAPSHOT_DEBOUNCE_MS = 250;
const BOOKMARK_SNAPSHOT_CHUNK_BYTES = 512 * 1024;
const BOOKMARK_OPERATION_LIMIT = 100;
const BOOKMARK_PROFILE_KEY = "watchers_bookmark_profile_id";
const BOOKMARK_REVISION_KEY = "watchers_bookmark_revision";
const BOOKMARK_OPERATIONS_KEY = "watchers_bookmark_operations_v2";
const LEGACY_BOOKMARK_OPERATIONS_KEY = "watchers_bookmark_operations";
const BOOKMARK_SCHEMA_VERSION = 2;
const BOOKMARK_OPERATION_STATES = new Set([
  "started", "applied", "not_found", "permanent_failure", "retryable_failure", "outcome_unknown"
]);
let nativePort = null;
let reconnectTimer = null;
let reconnectDelayMs = 1000;
let isStreamingActive = false;
let bookmarkSnapshotTimer = null;
let bookmarkSnapshotChain = Promise.resolve();
let bookmarkOperationChain = Promise.resolve();
let bookmarkBridgeAccepted = false;
let bookmarkBridgeSessionId = 0;
let nextSiteVolumeRequestId = 0;
let nextKeyjumpRequestId = 0;
let keyjumpRefreshPromise = null;
let bookmarkProfileIdPromise = null;

// playerId -> { ...player, windowId }
const players = new Map();
const pendingSiteVolumeRequests = new Map();
const pendingKeyjumpRequests = new Map();

function setStreaming(active) {
  isStreamingActive = active;
  for (const p of players.values()) {
    if (p.tab_id > 0) {
      chrome.tabs
        .sendMessage(
          p.tab_id,
          {
            type: "media_command",
            localId: p.local_id,
            action: active ? "start_stream" : "stop_stream"
          },
          { frameId: p.frame_id || 0 }
        )
        .catch(() => {});
    }
  }
}

function connectNative() {
  if (nativePort) return;
  try {
    nativePort = chrome.runtime.connectNative(HOST_NAME);
  } catch (err) {
    scheduleReconnect();
    return;
  }

  reconnectDelayMs = 1000;
  nativePort.onMessage.addListener(handleNativeCommand);
  nativePort.onDisconnect.addListener(() => {
    nativePort = null;
    bookmarkBridgeAccepted = false;
    bookmarkBridgeSessionId = 0;
    failPendingSiteVolumeRequests("The Watchers native host disconnected.");
    failPendingKeyjumpRequests("The Watchers native host disconnected.");
    setStreaming(false);
    scheduleReconnect();
  });

  sendSnapshotToHost();
  void sendBookmarksSnapshot();
}

function scheduleReconnect() {
  if (reconnectTimer) return;
  const delay = reconnectDelayMs;
  reconnectDelayMs = Math.min(reconnectDelayMs * 2, 15000);
  reconnectTimer = setTimeout(() => {
    reconnectTimer = null;
    connectNative();
  }, delay);
}

function postToHost(message) {
  if (!nativePort) {
    connectNative();
    if (!nativePort) return;
  }
  try {
    nativePort.postMessage(message);
  } catch (_err) {
    nativePort = null;
    scheduleReconnect();
  }
}

function scheduleBookmarksSnapshot(delayMs = BOOKMARK_SNAPSHOT_DEBOUNCE_MS) {
  if (bookmarkSnapshotTimer) clearTimeout(bookmarkSnapshotTimer);
  bookmarkSnapshotTimer = setTimeout(() => {
    bookmarkSnapshotTimer = null;
    void sendBookmarksSnapshot();
  }, delayMs);
}

function bookmarkPath(parentPath, title) {
  return parentPath ? `${parentPath} / ${title}` : title;
}

function bookmarkNode(node, folderPath) {
  return {
    id: String(node.id || ""),
    parent_id: String(node.parentId || ""),
    title: String(node.title || ""),
    url: String(node.url || ""),
    date_added_ms: Number(node.dateAdded) || 0,
    date_last_used_ms: Number(node.dateLastUsed) || 0,
    syncing: typeof node.syncing === "boolean" ? node.syncing : null,
    unmodifiable: node.unmodifiable === "managed" ? "managed" : null,
    unmodifiable_known: true,
    folder_type: typeof node.folderType === "string" ? node.folderType : null,
    folder_path: folderPath
  };
}

function collectBookmarkTree(node, parentPath, bookmarks, folders) {
  if (typeof node.url === "string" && node.url) {
    bookmarks.push(bookmarkNode(node, parentPath));
    return;
  }

  const path = node.title ? bookmarkPath(parentPath, node.title) : parentPath;
  if (node.id && node.title) {
    folders.push({
      id: String(node.id),
      parent_id: String(node.parentId || ""),
      title: String(node.title),
      path
    });
  }
  for (const child of node.children || []) {
    collectBookmarkTree(child, path, bookmarks, folders);
  }
}

async function buildBookmarksSnapshot() {
  const roots = await chrome.bookmarks.getTree();
  const profileId = await getBookmarkProfileId();
  const storedRevision = await chrome.storage.local.get(BOOKMARK_REVISION_KEY);
  const previousRevision = Number(storedRevision?.[BOOKMARK_REVISION_KEY]) || 0;
  const revision = Math.max(Date.now(), previousRevision + 1);
  await chrome.storage.local.set({ [BOOKMARK_REVISION_KEY]: revision });
  const bookmarks = [];
  const folders = [];
  for (const root of roots) {
    collectBookmarkTree(root, "", bookmarks, folders);
  }
  return {
    type: "bookmarks_snapshot",
    profile_id: profileId,
    revision,
    bookmarks,
    folders
  };
}

async function sendBookmarksSnapshot() {
  if (!chrome.bookmarks?.getTree) return;
  bookmarkSnapshotChain = bookmarkSnapshotChain
    .then(async () => {
      const snapshot = await buildBookmarksSnapshot();
      const encoded = new TextEncoder().encode(JSON.stringify(snapshot));
      if (encoded.length <= BOOKMARK_SNAPSHOT_CHUNK_BYTES) {
        postToHost(snapshot);
        return;
      }
      for (const message of bookmarkSnapshotChunks(snapshot)) postToHost(message);
    })
    .catch((err) => console.error("Watchers: could not read Chrome bookmarks", err));
  return bookmarkSnapshotChain;
}

function bookmarkSnapshotChunks(snapshot) {
  const chunks = [];
  let current = { bookmarks: [], folders: [] };
  const encodedSize = (chunk) => new TextEncoder().encode(JSON.stringify({
    type: "bookmarks_snapshot_chunk",
    profile_id: snapshot.profile_id,
    revision: snapshot.revision,
    chunk_index: 999999,
    chunk_count: 999999,
    bookmarks: chunk.bookmarks,
    folders: chunk.folders
  })).length;
  const hasItems = (chunk) => chunk.bookmarks.length > 0 || chunk.folders.length > 0;

  for (const [field, entries] of [["bookmarks", snapshot.bookmarks], ["folders", snapshot.folders]]) {
    for (const entry of entries) {
      current[field].push(entry);
      if (encodedSize(current) <= BOOKMARK_SNAPSHOT_CHUNK_BYTES) continue;

      current[field].pop();
      if (!hasItems(current)) {
        throw new Error("A Chrome bookmark is too large to send through Native Messaging.");
      }
      chunks.push(current);
      current = { bookmarks: [], folders: [] };
      current[field].push(entry);
      if (encodedSize(current) > BOOKMARK_SNAPSHOT_CHUNK_BYTES) {
        throw new Error("A Chrome bookmark is too large to send through Native Messaging.");
      }
    }
  }
  if (hasItems(current)) chunks.push(current);

  return chunks.map((chunk, index) => ({
    type: "bookmarks_snapshot_chunk",
    profile_id: snapshot.profile_id,
    revision: snapshot.revision,
    chunk_index: index,
    chunk_count: chunks.length,
    bookmarks: chunk.bookmarks,
    folders: chunk.folders
  }));
}

function newBookmarkProfileId() {
  if (globalThis.crypto?.randomUUID) return globalThis.crypto.randomUUID();
  if (globalThis.crypto?.getRandomValues) {
    const bytes = new Uint8Array(16);
    globalThis.crypto.getRandomValues(bytes);
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    const hex = Array.from(bytes, (byte) => byte.toString(16).padStart(2, "0")).join("");
    return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`;
  }
  throw new Error("Secure profile identity generation is unavailable.");
}

async function getBookmarkProfileId() {
  if (!bookmarkProfileIdPromise) {
    bookmarkProfileIdPromise = (async () => {
      const stored = await chrome.storage.local.get(BOOKMARK_PROFILE_KEY);
      const current = stored?.[BOOKMARK_PROFILE_KEY];
      if (typeof current === "string" &&
          /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i.test(current)) {
        return current;
      }
      const profileId = newBookmarkProfileId();
      await chrome.storage.local.set({ [BOOKMARK_PROFILE_KEY]: profileId });
      return profileId;
    })().catch((error) => {
      bookmarkProfileIdPromise = null;
      throw error;
    });
  }
  return bookmarkProfileIdPromise;
}

async function bookmarkOperationRecords() {
  const stored = await chrome.storage.local.get(BOOKMARK_OPERATIONS_KEY);
  const value = stored?.[BOOKMARK_OPERATIONS_KEY];
  if (!value) {
    const profileId = await getBookmarkProfileId();
    const legacy = await chrome.storage.local.get(LEGACY_BOOKMARK_OPERATIONS_KEY);
    const legacyOperations = legacy?.[LEGACY_BOOKMARK_OPERATIONS_KEY];
    const operations = {};
    if (legacyOperations && typeof legacyOperations === "object" && !Array.isArray(legacyOperations)) {
      for (const [operationId, entry] of Object.entries(legacyOperations)) {
        if (!entry || typeof entry !== "object") continue;
        operations[operationId] = {
          profile_id: profileId,
          state: "applied",
          action: "create",
          bookmark_id: typeof entry.bookmark_id === "string" ? entry.bookmark_id : "",
          applied_at_ms: Number(entry.applied_at_ms) || 0,
          migrated_from_schema: 1
        };
      }
    }
    const migrated = { schema_version: BOOKMARK_SCHEMA_VERSION, operations };
    await chrome.storage.local.set({ [BOOKMARK_OPERATIONS_KEY]: migrated });
    return migrated;
  }
  if (value.schema_version !== BOOKMARK_SCHEMA_VERSION ||
      !value.operations || typeof value.operations !== "object" ||
      Array.isArray(value.operations)) {
    throw new Error("Stored bookmark operation records have an unsupported format.");
  }
  for (const [operationId, entry] of Object.entries(value.operations)) {
    if (!operationId || operationId.length > 128 || !entry || typeof entry !== "object" ||
        Array.isArray(entry) || !BOOKMARK_OPERATION_STATES.has(entry.state) ||
        typeof entry.profile_id !== "string" || !entry.profile_id ||
        !["create", "delete"].includes(entry.action)) {
      throw new Error("Stored bookmark operation receipt is malformed; mutations are paused.");
    }
    const migrated = entry.migrated_from_schema === 1;
    if (entry.state === "applied" && !migrated &&
        (typeof entry.bookmark_id !== "string" || !entry.bookmark_id)) {
      throw new Error("Stored applied bookmark receipt has no Chrome bookmark identity.");
    }
    if (entry.state === "not_found" && entry.action !== "delete") {
      throw new Error("Stored not-found receipt does not describe a delete operation.");
    }
    if (entry.state === "started" && entry.action === "create" &&
        (typeof entry.url !== "string" || !entry.url || typeof entry.title !== "string" ||
         !entry.title || typeof entry.parent_id !== "string" || !entry.parent_id)) {
      throw new Error("Stored in-flight create receipt is incomplete; mutations are paused.");
    }
    if (entry.state === "started" && entry.action === "delete" &&
        (typeof entry.bookmark_id !== "string" || !entry.bookmark_id ||
         typeof entry.parent_id !== "string" || !entry.parent_id ||
         typeof entry.url !== "string" || !entry.url || typeof entry.title !== "string" ||
         !Number.isFinite(Number(entry.expected_date_added_ms)) ||
         Number(entry.expected_date_added_ms) <= 0)) {
      throw new Error("Stored in-flight delete receipt is incomplete; mutations are paused.");
    }
  }
  return value;
}

async function writeBookmarkOperationRecord(operationId, profileId, patch) {
  const records = await bookmarkOperationRecords();
  const previous = records.operations[operationId] || {};
  records.operations[operationId] = {
    ...previous,
    ...patch,
    profile_id: profileId,
    updated_at_ms: Date.now()
  };
  await chrome.storage.local.set({ [BOOKMARK_OPERATIONS_KEY]: records });
  return records.operations[operationId];
}

function findNodeInTree(roots, id) {
  const stack = [...(roots || [])];
  while (stack.length) {
    const node = stack.pop();
    if (String(node.id) === String(id)) return node;
    stack.push(...(node.children || []));
  }
  return null;
}

async function getConfirmedBookmarkNode(id) {
  try {
    const nodes = await chrome.bookmarks.get(id);
    if (Array.isArray(nodes) && nodes.length) return { kind: "found", node: nodes[0] };
  } catch (getError) {
    try {
      const roots = await chrome.bookmarks.getTree();
      const node = findNodeInTree(roots, id);
      return node ? { kind: "found", node } : { kind: "absent" };
    } catch (treeError) {
      return { kind: "unknown", error: treeError?.message || getError?.message || "Chrome bookmark lookup failed." };
    }
  }
  try {
    const roots = await chrome.bookmarks.getTree();
    const node = findNodeInTree(roots, id);
    return node ? { kind: "found", node } : { kind: "absent" };
  } catch (error) {
    return { kind: "unknown", error: error?.message || "Chrome bookmark lookup failed." };
  }
}

async function accountBackedOtherFolder() {
  const roots = await chrome.bookmarks.getTree();
  const folders = [];
  const stack = [...roots];
  while (stack.length) {
    const node = stack.pop();
    if (!node.url && node.folderType === "other" && node.syncing === true) folders.push(node);
    stack.push(...(node.children || []));
  }
  const writable = folders.filter((node) => node.unmodifiable !== "managed");
  if (writable.length !== 1) {
    throw new Error(writable.length === 0
      ? "The account-backed Other bookmarks folder is unavailable or not writable."
      : "More than one account-backed Other bookmarks folder was found; choose a destination in Chrome.");
  }
  return writable[0];
}

async function applyCreateBookmark(operation) {
  if (typeof operation.operation_id !== "string" || !operation.operation_id ||
      operation.operation_id.length > 128 || typeof operation.url !== "string" ||
      !operation.url || (operation.title !== undefined && typeof operation.title !== "string") ||
      !/^[a-z][a-z0-9+.-]*:/i.test(operation.url)) {
    return { status: "permanent_failure", error: "Create requires an absolute URL." };
  }
  if (operation.bookmark_id || operation.parent_id || operation.expected_date_added_ms !== undefined) {
    return { status: "permanent_failure", error: "Create cannot contain a bookmark instance identity." };
  }
  const profileId = await getBookmarkProfileId();
  if (operation.profile_id !== profileId) {
    return { status: "profile_mismatch", error: "This operation belongs to a different Chrome profile." };
  }
  if (!operation.operation_id || typeof operation.operation_id !== "string") {
    return { status: "permanent_failure", error: "Create requires an operation ID." };
  }

  const records = await bookmarkOperationRecords();
  const previous = records.operations[operation.operation_id];
  if (previous) {
    if (previous.profile_id !== profileId) {
      return { status: "profile_mismatch", error: "The stored operation belongs to a different Chrome profile." };
    }
    if (!previous.migrated_from_schema &&
        (previous.action !== "create" || previous.url !== operation.url ||
         previous.title !== (operation.title || operation.url))) {
      return { status: "conflict", error: "This operation ID was already used for a different bookmark request." };
    }
    if (previous.state === "applied") {
      const lookup = previous.bookmark_id
        ? await getConfirmedBookmarkNode(previous.bookmark_id)
        : { kind: "absent" };
      if (lookup.kind === "unknown") {
        return { status: "outcome_unknown", error: lookup.error || "The prior creation receipt exists, but Chrome could not confirm the bookmark's current state." };
      }
      if (lookup.kind === "absent") {
        return { status: "applied_missing", error: "This operation was applied earlier; its bookmark no longer exists." };
      }
      const recordedNode = {
        ...lookup.node,
        id: previous.bookmark_id,
        parentId: previous.parent_id || lookup.node.parentId,
        url: typeof previous.url === "string" ? previous.url : lookup.node.url,
        title: typeof previous.title === "string" ? previous.title : lookup.node.title,
        dateAdded: Number(previous.date_added_ms) || lookup.node.dateAdded
      };
      if (previous.migrated_from_schema &&
          (recordedNode.url !== operation.url ||
           recordedNode.title !== (operation.title || operation.url))) {
        return { status: "conflict", error: "The legacy receipt proves an earlier creation, but its original bookmark details are unavailable." };
      }
      return { status: "applied", bookmark: bookmarkNode(recordedNode, "") };
    }
    if (previous.state === "started" || previous.state === "outcome_unknown") {
      // The tree is useful evidence for a human review, but no Chrome API field
      // proves that a matching bookmark came from this operation.
      return { status: "outcome_unknown", error: "Creation started earlier, but Chrome did not record its result. Review the bookmark tree before creating again." };
    }
    if (previous.state === "permanent_failure" || previous.state === "retryable_failure") {
      return { status: previous.state, error: previous.error || "This operation has a recorded failure." };
    }
  }

  const folder = await accountBackedOtherFolder();
  // The intent is durable before Chrome is called. If the receipt write after
  // create fails, the next replay sees started and will not create again.
  await writeBookmarkOperationRecord(operation.operation_id, profileId, {
    state: "started",
    action: "create",
    url: operation.url,
    title: operation.title || operation.url,
    parent_id: String(folder.id),
    started_at_ms: Date.now()
  });

  let node;
  try {
    node = await chrome.bookmarks.create({
      parentId: String(folder.id),
      title: operation.title || operation.url,
      url: operation.url
    });
  } catch (error) {
    const result = { state: "permanent_failure", error: error?.message || "Chrome rejected the bookmark creation." };
    try { await writeBookmarkOperationRecord(operation.operation_id, profileId, result); } catch (_storageError) {}
    return { status: result.state, error: result.error };
  }

  try {
    await writeBookmarkOperationRecord(operation.operation_id, profileId, {
      state: "applied",
      action: "create",
      bookmark_id: String(node.id),
      parent_id: String(node.parentId || folder.id),
      date_added_ms: Number(node.dateAdded) || 0,
      applied_at_ms: Date.now()
    });
  } catch (error) {
    return { status: "outcome_unknown", error: "Chrome created the bookmark, but its receipt could not be saved. Review the tree; this operation will not be replayed automatically." };
  }
  return { status: "applied", bookmark: bookmarkNode(node, "") };
}

async function applyDeleteBookmark(operation) {
  const profileId = await getBookmarkProfileId();
  if (operation.profile_id !== profileId) {
    return { status: "profile_mismatch", error: "This operation belongs to a different Chrome profile." };
  }
  if (!operation.operation_id || !operation.bookmark_id || !operation.parent_id ||
      !operation.url || typeof operation.title !== "string" ||
      !Number.isFinite(Number(operation.expected_date_added_ms)) ||
      Number(operation.expected_date_added_ms) <= 0) {
    return { status: "permanent_failure", error: "Delete requires the complete Chrome bookmark identity." };
  }

  const records = await bookmarkOperationRecords();
  const previous = records.operations[operation.operation_id];
  if (previous && previous.profile_id !== profileId) {
    return { status: "profile_mismatch", error: "The stored operation belongs to a different Chrome profile." };
  }
  if (previous && (previous.action !== "delete" || previous.bookmark_id !== operation.bookmark_id ||
      previous.parent_id !== operation.parent_id || previous.url !== operation.url ||
      previous.title !== operation.title ||
      Number(previous.expected_date_added_ms) !== Number(operation.expected_date_added_ms))) {
    return { status: "conflict", error: "This operation ID was already used for a different bookmark request." };
  }
  if (previous?.state === "applied" || previous?.state === "not_found") {
    return { status: previous.state };
  }

  const lookup = await getConfirmedBookmarkNode(operation.bookmark_id);
  if (lookup.kind === "unknown") return { status: "outcome_unknown", error: lookup.error };
  if (lookup.kind === "absent") {
    try {
      await writeBookmarkOperationRecord(operation.operation_id, profileId, {
        state: "not_found", action: "delete", bookmark_id: operation.bookmark_id,
        parent_id: operation.parent_id, url: operation.url, title: operation.title,
        expected_date_added_ms: Number(operation.expected_date_added_ms),
        applied_at_ms: Date.now()
      });
    } catch (error) {
      return { status: "outcome_unknown", error: error?.message || "Could not save the delete receipt." };
    }
    return { status: "not_found" };
  }
  const node = lookup.node;
  if (!node.url) return { status: "conflict", error: "The selected Chrome node is a folder." };
  if (node.unmodifiable === "managed") {
    return { status: "permanent_failure", error: "Chrome does not allow this managed bookmark to be changed." };
  }
  if (String(node.parentId || "") !== String(operation.parent_id)) {
    return { status: "conflict", error: "The bookmark moved after it was selected." };
  }
  if (node.url !== operation.url) {
    return { status: "conflict", error: "The bookmark URL changed after it was queued." };
  }
  if ((node.title || "") !== operation.title) {
    return { status: "conflict", error: "The bookmark title changed after it was selected." };
  }
  if (Number(node.dateAdded) !== Number(operation.expected_date_added_ms)) {
    return { status: "conflict", error: "The bookmark was replaced after it was queued." };
  }

  await writeBookmarkOperationRecord(operation.operation_id, profileId, {
    state: "started", action: "delete", bookmark_id: String(operation.bookmark_id),
    parent_id: String(operation.parent_id), url: operation.url, title: operation.title,
    expected_date_added_ms: Number(operation.expected_date_added_ms), started_at_ms: Date.now()
  });
  try {
    await chrome.bookmarks.remove(operation.bookmark_id);
  } catch (error) {
    const after = await getConfirmedBookmarkNode(operation.bookmark_id);
    if (after.kind === "absent") {
      await writeBookmarkOperationRecord(operation.operation_id, profileId, {
        state: "applied", action: "delete", bookmark_id: String(operation.bookmark_id),
        applied_at_ms: Date.now()
      });
      return { status: "applied" };
    }
    return { status: "outcome_unknown", error: error?.message || "Chrome deletion outcome is unknown." };
  }
  try {
    await writeBookmarkOperationRecord(operation.operation_id, profileId, {
      state: "applied", action: "delete", bookmark_id: String(operation.bookmark_id),
      parent_id: String(operation.parent_id), url: operation.url, title: operation.title,
      expected_date_added_ms: Number(operation.expected_date_added_ms),
      applied_at_ms: Date.now()
    });
  } catch (error) {
    return { status: "outcome_unknown", error: error?.message || "Chrome deleted the bookmark, but its receipt could not be saved." };
  }
  return { status: "applied" };
}

async function applyBookmarkOperation(operation) {
  if (!operation || typeof operation !== "object") {
    return { operation_id: "", status: "failed", error: "Invalid bookmark operation." };
  }
  try {
    if (operation.action === "create") {
      return { operation_id: operation.operation_id, ...(await applyCreateBookmark(operation)) };
    }
    if (operation.action === "delete") {
      return { operation_id: operation.operation_id, ...(await applyDeleteBookmark(operation)) };
    }
    return { operation_id: operation.operation_id, status: "permanent_failure", error: "Unknown action." };
  } catch (err) {
    return {
      operation_id: operation.operation_id,
      status: "retryable_failure",
      error: err?.message || "Chrome rejected the bookmark operation."
    };
  }
}

async function applyBookmarkBatch(requestId, profileId, operations) {
  const results = [];
  for (const operation of operations) {
    results.push({
      ...(await applyBookmarkOperation(operation)),
      operation_id: operation?.operation_id || "",
      profile_id: profileId
    });
  }
  postToHost({
    type: "bookmarks_result",
    request_id: requestId,
    profile_id: profileId,
    session_id: bookmarkBridgeSessionId,
    results
  });
  scheduleBookmarksSnapshot(0);
}

function queueBookmarkBatch(msg) {
  if (typeof msg.request_id !== "string" || msg.request_id.length < 1 || msg.request_id.length > 128) {
    return;
  }
  if (typeof msg.profile_id !== "string" || msg.profile_id.length < 1 ||
      !Number.isSafeInteger(msg.session_id) || msg.session_id < 1 ||
      !Array.isArray(msg.operations) || msg.operations.length < 1 ||
      msg.operations.length > BOOKMARK_OPERATION_LIMIT) {
    return;
  }
  void getBookmarkProfileId().then((profileId) => {
    if (!bookmarkBridgeAccepted || msg.session_id !== bookmarkBridgeSessionId) {
      postToHost({
        type: "bookmarks_result", request_id: msg.request_id, profile_id: profileId,
        session_id: msg.session_id,
        results: msg.operations.map((operation) => ({
          operation_id: operation?.operation_id || "",
          profile_id: profileId,
          status: "retryable_failure",
          error: "The Watchers bridge session is not ready."
        }))
      });
      return;
    }
    if (profileId !== msg.profile_id) {
      postToHost({
        type: "bookmarks_result", request_id: msg.request_id, profile_id: profileId,
        session_id: msg.session_id,
        results: msg.operations.map((operation) => ({
          operation_id: operation?.operation_id || "",
          profile_id: profileId,
          status: "profile_mismatch",
          error: "The requested Chrome profile is not active."
        }))
      });
      return;
    }
    bookmarkOperationChain = bookmarkOperationChain
      .then(() => applyBookmarkBatch(msg.request_id, profileId, msg.operations))
      .catch((err) => console.error("Watchers: bookmark batch failed", err));
  }).catch((err) => {
    console.error("Watchers: could not establish bookmark profile identity", err);
  });
}

function normalizeHostname(value) {
  if (typeof value !== "string") return null;
  const hostname = value.trim().toLowerCase().replace(/\.$/, "");
  if (!hostname || hostname.length > 253) return null;
  const labels = hostname.split(".");
  if (labels.some((label) =>
    !label || label.length > 63 || !/^[a-z0-9](?:[a-z0-9-]*[a-z0-9])?$/.test(label)
  )) return null;
  return hostname.replace(/^www\./, "");
}

function hostnameFromUrl(value) {
  try {
    const url = new URL(value);
    if (url.protocol !== "http:" && url.protocol !== "https:") return null;
    return normalizeHostname(url.hostname);
  } catch (_err) {
    return null;
  }
}

function isPopupSender(sender) {
  return sender?.id === chrome.runtime.id &&
    typeof sender.url === "string" &&
    sender.url.startsWith(chrome.runtime.getURL("popup.html"));
}

function isYouTubeContentSender(sender) {
  if (sender?.id !== chrome.runtime.id || typeof sender.url !== "string") return false;
  try {
    return new URL(sender.url).origin === "https://www.youtube.com";
  } catch {
    return false;
  }
}

function isDownloaderPageSender(sender) {
  try {
    const url = new URL(sender?.url || sender?.tab?.url || "");
    return url.protocol === "https:" && DOWNLOADER_HOSTS.some((host) =>
      url.hostname === host || url.hostname.endsWith(`.${host}`)
    );
  } catch (_err) {
    return false;
  }
}

async function addClipboardItem(text) {
  if (typeof text !== "string") return;
  const clean = text.trim();
  if (!clean) return;

  const data = await chrome.storage.local.get({ clipboardHistory: [] });
  const history = Array.isArray(data.clipboardHistory) ? data.clipboardHistory : [];
  const updated = history.filter((item) => item !== clean);
  updated.unshift(clean);
  await chrome.storage.local.set({ clipboardHistory: updated.slice(0, 10) });
}

function flashBadge(text, color) {
  chrome.action.setBadgeText({ text });
  chrome.action.setBadgeBackgroundColor({ color });
  setTimeout(() => {
    void queueYouTubeBadgeUpdate();
  }, 3000);
}

function findSpotifyTrackUrl(history) {
  for (const item of history) {
    if (typeof item !== "string") continue;
    const match = item.match(SPOTIFY_REGEX);
    if (!match) continue;
    return match[0].startsWith("spotify:track:")
      ? `https://open.spotify.com/track/${match[3]}`
      : match[0];
  }
  return null;
}

async function handleSpotifyDownload(message, sender) {
  if (!isPopupSender(sender)) {
    return { ok: false, error: "Use the Watchers extension popup to start a download." };
  }

  await addClipboardItem(message.clipboardText);
  const data = await chrome.storage.local.get({ clipboardHistory: [] });
  const history = Array.isArray(data.clipboardHistory) ? data.clipboardHistory : [];
  const matchedUrl = findSpotifyTrackUrl(history);
  if (!matchedUrl) {
    flashBadge("NONE", "#E22134");
    return { ok: false, error: "No Spotify track link found in the clipboard or recent history." };
  }

  flashBadge("DL", "#1DB954");
  await chrome.storage.local.set({ pending_download_url: matchedUrl });
  const encoded = encodeURIComponent(matchedUrl);
  await chrome.tabs.create({ url: `https://spotidown.app/en7#download=${encoded}` });
  return { ok: true };
}

async function popupSiteContext(msg, sender) {
  if (!isPopupSender(sender)) return null;
  const hostname = normalizeHostname(msg.hostname);
  const tabId = Number(msg.tab_id);
  if (!hostname || !Number.isInteger(tabId) || tabId < 0) return null;

  try {
    const tab = await chrome.tabs.get(tabId);
    if (!tab || hostnameFromUrl(tab.url) !== hostname) return null;
  } catch (_err) {
    return null;
  }
  return { hostname, tabId };
}

function requestSiteVolume(type, hostname, volume) {
  return new Promise((resolve) => {
    const requestId = `site-volume-${Date.now()}-${++nextSiteVolumeRequestId}`;
    const timeout = setTimeout(() => {
      pendingSiteVolumeRequests.delete(requestId);
      resolve({ ok: false, error: "Timed out talking to the Watchers native host." });
    }, 5000);

    pendingSiteVolumeRequests.set(requestId, (response) => {
      clearTimeout(timeout);
      resolve(response);
    });
    postToHost({ type, request_id: requestId, hostname, volume });
  });
}

function failPendingSiteVolumeRequests(error) {
  for (const resolve of pendingSiteVolumeRequests.values()) {
    resolve({ ok: false, error });
  }
  pendingSiteVolumeRequests.clear();
}

function requestKeyjumpConfig(type, key, value) {
  return new Promise((resolve) => {
    const requestId = `keyjump-${Date.now()}-${++nextKeyjumpRequestId}`;
    const timeout = setTimeout(() => {
      pendingKeyjumpRequests.delete(requestId);
      resolve({ ok: false, error: "Timed out talking to the Watchers native host." });
    }, 5000);

    pendingKeyjumpRequests.set(requestId, { resolve, timeout });
    const message = { type, request_id: requestId };
    if (type === "keyjump_config_set") {
      message.key = key;
      message.value = value;
    }
    postToHost(message);
  });
}

function failPendingKeyjumpRequests(error) {
  for (const [requestId, pending] of pendingKeyjumpRequests) {
    clearTimeout(pending.timeout);
    pending.resolve({ ok: false, error });
    pendingKeyjumpRequests.delete(requestId);
  }
}

async function cacheKeyjumpSettings(options) {
  if (!options || typeof options !== "object" || Array.isArray(options)) return;
  const stored = await chrome.storage.local.get("keyjumpSettings");
  if (JSON.stringify(stored.keyjumpSettings) === JSON.stringify(options)) return;
  await chrome.storage.local.set({ keyjumpSettings: options });
}

function refreshKeyjumpSettings() {
  if (keyjumpRefreshPromise) return keyjumpRefreshPromise;
  keyjumpRefreshPromise = requestKeyjumpConfig("keyjump_config_get")
    .finally(() => { keyjumpRefreshPromise = null; });
  return keyjumpRefreshPromise;
}

async function handleKeyjumpConfigMessage(message, sender) {
  if (!isPopupSender(sender)) {
    return { ok: false, error: "Key Jump settings are available in the Watchers popup." };
  }

  if (message.type === "keyjump_config_get") {
    const response = await requestKeyjumpConfig("keyjump_config_get");
    if (response.ok) return response;

    try {
      const cached = await chrome.storage.local.get("keyjumpSettings");
      if (cached.keyjumpSettings) {
        return { ok: true, options: cached.keyjumpSettings, warning: response.error };
      }
    } catch (_err) { }
    return response;
  }

  const allowedKeys = new Set([
    "activationShortcut",
    "newTabActivationShortcut",
    "autoTrigger",
    "activateNewTab",
    "ignoreWhileInputFocused"
  ]);
  if (!allowedKeys.has(message.key)) {
    return { ok: false, error: "Unknown Key Jump setting." };
  }
  return requestKeyjumpConfig("keyjump_config_set", message.key, message.value);
}

async function updateTabSiteVolume(tabId, hostname, volume) {
  try {
    await chrome.tabs.sendMessage(
      tabId,
      { type: "site_volume_update", hostname, volume }
    );
    return true;
  } catch (_err) {
    return false;
  }
}

async function applySavedSiteVolume(tab) {
  if (!Number.isInteger(tab?.id)) return;
  const hostname = hostnameFromUrl(tab.url);
  if (!hostname) return;
  const response = await requestSiteVolume("site_volume_get", hostname, null);
  if (response.ok) {
    await updateTabSiteVolume(tab.id, hostname, response.volume);
  }
}

async function applySavedVolumeToOpenTabs() {
  try {
    const openTabs = await chrome.tabs.query({});
    for (const tab of openTabs) {
      void applySavedSiteVolume(tab);
    }
  } catch (_err) {}
}

async function handlePopupVolumeMessage(msg, sender) {
  const context = await popupSiteContext(msg, sender);
  if (!context) return { ok: false, error: "The active page is not available." };

  if (msg.type === "site_volume_apply") {
    if (msg.volume !== null && (!Number.isInteger(msg.volume) || msg.volume < 0 || msg.volume > 100)) {
      return { ok: false, error: "Volume must be between 0 and 100." };
    }
    const applied = await updateTabSiteVolume(context.tabId, context.hostname, msg.volume);
    return applied
      ? { ok: true }
      : { ok: false, error: "The page is not ready to receive volume changes." };
  }

  if (msg.type === "site_volume_get") {
    return requestSiteVolume("site_volume_get", context.hostname, null);
  }

  if (msg.type === "site_volume_set") {
    if (msg.volume !== null && (!Number.isInteger(msg.volume) || msg.volume < 0 || msg.volume > 100)) {
      return { ok: false, error: "Volume must be between 0 and 100." };
    }
    const response = await requestSiteVolume("site_volume_set", context.hostname, msg.volume);
    if (response.ok) {
      response.applied = await updateTabSiteVolume(context.tabId, context.hostname, msg.volume);
    }
    return response;
  }

  return { ok: false, error: "Unknown site volume action." };
}

function sendSnapshotToHost() {
  postToHost({
    type: "snapshot",
    players: Array.from(players.values())
  });
}

function sendCommandToPlayer(player, action, value) {
  if (!player || player.tab_id < 0) return;
  chrome.tabs
    .sendMessage(
      player.tab_id,
      {
        type: "media_command",
        localId: player.local_id,
        action,
        value
      },
      { frameId: player.frame_id || 0 }
    )
    .catch(() => {
      // Tab or frame vanished without sending remove.
      if (players.delete(player.id)) {
        postToHost({ type: "player_remove", id: player.id });
      }
    });
}

function extractYtInitialData(html) {
  const pattern = /(?:(?:var|let|const)\s+ytInitialData|window\[['"]ytInitialData['"]\]|ytInitialData)\s*=\s*/g;
  let match;
  while ((match = pattern.exec(html)) !== null) {
    const afterEq = match.index + match[0].length;
    const start = html.indexOf("{", afterEq);
    if (start === -1 || html.slice(afterEq, start).trim() !== "") continue;
    let depth = 0;
    let inString = false;
    let escape = false;
    for (let i = start; i < html.length; i++) {
      const ch = html[i];
      if (inString) {
        if (escape) {
          escape = false;
        } else if (ch === "\\") {
          escape = true;
        } else if (ch === "\"") {
          inString = false;
        }
        continue;
      }
      if (ch === "\"") {
        inString = true;
      } else if (ch === "{") {
        depth++;
      } else if (ch === "}") {
        depth--;
        if (depth === 0) {
          try {
            return JSON.parse(html.slice(start, i + 1));
          } catch (_) {
            break;
          }
        }
      }
    }
  }
  return null;
}

const YT_SUBS_CACHE_KEY = "yt_subscriptions_cache_v2";
const YT_TRACKER_STORAGE_KEY = WatchersYouTubeTracker.STORAGE_KEY;
const YT_TRACKER_LEGACY_STORAGE_KEY = WatchersYouTubeTracker.LEGACY_STORAGE_KEY;
const YT_UNREAD_STORAGE_KEY = "yt_subs_unread_v4";
const YT_SUBS_REFRESH_ALARM = "watchers_youtube_subscriptions_refresh";
const YT_SUBS_REFRESH_MINUTES = 10;
const YT_BADGE_COLOR = "#CC0000";
const YT_RELATIVE_AGE_TOLERANCE_MS = 60_000;
const YT_NEW_VIDEO_MAX_AGE_MS = 20 * 60_000;
let youtubeSubscriptionsFetchPromise = null;
let youtubeBadgeUpdateChain = Promise.resolve();
let youtubeTrackerOperationChain = Promise.resolve();

function isYouTubeVideoId(value) {
  return typeof value === "string" && /^[a-zA-Z0-9_-]{11}$/.test(value);
}

function normalizeYouTubeUnreadState(raw) {
  if (Array.isArray(raw)) raw = { video_ids: raw };
  if (!raw || typeof raw !== "object") return { schema_version: 1, video_ids: [] };
  const videoIds = [];
  const seen = new Set();
  for (const id of Array.isArray(raw.video_ids) ? raw.video_ids : []) {
    if (!isYouTubeVideoId(id) || seen.has(id)) continue;
    seen.add(id);
    videoIds.push(id);
  }
  return { ...raw, schema_version: 1, video_ids: videoIds };
}

function countUnacknowledgedYouTubeVideos(unreadState, trackerState) {
  const tracker = WatchersYouTubeTracker.normalize(trackerState);
  const seen = new Set();
  let count = 0;
  for (const id of Array.isArray(unreadState?.video_ids) ? unreadState.video_ids : []) {
    if (!isYouTubeVideoId(id) || seen.has(id)) continue;
    seen.add(id);
    if (!WatchersYouTubeTracker.isAcknowledged(tracker, id)) count += 1;
  }
  return count;
}

async function loadYouTubeTracker() {
  const stored = await chrome.storage.local.get([
    YT_TRACKER_STORAGE_KEY,
    YT_TRACKER_LEGACY_STORAGE_KEY
  ]);
  const current = stored?.[YT_TRACKER_STORAGE_KEY];
  const legacy = stored?.[YT_TRACKER_LEGACY_STORAGE_KEY];
  const normalized = legacy
    ? WatchersYouTubeTracker.merge(current || WatchersYouTubeTracker.empty(), legacy)
    : WatchersYouTubeTracker.normalize(current);
  if ((Boolean(legacy) || (current && JSON.stringify(current) !== JSON.stringify(normalized))) &&
      WatchersYouTubeTracker.canWrite(current) &&
      WatchersYouTubeTracker.canWrite(legacy) &&
      WatchersYouTubeTracker.canWrite(normalized)) {
    await chrome.storage.local.set({ [YT_TRACKER_STORAGE_KEY]: normalized });
    if (legacy) await chrome.storage.local.remove(YT_TRACKER_LEGACY_STORAGE_KEY);
  }
  return normalized;
}

async function saveYouTubeTracker(raw) {
  if (!WatchersYouTubeTracker.canWrite(raw)) {
    throw new Error("Tracker data has an unsupported or corrupt revision; refusing to overwrite it.");
  }
  const normalized = WatchersYouTubeTracker.normalize(raw);
  await chrome.storage.local.set({ [YT_TRACKER_STORAGE_KEY]: normalized });
  await chrome.storage.local.remove(YT_TRACKER_LEGACY_STORAGE_KEY);
  return normalized;
}

function applyYouTubeTrackerOperation(message) {
  const operation = youtubeTrackerOperationChain.then(async () => {
    const current = await loadYouTubeTracker();
    if (!message || typeof message.operation !== "string") {
      throw new Error("Invalid tracker operation.");
    }
    if (message.operation === "get") return current;
    if (!WatchersYouTubeTracker.canWrite(current)) {
      throw new Error("Tracker data has an unsupported or corrupt revision; refusing to overwrite it.");
    }
    if (message.operation === "merge") {
      if (!message.state || typeof message.state !== "object" || Array.isArray(message.state)) {
        throw new Error("Invalid tracker state.");
      }
      if (!WatchersYouTubeTracker.canWrite(message.state)) {
        throw new Error("Imported tracker data has an unsupported or corrupt revision.");
      }
      const merged = WatchersYouTubeTracker.merge(current, message.state);
      return saveYouTubeTracker(merged);
    }
    if (message.operation === "ack" || message.operation === "seen") {
      const next = WatchersYouTubeTracker.mark(current, message.videoId, message.operation);
      return next ? saveYouTubeTracker(next) : current;
    }
    if (message.operation === "reset") {
      const next = WatchersYouTubeTracker.reset(current, message.videoId);
      return next ? saveYouTubeTracker(next) : current;
    }
    throw new Error("Unsupported tracker operation.");
  });
  youtubeTrackerOperationChain = operation.catch(() => {});
  return operation;
}

function loadYouTubeTrackerForBadge() {
  const load = youtubeTrackerOperationChain.then(() => loadYouTubeTracker());
  youtubeTrackerOperationChain = load.catch(() => {});
  return load;
}

async function updateYouTubeBadge() {
  if (!chrome.action?.setBadgeText) return;
  try {
    const stored = await chrome.storage.local.get([YT_SUBS_CACHE_KEY, YT_UNREAD_STORAGE_KEY]);
    const unreadState = normalizeYouTubeUnreadState(stored?.[YT_UNREAD_STORAGE_KEY]);
    const cachedVideos = Array.isArray(stored?.[YT_SUBS_CACHE_KEY]?.videos)
      ? stored[YT_SUBS_CACHE_KEY].videos
      : [];
    const cachedIds = new Set(cachedVideos.map((video) => video?.videoId).filter(isYouTubeVideoId));
    const unreadIds = unreadState.video_ids.filter((id) => cachedIds.has(id));
    const trackerState = await loadYouTubeTrackerForBadge();
    const count = countUnacknowledgedYouTubeVideos({ ...unreadState, video_ids: unreadIds }, trackerState);
    await chrome.action.setBadgeText({ text: count > 0 ? String(count) : "" });
    if (count > 0 && chrome.action.setBadgeBackgroundColor) {
      await chrome.action.setBadgeBackgroundColor({ color: YT_BADGE_COLOR });
    }
  } catch (_err) {}
}

function queueYouTubeBadgeUpdate() {
  youtubeBadgeUpdateChain = youtubeBadgeUpdateChain
    .then(() => updateYouTubeBadge())
    .catch(() => {});
  return youtubeBadgeUpdateChain;
}

async function clearYouTubeBadgeForPopup() {
  const stored = await chrome.storage.local.get(YT_UNREAD_STORAGE_KEY);
  const unread = normalizeYouTubeUnreadState(stored?.[YT_UNREAD_STORAGE_KEY]);
  if (unread.video_ids.length > 0) {
    await chrome.storage.local.set({
      [YT_UNREAD_STORAGE_KEY]: {
        ...unread,
        schema_version: 1,
        video_ids: [],
        updated_at_ms: Date.now()
      }
    });
  }
  await queueYouTubeBadgeUpdate();
}

async function ensureYouTubeRefreshAlarm() {
  if (!chrome.alarms?.create) return;
  try {
    if (chrome.alarms.get) {
      const existing = await chrome.alarms.get(YT_SUBS_REFRESH_ALARM);
      if (existing) return;
    }
  } catch (_err) {}
  chrome.alarms.create(YT_SUBS_REFRESH_ALARM, { periodInMinutes: YT_SUBS_REFRESH_MINUTES });
}

let latestYouTubeRefreshId = 0;

function refreshYouTubeSubscriptions(force = false) {
  if (!force && youtubeSubscriptionsFetchPromise) return youtubeSubscriptionsFetchPromise;
  const refreshId = ++latestYouTubeRefreshId;
  const promise = fetchYouTubeSubscriptions(refreshId)
    .finally(() => {
      if (youtubeSubscriptionsFetchPromise === promise) {
        youtubeSubscriptionsFetchPromise = null;
      }
    });
  youtubeSubscriptionsFetchPromise = promise;
  return promise;
}

function logYouTubeRefreshFailure(err) {
  if (typeof console !== "undefined" && typeof console.warn === "function") {
    console.warn("Watchers: YouTube subscriptions refresh failed", err?.message || err);
  }
}

function refreshYouTubeSubscriptionsInBackground() {
  void refreshYouTubeSubscriptions().catch(logYouTubeRefreshFailure);
}

function normalizeYouTubeUrl(rawUrl) {
  if (typeof rawUrl !== "string" || !rawUrl) return "";
  if (rawUrl.startsWith("//")) return `https:${rawUrl}`;
  if (rawUrl.startsWith("/")) return `https://www.youtube.com${rawUrl}`;
  return /^https?:\/\//i.test(rawUrl) ? rawUrl : "";
}

function pickThumbnailUrl(sources, videoId) {
  if (Array.isArray(sources) && sources.length > 0) {
    const sized = sources.find((s) => typeof s?.url === "string" && Number(s.width) >= 300);
    const raw = sized?.url || sources[sources.length - 1]?.url || "";
    const normalized = normalizeYouTubeUrl(raw);
    if (normalized) return normalized;
  }
  return `https://i.ytimg.com/vi/${videoId}/mqdefault.jpg`;
}

function ytTextFromField(field) {
  if (!field) return "";
  if (typeof field === "string") return field.trim();
  if (typeof field.content === "string" && field.content.trim()) return field.content.trim();
  if (typeof field.simpleText === "string" && field.simpleText.trim()) return field.simpleText.trim();
  if (Array.isArray(field.runs)) {
    const joined = field.runs.map((r) => (typeof r?.text === "string" ? r.text : "")).join("").trim();
    if (joined) return joined;
  }
  if (typeof field.accessibility?.accessibilityData?.label === "string") {
    return field.accessibility.accessibilityData.label.trim();
  }
  return "";
}

function extractLockupVideo(lvm) {
  if (!lvm || typeof lvm !== "object") return null;
  const contentType = String(lvm.contentType || "").toUpperCase();
  if (contentType && !contentType.includes("VIDEO")) return null;
  const tapCmd = lvm.rendererContext?.commandContext?.onTap?.innertubeCommand;
  if (tapCmd?.reelWatchEndpoint && !tapCmd?.watchEndpoint) return null;

  const md = lvm.metadata?.lockupMetadataViewModel || {};
  const thumbModel = lvm.contentImage?.thumbnailViewModel;
  const videoId =
    lvm.contentId ||
    thumbModel?.videoThumbnailCommand?.watchEndpoint?.videoId ||
    thumbModel?.rendererContext?.commandContext?.onTap?.innertubeCommand?.watchEndpoint?.videoId ||
    md.title?.command?.watchEndpoint?.videoId ||
    md.title?.commandRuns?.[0]?.onTap?.innertubeCommand?.watchEndpoint?.videoId ||
    tapCmd?.watchEndpoint?.videoId ||
    "";
  if (!isYouTubeVideoId(videoId)) return null;

  const title =
    ytTextFromField(md.title) ||
    (typeof lvm.rendererContext?.accessibilityContext?.label === "string"
      ? lvm.rendererContext.accessibilityContext.label.trim()
      : "");
  if (!title) return null;

  const avatar = md.image?.decoratedAvatarViewModel;
  const avatarCmd = avatar?.rendererContext?.commandContext?.onTap?.innertubeCommand;
  let author = "";
  let authorUrl = normalizeYouTubeUrl(
    avatarCmd?.commandMetadata?.webCommandMetadata?.url ||
    avatarCmd?.browseEndpoint?.canonicalBaseUrl ||
    (avatarCmd?.browseEndpoint?.browseId ? `/channel/${avatarCmd.browseEndpoint.browseId}` : "")
  );

  let time = "";
  const rows = md.metadata?.contentMetadataViewModel?.metadataRows;
  const timePattern = /\b(?:ago|just now|streamed|premiered|live|hace|vor|il y a|atrás)\b|(?:^|\s)há(?:\s|$)|\d+\s*(?:s|sec|secs|m|min|mins|h|hr|hrs|d|w|wk|wks|mo|mos|y|yr|yrs)\s+ago/i;
  const viewsPattern = /\b(?:views?|visualizaciones|visualizações|vues|aufrufe|watching|espectadores)\b|^[\d.,\s]+[KMB]?\s*$/i;

  if (Array.isArray(rows)) {
    for (let r = 0; r < rows.length; r++) {
      const parts = rows[r]?.metadataParts;
      if (!Array.isArray(parts)) continue;
      for (const part of parts) {
        const text = (typeof part?.text?.content === "string" && part.text.content.trim()) || "";
        const a11y = typeof part?.accessibilityLabel === "string" ? part.accessibilityLabel.trim() : "";
        const cmd = part?.text?.commandRuns?.find((cr) => {
          const itc = cr?.onTap?.innertubeCommand;
          const u = itc?.commandMetadata?.webCommandMetadata?.url || itc?.browseEndpoint?.canonicalBaseUrl || "";
          return Boolean(itc?.browseEndpoint || /^\/(?:@|channel\/|c\/|user\/)/.test(u));
        })?.onTap?.innertubeCommand;
        if (cmd) {
          const url = normalizeYouTubeUrl(
            cmd.commandMetadata?.webCommandMetadata?.url ||
            cmd.browseEndpoint?.canonicalBaseUrl ||
            (cmd.browseEndpoint?.browseId ? `/channel/${cmd.browseEndpoint.browseId}` : "")
          );
          if (url && !authorUrl) authorUrl = url;
          if (text && !author) author = text;
          continue;
        }
        if (!time && (timePattern.test(text) || timePattern.test(a11y))) {
          time = text || a11y;
          continue;
        }
        if (!author && r === 0 && text && !viewsPattern.test(text)) {
          author = text;
        }
      }
    }
  }

  if (!author && typeof avatar?.a11yLabel === "string") {
    const cleaned = avatar.a11yLabel
      .replace(/^(?:Go to channel|Ir al canal|Accéder à la chaîne|Zum Kanal|Chuyển đến kênh)\s+/i, "")
      .trim();
    if (cleaned) author = cleaned;
  }

  const thumbnailUrl = pickThumbnailUrl(
    thumbModel?.image?.sources || thumbModel?.thumbnail?.sources,
    videoId
  );

  let duration = "";
  const overlays = thumbModel?.overlays;
  if (Array.isArray(overlays)) {
    for (const ov of overlays) {
      const badges = ov?.thumbnailBottomOverlayViewModel?.badges;
      if (!Array.isArray(badges)) continue;
      for (const badge of badges) {
        const badgeText = badge?.thumbnailBadgeViewModel?.text;
        if (typeof badgeText === "string" && badgeText.trim()) {
          duration = badgeText.trim();
          break;
        }
      }
      if (duration) break;
    }
  }

  return {
    videoId,
    title,
    author,
    authorUrl,
    thumbnailUrl,
    time,
    duration,
    videoUrl: `https://www.youtube.com/watch?v=${videoId}`
  };
}

function extractLegacyVideo(vr) {
  if (!vr || typeof vr !== "object") return null;
  const videoId = vr.videoId || vr.navigationEndpoint?.watchEndpoint?.videoId || "";
  if (!isYouTubeVideoId(videoId)) return null;
  const title = ytTextFromField(vr.title) || ytTextFromField(vr.headline);
  if (!title) return null;
  const authorRun =
    vr.shortBylineText?.runs?.[0] ||
    vr.ownerText?.runs?.[0] ||
    vr.longBylineText?.runs?.[0] ||
    null;
  const author =
    authorRun?.text?.trim() ||
    ytTextFromField(vr.shortBylineText) ||
    ytTextFromField(vr.ownerText) ||
    ytTextFromField(vr.longBylineText) ||
    "";
  const authorNav = authorRun?.navigationEndpoint;
  const authorUrl = normalizeYouTubeUrl(
    authorNav?.commandMetadata?.webCommandMetadata?.url ||
    authorNav?.browseEndpoint?.canonicalBaseUrl ||
    (authorNav?.browseEndpoint?.browseId ? `/channel/${authorNav.browseEndpoint.browseId}` : "")
  );
  const thumbnailUrl = pickThumbnailUrl(vr.thumbnail?.thumbnails, videoId);
  const time = ytTextFromField(vr.publishedTimeText);
  const timeOverlay = Array.isArray(vr.thumbnailOverlays)
    ? vr.thumbnailOverlays.find((o) => o?.thumbnailOverlayTimeStatusRenderer)?.thumbnailOverlayTimeStatusRenderer
    : null;
  const duration = ytTextFromField(vr.lengthText) || ytTextFromField(timeOverlay?.text);

  return {
    videoId,
    title,
    author,
    authorUrl,
    thumbnailUrl,
    time,
    duration,
    videoUrl: `https://www.youtube.com/watch?v=${videoId}`
  };
}

const YT_RELATIVE_UNITS_MS = {
  s: 1_000,
  sec: 1_000,
  secs: 1_000,
  second: 1_000,
  seconds: 1_000,
  seg: 1_000,
  segs: 1_000,
  segundo: 1_000,
  segundos: 1_000,
  sek: 1_000,
  sekunde: 1_000,
  sekunden: 1_000,
  seconde: 1_000,
  secondes: 1_000,
  m: 60_000,
  min: 60_000,
  mins: 60_000,
  minute: 60_000,
  minutes: 60_000,
  minuto: 60_000,
  minutos: 60_000,
  minuten: 60_000,
  h: 3_600_000,
  hr: 3_600_000,
  hrs: 3_600_000,
  hour: 3_600_000,
  hours: 3_600_000,
  hora: 3_600_000,
  horas: 3_600_000,
  std: 3_600_000,
  stunde: 3_600_000,
  stunden: 3_600_000,
  heure: 3_600_000,
  heures: 3_600_000,
  d: 86_400_000,
  day: 86_400_000,
  days: 86_400_000,
  "día": 86_400_000,
  "días": 86_400_000,
  dia: 86_400_000,
  dias: 86_400_000,
  tag: 86_400_000,
  tage: 86_400_000,
  tagen: 86_400_000,
  j: 86_400_000,
  jour: 86_400_000,
  jours: 86_400_000,
  w: 7 * 86_400_000,
  wk: 7 * 86_400_000,
  wks: 7 * 86_400_000,
  week: 7 * 86_400_000,
  weeks: 7 * 86_400_000,
  sem: 7 * 86_400_000,
  semana: 7 * 86_400_000,
  semanas: 7 * 86_400_000,
  woche: 7 * 86_400_000,
  wochen: 7 * 86_400_000,
  semaine: 7 * 86_400_000,
  semaines: 7 * 86_400_000,
  mo: 30 * 86_400_000,
  mos: 30 * 86_400_000,
  month: 30 * 86_400_000,
  months: 30 * 86_400_000,
  mes: 30 * 86_400_000,
  meses: 30 * 86_400_000,
  "mês": 30 * 86_400_000,
  monat: 30 * 86_400_000,
  monate: 30 * 86_400_000,
  monaten: 30 * 86_400_000,
  mois: 30 * 86_400_000,
  y: 365 * 86_400_000,
  yr: 365 * 86_400_000,
  yrs: 365 * 86_400_000,
  year: 365 * 86_400_000,
  years: 365 * 86_400_000,
  "año": 365 * 86_400_000,
  "años": 365 * 86_400_000,
  ano: 365 * 86_400_000,
  anos: 365 * 86_400_000,
  jahr: 365 * 86_400_000,
  jahre: 365 * 86_400_000,
  jahren: 365 * 86_400_000,
  an: 365 * 86_400_000,
  ans: 365 * 86_400_000
};

function parseYouTubeRelativeAgeMs(raw) {
  if (typeof raw !== "string") return Number.POSITIVE_INFINITY;
  const text = raw.trim().toLowerCase();
  if (!text) return Number.POSITIVE_INFINITY;
  for (const match of text.matchAll(/(\d+)\s*([a-z\u00c0-\u017f]+)/gi)) {
    const amount = Number(match[1]);
    const unitMs = YT_RELATIVE_UNITS_MS[match[2].toLowerCase()];
    if (Number.isFinite(amount) && unitMs) return amount * unitMs;
  }
  if (/\b(?:just now|moments ago|ahora(?:\s+mismo)?|gerade eben|à l'instant|agora(?:\s+mesmo)?|watching)\b/i.test(text) ||
      /^(?:live(?:\s+now)?|en\s+directo)$/i.test(text)) {
    return 0;
  }
  return Number.POSITIVE_INFINITY;
}

function sortYouTubeVideosByAge(videos) {
  return videos
    .map((video, index) => ({
      video,
      index,
      ageMs: parseYouTubeRelativeAgeMs(video?.time)
    }))
    .sort((a, b) => {
      if (a.ageMs === b.ageMs) return a.index - b.index;
      return a.ageMs < b.ageMs ? -1 : 1;
    })
    .map(({ video }) => video);
}

function isYouTubeVideoNewSince(video, previousCheckMs, nowMs) {
  if (!Number.isFinite(previousCheckMs) || previousCheckMs <= 0 ||
      previousCheckMs > nowMs || !Number.isFinite(nowMs)) return false;
  const label = typeof video?.time === "string" ? video.time.trim() : "";
  if (!label || /\b(?:live|watching)\b/i.test(label)) return false;

  const ageMs = parseYouTubeRelativeAgeMs(label);
  if (!Number.isFinite(ageMs)) return false;

  const unitMatch = label.match(/(\d+)\s*([a-z\u00c0-\u017f]+)/i);
  const unitMs = unitMatch
    ? YT_RELATIVE_UNITS_MS[unitMatch[2].toLowerCase()] || 0
    : 0;
  const oldestPossibleAgeMs = ageMs + unitMs;
  const elapsedMs = nowMs - previousCheckMs;
  return oldestPossibleAgeMs <= Math.min(
    elapsedMs + YT_RELATIVE_AGE_TOLERANCE_MS,
    YT_NEW_VIDEO_MAX_AGE_MS
  );
}

function extractSelectedTabContent(data) {
  const tabs = data?.contents?.twoColumnBrowseResultsRenderer?.tabs;
  if (!Array.isArray(tabs) || tabs.length === 0) return data;
  const selected = tabs.find((tab) => tab?.tabRenderer?.selected === true);
  if (selected?.tabRenderer?.content) return selected.tabRenderer.content;
  const firstWithContent = tabs.find((tab) => tab?.tabRenderer?.content);
  return firstWithContent?.tabRenderer?.content ?? data;
}

function parseYouTubeSubscriptionHtml(html) {
  const data = extractYtInitialData(html);
  if (!data) return [];

  const root = extractSelectedTabContent(data);
  const videos = [];
  const seen = new Set();
  const skippedKeys = new Set([
    "header",
    "topbar",
    "guide",
    "trackingParams",
    "frameworkUpdates",
    "reelShelfRenderer",
    "shortsLockupViewModel",
    "horizontalListRenderer",
    "horizontalMovieListRenderer",
    "adSlotRenderer"
  ]);
  const skippedShelfTitleRe = /(?:most relevant|m[aá]s relevante|shorts|featured|recommended|breaking news)/i;
  const handledKeys = new Set([
    "lockupViewModel",
    "videoRenderer",
    "gridVideoRenderer",
    "videoCardRenderer",
    "compactVideoRenderer"
  ]);

  function pushVideo(video) {
    if (!video || seen.has(video.videoId)) return;
    seen.add(video.videoId);
    videos.push(video);
  }

  function scan(node) {
    if (!node || typeof node !== "object") return;

    if (Array.isArray(node)) {
      for (const item of node) scan(item);
      return;
    }

    if (node.lockupViewModel) {
      pushVideo(extractLockupVideo(node.lockupViewModel));
    }
    const vr = node.videoRenderer || node.gridVideoRenderer || node.videoCardRenderer || node.compactVideoRenderer;
    if (vr) {
      pushVideo(extractLegacyVideo(vr));
    }

    for (const k of Object.keys(node)) {
      if (skippedKeys.has(k) || handledKeys.has(k)) continue;
      if (k === "richShelfRenderer") {
        const shelfTitle = ytTextFromField(node[k]?.title);
        if (shelfTitle && skippedShelfTitleRe.test(shelfTitle)) continue;
      }
      scan(node[k]);
    }
  }

  scan(root);
  return sortYouTubeVideosByAge(videos);
}

async function fetchYouTubeSubscriptions(refreshId = latestYouTubeRefreshId) {
  const response = await fetch("https://www.youtube.com/feed/subscriptions", {
    credentials: "include",
    cache: "no-store",
    headers: {
      "Accept": "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8",
      "Accept-Language": "en-US,en;q=0.9"
    }
  });
  if (!response.ok) {
    throw new Error(`YouTube returned HTTP ${response.status}.`);
  }
  if (response.url.includes("accounts.google.com") || response.url.includes("consent.youtube.com")) {
    throw new Error("Sign in to YouTube to view subscriptions.");
  }
  const html = await response.text();
  const videos = parseYouTubeSubscriptionHtml(html);
  if (!videos.length) {
    if (html.includes("accounts.google.com/ServiceLogin") || html.includes("Sign in to YouTube")) {
      throw new Error("Sign in to YouTube to view subscriptions.");
    }
    throw new Error("Could not parse subscription videos from YouTube.");
  }
  if (refreshId !== latestYouTubeRefreshId) {
    return videos;
  }
  const stored = await chrome.storage.local.get([YT_SUBS_CACHE_KEY, YT_UNREAD_STORAGE_KEY]);
  if (refreshId !== latestYouTubeRefreshId) {
    return videos;
  }
  const previousCache = stored?.[YT_SUBS_CACHE_KEY];
  const previousVideos = Array.isArray(previousCache?.videos) ? previousCache.videos : null;
  const previousCheckMs = typeof previousCache?.updated_at_ms === "number"
    ? previousCache.updated_at_ms
    : 0;
  const previousIds = new Set(
    (previousVideos || []).map((video) => video?.videoId).filter(isYouTubeVideoId)
  );
  const currentIds = [];
  const currentIdSet = new Set();
  const currentVideosById = new Map();
  for (const video of videos) {
    if (!isYouTubeVideoId(video?.videoId) || currentIdSet.has(video.videoId)) continue;
    currentIdSet.add(video.videoId);
    currentIds.push(video.videoId);
    currentVideosById.set(video.videoId, video);
  }
  const unread = normalizeYouTubeUnreadState(stored?.[YT_UNREAD_STORAGE_KEY]);
  const unreadIds = new Set(unread.video_ids.filter((id) => currentIdSet.has(id)));
  if (previousVideos && previousVideos.length > 0) {
    const now = Date.now();
    for (const id of currentIds) {
      if (!previousIds.has(id)) {
        if (isYouTubeVideoNewSince(currentVideosById.get(id), previousCheckMs, now)) {
          unreadIds.add(id);
        }
      }
    }
  }
  const now = Date.now();
  await chrome.storage.local.set({
    [YT_SUBS_CACHE_KEY]: {
      ...(previousCache && typeof previousCache === "object" && !Array.isArray(previousCache)
        ? previousCache
        : {}),
      schema_version: 1,
      videos,
      updated_at_ms: now
    },
    [YT_UNREAD_STORAGE_KEY]: {
      ...unread,
      schema_version: 1,
      video_ids: [...unreadIds],
      updated_at_ms: now
    }
  });
  await queueYouTubeBadgeUpdate();
  return videos;
}

function activatePlayerTab(player) {
  const activateTab = () => {
    chrome.tabs.update(player.tab_id, { active: true });
  };

  if (player.window_id > 0) {
    chrome.windows.update(player.window_id, { focused: true }, activateTab);
  } else {
    activateTab();
  }
}

function sendPlayerAction(player, action, value) {
  sendCommandToPlayer(player, action, value);
}

function handleNativeCommand(msg) {
  if (msg?.type === "bookmarks_apply") {
    queueBookmarkBatch(msg);
    return;
  }

  if (msg?.type === "bridge_session") {
    bookmarkBridgeAccepted = msg.accepted === true;
    bookmarkBridgeSessionId = bookmarkBridgeAccepted && Number.isSafeInteger(msg.session_id)
      ? msg.session_id
      : 0;
    if (!bookmarkBridgeAccepted) {
      console.warn("Watchers: bookmark profile bridge rejected", msg.error || "");
    }
    return;
  }

  if (msg?.type === "site_volume_response") {
    const requestId = msg.request_id;
    if (typeof requestId !== "string") return;
    const resolve = pendingSiteVolumeRequests.get(requestId);
    if (!resolve) return;
    pendingSiteVolumeRequests.delete(requestId);
    const validVolume = msg.volume === null ||
      (Number.isInteger(msg.volume) && msg.volume >= 0 && msg.volume <= 100);
    resolve({
      ok: !msg.error && validVolume,
      volume: validVolume ? msg.volume : null,
      error: msg.error || (validVolume ? undefined : "The native host returned an invalid volume.")
    });
    return;
  }

  if (msg?.type === "keyjump_config_response") {
    const requestId = msg.request_id;
    if (typeof requestId !== "string") return;
    const pending = pendingKeyjumpRequests.get(requestId);
    if (!pending) return;
    pendingKeyjumpRequests.delete(requestId);
    clearTimeout(pending.timeout);
    if (msg.ok && msg.options && typeof msg.options === "object" && !Array.isArray(msg.options)) {
      void cacheKeyjumpSettings(msg.options).catch(() => {});
      pending.resolve({ ok: true, options: msg.options });
    } else {
      pending.resolve({
        ok: false,
        error: msg.error || "The native host returned invalid Key Jump settings."
      });
    }
    return;
  }

  if (msg?.type === "music_response") {
    const requestId = msg.request_id;
    const tabId = Number(msg.tab_id);
    const frameId = Number(msg.frame_id);
    if (
      typeof requestId !== "string" || requestId.length > 128 ||
      !Number.isInteger(tabId) || tabId < 0 || !Number.isInteger(frameId) || frameId < 0 ||
      !msg.response || typeof msg.response !== "object"
    ) return;
    chrome.tabs.sendMessage(tabId, {
      type: "music_response",
      request_id: requestId,
      response: msg.response
    }, { frameId }).catch(() => {});
    return;
  }
  if (!msg || msg.type !== "command") return;
  const { id, action, value } = msg;

  if (action === "start_stream" || action === "menu_opened") {
    setStreaming(true);
    return;
  }

  if (action === "stop_stream" || action === "menu_closed") {
    setStreaming(false);
    return;
  }

  if (action === "pause_all") {
    for (const p of players.values()) {
      if (p.playing) {
        sendCommandToPlayer(p, "pause");
      }
    }
    return;
  }

  const target = players.get(id);
  if (!target) return;

  if (action === "switch_tab") {
    activatePlayerTab(target);
    return;
  }

  if (action === "close_tab") {
    chrome.tabs.remove(target.tab_id);
    return;
  }

  if (action === "solo") {
    for (const p of players.values()) {
      if (p.id !== target.id && p.playing) {
        sendCommandToPlayer(p, "pause");
      }
    }
    sendPlayerAction(target, "play");
    return;
  }

  sendPlayerAction(target, action, value);
}

chrome.runtime.onMessage.addListener((msg, sender, sendResponse) => {
  if (msg?.type === "keyjump_config_get" || msg?.type === "keyjump_config_set") {
    handleKeyjumpConfigMessage(msg, sender).then(sendResponse, (err) => {
      sendResponse({ ok: false, error: err?.message || "Could not load Key Jump settings." });
    });
    return true;
  }

  if (msg?.openUrlInNewTab) {
    if (sender?.id !== chrome.runtime.id || !Number.isInteger(sender?.tab?.id)) return;
    let url;
    try { url = new URL(msg.openUrlInNewTab); } catch (_err) { return; }
    if (!["http:", "https:", "ftp:"].includes(url.protocol)) return;
    void chrome.tabs.create({
      url: url.href,
      index: Number.isInteger(sender.tab.index) ? sender.tab.index + 1 : undefined,
      active: msg.activate !== false
    }).catch(() => {});
    return;
  }

  if (msg?.type === "spotify_download") {
    handleSpotifyDownload(msg, sender).then(sendResponse, (err) => {
      sendResponse({ ok: false, error: err?.message || "Could not start the Spotify download." });
    });
    return true;
  }

  if (msg?.type === "spotify_close_tab" && isDownloaderPageSender(sender) && Number.isInteger(sender.tab?.id)) {
    const tabId = sender.tab.id;
    setTimeout(() => chrome.tabs.remove(tabId).catch(() => {}), 4000);
    return;
  }

  if (msg?.type === "youtube_popup_opened") {
    if (!isPopupSender(sender)) {
      sendResponse({ ok: false, error: "YouTube badge clearing is only available in the Watchers popup." });
      return;
    }
    clearYouTubeBadgeForPopup().then(
      () => sendResponse({ ok: true }),
      (err) => sendResponse({ ok: false, error: err?.message || "Could not clear the YouTube badge." })
    );
    return true;
  }

  if (msg?.type === "youtube_badge_refresh") {
    if (!isPopupSender(sender)) {
      sendResponse({ ok: false, error: "YouTube badge updates are only available in the Watchers popup." });
      return;
    }
    queueYouTubeBadgeUpdate().then(
      () => sendResponse({ ok: true }),
      (err) => sendResponse({ ok: false, error: err?.message || "Could not update the YouTube badge." })
    );
    return true;
  }

  if (msg?.type === "youtube_tracker_operation") {
    if (!isYouTubeContentSender(sender) && !isPopupSender(sender)) {
      sendResponse({ ok: false, error: "Tracker updates are only available from the Watchers popup or a YouTube tab." });
      return;
    }
    applyYouTubeTrackerOperation(msg).then(
      (state) => sendResponse({ ok: true, state }),
      (err) => sendResponse({ ok: false, error: err?.message || "Could not update YouTube tracker state." })
    );
    return true;
  }

  if (msg?.type === "youtube_subscriptions_get") {
    if (!isPopupSender(sender)) {
      sendResponse({ ok: false, error: "Subscriptions are only available in the Watchers popup." });
      return;
    }
    refreshYouTubeSubscriptions(Boolean(msg.force)).then(
      (videos) => sendResponse({ ok: true, videos }),
      (err) => sendResponse({ ok: false, error: err?.message || "Could not load YouTube subscriptions." })
    );
    return true;
  }

  if (["site_volume_get", "site_volume_set", "site_volume_apply"].includes(msg?.type)) {
    handlePopupVolumeMessage(msg, sender).then(sendResponse, (err) => {
      sendResponse({ ok: false, error: err?.message || "Could not update site volume." });
    });
    return true;
  }

  if (msg?.type === "music_request") {
    const requestId = msg.request_id;
    const action = msg.action;
    const payload = msg.payload;
    const tabId = sender?.tab?.id;
    const frameId = sender?.frameId ?? -1;
    let senderOrigin = "";
    try { senderOrigin = new URL(sender?.tab?.url || "").origin; } catch {}

    if (
      !Number.isInteger(tabId) || tabId < 0 || frameId !== 0 ||
      !MUSIC_ORIGINS.has(senderOrigin) ||
      typeof requestId !== "string" || requestId.length < 1 || requestId.length > 128 ||
      typeof action !== "string" || !payload || typeof payload !== "object" || Array.isArray(payload)
    ) return;

    const limit = MUSIC_ACTION_LIMITS[action];
    if (limit !== undefined && (!Array.isArray(payload.records) || payload.records.length < 1 || payload.records.length > limit)) return;
    if (limit === undefined && !["status", "tags", "flush_soon", "sync_now"].includes(action)) return;
    let size;
    try { size = new TextEncoder().encode(JSON.stringify(payload)).length; } catch { return; }
    if (size > 1_048_576) return;

    postToHost({
      type: "music_request",
      request_id: requestId,
      tab_id: tabId,
      frame_id: frameId,
      action,
      payload
    });
    return;
  }

  if (!msg || !sender || !sender.tab) return;
  const tabId = sender.tab.id;
  const frameId = sender.frameId ?? 0;
  const windowId = sender.tab.windowId ?? -1;

  if (msg.type === "player_upsert" && msg.player) {
    const p = msg.player;
    const id = `tab_${tabId}_frame_${frameId}_${p.localId}`;
    const prev = players.get(id);
    const entry = {
      id,
      local_id: p.localId,
      tab_id: tabId,
      frame_id: frameId,
      window_id: windowId,
      site: p.site || "",
      title: p.title || sender.tab.title || "",
      artist: p.artist || "",
      url: p.url || sender.tab.url || "",
      playing: Boolean(p.playing),
      paused: Boolean(p.paused),
      muted: Boolean(p.muted),
      live: Boolean(p.live),
      can_seek: Boolean(p.can_seek),
      position: Number(p.position) || 0,
      duration: Number(p.duration) || 0,
      last_played_at_ms: Number(p.last_played_at_ms) || 0,
      volume: typeof p.volume === "number" ? p.volume : 1,
      playback_rate: typeof p.playback_rate === "number" ? p.playback_rate : 1,
      width: Number(p.width) || 0,
      height: Number(p.height) || 0,
      frame_data_url: p.frame_data_url || (prev && prev.url === p.url ? prev.frame_data_url : null),
      artwork_url: p.artwork_url || null,
      updated_at_ms: p.updated_at_ms || Date.now()
    };
    players.set(id, entry);
    postToHost({ type: "player_upsert", player: entry });
    if (isStreamingActive) {
      chrome.tabs
        .sendMessage(
          tabId,
          {
            type: "media_command",
            localId: p.localId,
            action: "start_stream"
          },
          { frameId }
        )
        .catch(() => {});
    }
  } else if (msg.type === "player_remove" && msg.localId) {
    const id = `tab_${tabId}_frame_${frameId}_${msg.localId}`;
    if (players.delete(id)) {
      postToHost({ type: "player_remove", id });
    }
  } else if (msg.type === "frame_clear") {
    const prefix = `tab_${tabId}_frame_${frameId}_`;
    for (const id of Array.from(players.keys())) {
      if (id.startsWith(prefix)) {
        players.delete(id);
        postToHost({ type: "player_remove", id });
      }
    }
  }
});

chrome.tabs.onRemoved.addListener((tabId) => {
  const prefix = `tab_${tabId}_`;
  for (const id of Array.from(players.keys())) {
    if (id.startsWith(prefix)) {
      players.delete(id);
      postToHost({ type: "player_remove", id });
    }
  }
});

if (chrome.bookmarks) {
  for (const event of [
    chrome.bookmarks.onCreated,
    chrome.bookmarks.onRemoved,
    chrome.bookmarks.onChanged,
    chrome.bookmarks.onMoved,
    chrome.bookmarks.onChildrenReordered,
    chrome.bookmarks.onImportEnded
  ]) {
    event?.addListener(() => scheduleBookmarksSnapshot());
  }
}

chrome.tabs.onUpdated.addListener((tabId, changeInfo, tab) => {
  if (changeInfo.url) {
    void applySavedSiteVolume({ ...tab, url: changeInfo.url });
  }
  if (changeInfo.title || changeInfo.url) {
    const prefix = `tab_${tabId}_frame_0_`;
    for (const [id, entry] of players.entries()) {
      if (id.startsWith(prefix)) {
        let dirty = false;
        if (changeInfo.title && !entry.title) {
          entry.title = changeInfo.title;
          dirty = true;
        }
        if (changeInfo.url && entry.url !== changeInfo.url) {
          entry.url = changeInfo.url;
          dirty = true;
        }
        if (dirty) {
          postToHost({ type: "player_upsert", player: entry });
        }
      }
    }
  }
  if (changeInfo.discarded === true) {
    const prefix = `tab_${tabId}_`;
    for (const id of Array.from(players.keys())) {
      if (id.startsWith(prefix)) {
        players.delete(id);
        postToHost({ type: "player_remove", id });
      }
    }
  }
  if (changeInfo.status === "complete") {
    void applySavedSiteVolume(tab);
  }
});

// Keep the native port alive / reconnect after browser sleep.
if (chrome.alarms) {
  chrome.alarms.create("watchers_media_keepalive", { periodInMinutes: 0.5 });
  chrome.alarms.create("watchers_keyjump_config_refresh", { periodInMinutes: 5 });
  void ensureYouTubeRefreshAlarm();
  chrome.alarms.onAlarm.addListener((alarm) => {
    if (alarm.name === "watchers_media_keepalive" && !nativePort) {
      connectNative();
    }
    if (alarm.name === "watchers_keyjump_config_refresh") {
      void refreshKeyjumpSettings();
    }
    if (alarm.name === YT_SUBS_REFRESH_ALARM) {
      refreshYouTubeSubscriptionsInBackground();
    }
  });
}

chrome.storage.onChanged?.addListener((changes, areaName) => {
  if (areaName === "local" && (changes?.[YT_TRACKER_STORAGE_KEY] || changes?.[YT_UNREAD_STORAGE_KEY])) {
    void queueYouTubeBadgeUpdate();
  }
});

chrome.runtime.onStartup.addListener(() => {
  connectNative();
  void refreshKeyjumpSettings();
  void applySavedVolumeToOpenTabs();
  void ensureYouTubeRefreshAlarm();
  refreshYouTubeSubscriptionsInBackground();
});
chrome.runtime.onInstalled.addListener(() => {
  connectNative();
  void refreshKeyjumpSettings();
  void applySavedVolumeToOpenTabs();
  void ensureYouTubeRefreshAlarm();
  refreshYouTubeSubscriptionsInBackground();
});

connectNative();
void refreshKeyjumpSettings();
void queueYouTubeBadgeUpdate();
