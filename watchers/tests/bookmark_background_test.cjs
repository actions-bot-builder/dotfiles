const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

const backgroundPath = join(__dirname, "..", "chrome-media-extension", "background.js");
const trackerLibraryPath = join(__dirname, "..", "chrome-media-extension", "youtube_tracker_lib.js");

function eventHook() {
  const listeners = [];
  return {
    addListener(callback) { listeners.push(callback); },
    emit(...args) { for (const callback of listeners) callback(...args); }
  };
}

function copy(value) {
  return JSON.parse(JSON.stringify(value));
}

function bookmarkFixture() {
  return {
    "0": {
      id: "0",
      title: "",
      children: [
        {
          id: "1",
          parentId: "0",
          title: "Bookmarks bar",
          children: [
            {
              id: "10",
              parentId: "1",
              title: "Case sensitive",
              url: "https://example.com/VideoABC",
              dateAdded: 1700000000000,
              syncing: true
            }
          ]
        },
        {
          id: "2",
          parentId: "0",
          title: "Other bookmarks",
          folderType: "other",
          syncing: true,
          children: [
            {
              id: "11",
              parentId: "2",
              title: "Same URL",
              url: "https://example.com/VideoABC",
              dateAdded: 1700000001000
            }
          ]
        }
      ]
    }
  };
}

function tree(root) {
  return [copy(root["0"])];
}

async function loadBackground({ stored = {}, nodes = bookmarkFixture(),
                                generatedProfileId = "11111111-1111-4111-8111-111111111111" } = {}) {
  const nativeMessages = [];
  const nativeMessage = eventHook();
  const runtimeMessage = eventHook();
  const bookmarksChanged = eventHook();
  const removed = [];
  const created = [];
  const nextId = { value: 100 };
  const lookupFailures = { get: false, getTree: false };

  const collect = (node, out) => {
    out.push(node);
    for (const child of node.children || []) collect(child, out);
  };
  const allNodes = () => {
    const out = [];
    collect(nodes["0"], out);
    return out;
  };
  const findNode = (id) => allNodes().find((node) => node.id === id) || null;

  const port = {
    onMessage: nativeMessage,
    onDisconnect: eventHook(),
    postMessage(message) { nativeMessages.push(copy(message)); }
  };
  const chrome = {
    runtime: {
      id: "watchers-test-id",
      getURL: (path) => `chrome-extension://watchers-test-id/${path}`,
      connectNative: () => port,
      onMessage: runtimeMessage,
      onStartup: eventHook(),
      onInstalled: eventHook()
    },
    tabs: {
      create: async () => {},
      get: async () => null,
      query: async () => [],
      sendMessage: async () => {},
      remove: async () => {},
      update: async () => {},
      onRemoved: eventHook(),
      onUpdated: eventHook()
    },
    windows: { update: async () => {} },
    storage: {
      local: {
        get: async (key) => ({ [key]: stored[key] }),
        set: async (values) => Object.assign(stored, values)
      }
    },
    alarms: { create() {}, onAlarm: eventHook() },
    bookmarks: {
      onCreated: bookmarksChanged,
      onRemoved: bookmarksChanged,
      onChanged: bookmarksChanged,
      onMoved: bookmarksChanged,
      onChildrenReordered: bookmarksChanged,
      onImportEnded: bookmarksChanged,
      getTree: async () => {
        if (lookupFailures.getTree) throw new Error("Tree lookup failed");
        return tree(nodes);
      },
      get: async (id) => {
        if (lookupFailures.get) throw new Error("Bookmark lookup failed");
        const node = findNode(id);
        if (!node) throw new Error("Bookmark not found");
        return [copy(node)];
      },
      search: async ({ url }) => allNodes()
        .filter((node) => node.url === url)
        .map(copy),
      create: async ({ parentId, title, url }) => {
        const node = {
          id: String(nextId.value++),
          parentId,
          title,
          url,
          dateAdded: 1800000000000
        };
        const parent = findNode(parentId);
        parent.children = parent.children || [];
        parent.children.push(node);
        created.push(copy(node));
        return copy(node);
      },
      remove: async (id) => {
        const node = findNode(id);
        const parent = findNode(node.parentId);
        parent.children = parent.children.filter((child) => child.id !== id);
        delete nodes[id];
        removed.push(id);
      }
    }
  };

  const context = {
    importScripts() {},
    chrome,
    console,
    URL,
    Date,
    Map,
    Set,
    Promise,
    TextEncoder,
    crypto: { randomUUID: () => generatedProfileId },
    setTimeout,
    clearTimeout
  };
  runInNewContext(readFileSync(trackerLibraryPath, "utf8"), context, { filename: trackerLibraryPath });
  runInNewContext(readFileSync(backgroundPath, "utf8"), context, { filename: backgroundPath });

  const configRequest = nativeMessages.find((message) => message.type === "keyjump_config_get");
  nativeMessage.emit({
    type: "keyjump_config_response",
    request_id: configRequest.request_id,
    ok: true,
    options: {
      optionsVersion: 4,
      activationShortcut: { key: ",", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
      newTabActivationShortcut: { key: ".", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
      autoTrigger: false,
      activateNewTab: true,
      ignoreWhileInputFocused: false
    }
  });
  await new Promise(setImmediate);
  await new Promise(setImmediate);
  const snapshot = latestBookmarkSnapshot(nativeMessages) ||
    nativeMessages.find((message) => message.type === "bookmarks_snapshot_chunk");
  nativeMessage.emit({ type: "bridge_session", accepted: true, session_id: 1, profile_id: "" });
  await new Promise(setImmediate);
  return {
    nativeMessage,
    nativeMessages,
    profileId: snapshot?.profile_id,
    sessionId: 1,
    nodes,
    created,
    removed,
    stored,
    hasBookmark: (id) => Boolean(findNode(id)),
    updateBookmark: (id, values) => Object.assign(findNode(id), values),
    failLookup: (name, value) => { lookupFailures[name] = value; },
    deleteBookmark: async (id) => {
      const node = findNode(id);
      if (!node) return;
      const parent = findNode(node.parentId);
      parent.children = parent.children.filter((child) => child.id !== id);
      removed.push(id);
    },
    setFolderMetadata: (values) => Object.assign(findNode("2"), values),
    bookmarksChanged
  };
}

function latestBookmarkSnapshot(messages) {
  return messages.filter((message) => message.type === "bookmarks_snapshot").at(-1);
}

function applyBookmarks(extension, operations) {
  extension.nativeMessage.emit({
    type: "bookmarks_apply",
    request_id: "request-1",
    profile_id: extension.profileId,
    session_id: extension.sessionId,
    operations
  });
}

async function bookmarkResult(extension) {
  for (let attempt = 0; attempt < 20; attempt += 1) {
    const result = extension.nativeMessages.find((message) => message.type === "bookmarks_result");
    if (result) return result;
    await new Promise(setImmediate);
  }
  throw new Error("bookmark result was not posted");
}

test("the extension reports Chrome's bookmark tree with folder paths and account state", async () => {
  const extension = await loadBackground();
  const snapshot = latestBookmarkSnapshot(extension.nativeMessages);
  assert.ok(snapshot);
  assert.deepEqual(
    snapshot.bookmarks.map((bookmark) => ({
      id: bookmark.id,
      parentId: bookmark.parent_id,
      folder: bookmark.folder_path,
      syncing: bookmark.syncing,
      unmodifiable: bookmark.unmodifiable,
      unmodifiableKnown: bookmark.unmodifiable_known
    })),
    [
      { id: "10", parentId: "1", folder: "Bookmarks bar", syncing: true,
        unmodifiable: null, unmodifiableKnown: true },
      { id: "11", parentId: "2", folder: "Other bookmarks", syncing: null,
        unmodifiable: null, unmodifiableKnown: true }
    ]
  );
  assert.deepEqual(
    snapshot.folders.map((folder) => [folder.id, folder.path]),
    [["1", "Bookmarks bar"], ["2", "Other bookmarks"]]
  );
});

test("large bookmark trees are split into bounded Native Messaging chunks", async () => {
  const nodes = bookmarkFixture();
  const folder = nodes["0"].children[1];
  for (let index = 0; index < 6000; index += 1) {
    folder.children.push({
      id: String(1000 + index),
      parentId: folder.id,
      title: `Large bookmark ${index} ${"x".repeat(96)}`,
      url: `https://example.com/library/${index}`,
      dateAdded: 1700000000000 + index
    });
  }
  const extension = await loadBackground({ nodes });
  for (let attempt = 0; attempt < 20; attempt += 1) {
    if (extension.nativeMessages.some((message) => message.type === "bookmarks_snapshot_chunk")) break;
    await new Promise(setImmediate);
  }
  const chunks = extension.nativeMessages.filter((message) =>
    message.type === "bookmarks_snapshot_chunk");
  assert.ok(chunks.length > 1);
  assert.equal(chunks.length, chunks[0].chunk_count);
  assert.deepEqual(chunks.map((chunk) => chunk.chunk_index),
    Array.from({ length: chunks.length }, (_, index) => index));
  assert.ok(chunks.every((chunk) => Buffer.byteLength(JSON.stringify(chunk)) <= 512 * 1024));
  assert.ok(chunks.every((chunk) => chunk.profile_id === extension.profileId));
  assert.equal(chunks.reduce((count, chunk) => count + chunk.bookmarks.length, 0), 6002);
});

test("a delete targets the queued Chrome id and leaves the same URL in another folder alone", async () => {
  const extension = await loadBackground();
  applyBookmarks(extension, [{
    operation_id: "delete-1",
    action: "delete",
    profile_id: extension.profileId,
    bookmark_id: "10",
    parent_id: "1",
    url: "https://example.com/VideoABC",
    title: "Case sensitive",
    expected_date_added_ms: 1700000000000
  }]);

  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].operation_id, "delete-1");
  assert.equal(result.results[0].profile_id, extension.profileId);
  assert.equal(result.results[0].status, "applied");
  assert.deepEqual(extension.removed, ["10"]);
  assert.ok(extension.hasBookmark("11"));
});

test("a delete with a stale creation timestamp is a conflict and does not remove anything", async () => {
  const extension = await loadBackground();
  applyBookmarks(extension, [{
    operation_id: "delete-stale",
    action: "delete",
    profile_id: extension.profileId,
    bookmark_id: "10",
    parent_id: "1",
    url: "https://example.com/VideoABC",
    title: "Case sensitive",
    expected_date_added_ms: 1600000000000
  }]);

  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].status, "conflict");
  assert.deepEqual(extension.removed, []);
  assert.ok(extension.hasBookmark("10"));
});

test("a delete rejects a changed URL, title, or parent", async () => {
  for (const [field, value] of [
    ["url", "https://example.com/replacement"],
    ["title", "Changed title"],
    ["parentId", "2"]
  ]) {
    const extension = await loadBackground();
    extension.updateBookmark("10", { [field]: value });
    applyBookmarks(extension, [{
      operation_id: `delete-changed-${field}`,
      action: "delete",
      profile_id: extension.profileId,
      bookmark_id: "10",
      parent_id: "1",
      url: "https://example.com/VideoABC",
      title: "Case sensitive",
      expected_date_added_ms: 1700000000000
    }]);
    const result = await bookmarkResult(extension);
    assert.equal(result.results[0].status, "conflict", field);
    assert.deepEqual(extension.removed, [], field);
  }
});

test("managed bookmarks and inconclusive lookups are never deleted", async () => {
  const managed = await loadBackground();
  managed.updateBookmark("10", { unmodifiable: "managed" });
  applyBookmarks(managed, [{
    operation_id: "delete-managed",
    action: "delete",
    profile_id: managed.profileId,
    bookmark_id: "10",
    parent_id: "1",
    url: "https://example.com/VideoABC",
    title: "Case sensitive",
    expected_date_added_ms: 1700000000000
  }]);
  const managedResult = await bookmarkResult(managed);
  assert.equal(managedResult.results[0].status, "permanent_failure");
  assert.deepEqual(managed.removed, []);

  const unknown = await loadBackground();
  unknown.failLookup("get", true);
  unknown.failLookup("getTree", true);
  applyBookmarks(unknown, [{
    operation_id: "delete-unknown",
    action: "delete",
    profile_id: unknown.profileId,
    bookmark_id: "10",
    parent_id: "1",
    url: "https://example.com/VideoABC",
    title: "Case sensitive",
    expected_date_added_ms: 1700000000000
  }]);
  const unknownResult = await bookmarkResult(unknown);
  assert.equal(unknownResult.results[0].status, "outcome_unknown");
  assert.deepEqual(unknown.removed, []);
});

test("replaying a completed create does not create a duplicate bookmark", async () => {
  const extension = await loadBackground();
  const operation = {
    operation_id: "create-1",
    action: "create",
    profile_id: extension.profileId,
    url: "https://example.com/new",
    title: "New bookmark"
  };

  applyBookmarks(extension, [operation]);
  await bookmarkResult(extension);
  assert.equal(extension.created.length, 1);

  const restarted = await loadBackground({
    stored: extension.stored,
    nodes: extension.nodes,
    generatedProfileId: "22222222-2222-4222-8222-222222222222"
  });
  assert.equal(restarted.profileId, extension.profileId);
  applyBookmarks(restarted, [operation]);
  const result = await bookmarkResult(restarted);
  assert.equal(result.results[0].status, "applied");
  assert.equal(extension.created.length, 1);
  assert.equal(restarted.created.length, 0);
});

test("malformed durable receipt records fail closed before a create", async () => {
  const extension = await loadBackground();
  extension.stored.watchers_bookmark_operations_v2 = {
    schema_version: 2,
    operations: {
      "malformed-create": {
        profile_id: extension.profileId,
        action: "create",
        state: "unknown-state"
      }
    }
  };
  applyBookmarks(extension, [{
    operation_id: "malformed-create",
    action: "create",
    profile_id: extension.profileId,
    url: "https://example.com/should-not-be-created",
    title: "Must stay absent"
  }]);
  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].status, "retryable_failure");
  assert.equal(extension.created.length, 0);
});

test("a completed create does not resurrect a bookmark deleted later", async () => {
  const extension = await loadBackground();
  const operation = {
    operation_id: "create-deleted-later",
    action: "create",
    profile_id: extension.profileId,
    url: "https://example.com/deleted-later",
    title: "Deleted later"
  };
  applyBookmarks(extension, [operation]);
  await bookmarkResult(extension);
  const createdId = extension.created[0].id;
  // Simulate a later user action through Chrome, after the create receipt exists.
  await extension.deleteBookmark(createdId);
  extension.nativeMessages.length = 0;
  applyBookmarks(extension, [operation]);
  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].status, "applied_missing");
  assert.equal(extension.created.length, 1);
});

test("a replay returns the recorded create identity after the user edits the bookmark", async () => {
  const extension = await loadBackground();
  const operation = {
    operation_id: "create-edited",
    action: "create",
    profile_id: extension.profileId,
    url: "https://example.com/new",
    title: "Original title"
  };
  applyBookmarks(extension, [operation]);
  await bookmarkResult(extension);
  extension.updateBookmark("100", { title: "Changed on another device" });

  extension.nativeMessages.length = 0;
  applyBookmarks(extension, [operation]);
  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].status, "applied");
  assert.equal(result.results[0].bookmark.title, "Original title");
  assert.equal(extension.created.length, 1);
  assert.equal(extension.hasBookmark("100"), true);
});

test("a failed lookup for a completed create is unknown and never recreates it", async () => {
  const extension = await loadBackground();
  const operation = {
    operation_id: "create-lookup-error",
    action: "create",
    profile_id: extension.profileId,
    url: "https://example.com/new",
    title: "New bookmark"
  };
  applyBookmarks(extension, [operation]);
  await bookmarkResult(extension);
  extension.failLookup("get", true);
  extension.failLookup("getTree", true);

  extension.nativeMessages.length = 0;
  applyBookmarks(extension, [operation]);
  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].status, "outcome_unknown");
  assert.equal(extension.created.length, 1);
});

test("a started create with no receipt is ambiguous and never repeated", async () => {
  const extension = await loadBackground();
  const operation = {
    operation_id: "create-ambiguous",
    action: "create",
    profile_id: latestBookmarkSnapshot(extension.nativeMessages).profile_id,
    url: "https://example.com/ambiguous",
    title: "Ambiguous"
  };
  // The intent represents a service-worker crash after execution started.
  const stored = extension.stored;
  assert.ok(stored);
  stored.watchers_bookmark_operations_v2 = {
    schema_version: 2,
    operations: {
      "create-ambiguous": {
        profile_id: operation.profile_id,
        state: "started",
        action: "create",
        url: operation.url,
        title: operation.title,
        parent_id: "2"
      }
    }
  };
  applyBookmarks(extension, [operation]);
  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].status, "outcome_unknown");
  assert.equal(extension.created.length, 0);
});

test("new operations with the same URL are separate explicit creations", async () => {
  const extension = await loadBackground();
  const profileId = extension.profileId;
  for (const operationId of ["duplicate-a", "duplicate-b"]) {
    extension.nativeMessages.length = 0;
    applyBookmarks(extension, [{
      operation_id: operationId,
      action: "create",
      profile_id: profileId,
      url: "https://example.com/same",
      title: "Same title"
    }]);
    await bookmarkResult(extension);
  }
  assert.equal(extension.created.length, 2);
});

test("create refuses when the account-backed Other bookmarks folder is absent", async () => {
  const extension = await loadBackground();
  // Clear the folder's account metadata to simulate unsupported/unavailable Chrome metadata.
  extension.setFolderMetadata({ folderType: undefined, syncing: false });
  const profileId = extension.profileId;
  applyBookmarks(extension, [{
    operation_id: "no-account-folder",
    action: "create",
    profile_id: profileId,
    url: "https://example.com/local-only",
    title: "Must not be local"
  }]);
  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].status, "retryable_failure");
  assert.equal(extension.created.length, 0);
});

test("wrong-profile operations are rejected before Chrome is mutated", async () => {
  const extension = await loadBackground();
  extension.nativeMessage.emit({
    type: "bookmarks_apply",
    request_id: "wrong-profile",
    profile_id: "22222222-2222-4222-8222-222222222222",
    session_id: extension.sessionId,
    operations: [{
      operation_id: "wrong-profile-create",
      action: "create",
      profile_id: "22222222-2222-4222-8222-222222222222",
      url: "https://example.com/wrong-profile",
      title: "Wrong profile"
    }]
  });
  const result = await bookmarkResult(extension);
  assert.equal(result.results[0].status, "profile_mismatch");
  assert.equal(extension.created.length, 0);
});

test("create and delete events schedule a fresh snapshot", async () => {
  const extension = await loadBackground();
  const before = extension.nativeMessages.filter((message) => message.type === "bookmarks_snapshot").length;
  extension.bookmarksChanged.emit("created", { id: "99", parentId: "2", title: "New", url: "https://example.com/new" });
  await new Promise((resolve) => setTimeout(resolve, 350));
  const after = extension.nativeMessages.filter((message) => message.type === "bookmarks_snapshot").length;
  assert.ok(after > before);
});
