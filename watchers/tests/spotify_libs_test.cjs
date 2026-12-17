const assert = require("node:assert/strict");
const { existsSync, readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

const watchersDir = join(__dirname, "..");
const appsRoots = [join(watchersDir, ".."), join(watchersDir, "..", "..", "apps")];
const libraryPath = appsRoots
  .map(root => join(root, "userscripts", "libs", "watchers-music.js"))
  .find(existsSync);
assert.ok(libraryPath, "shared Watchers music library is missing from this checkout");
const library = readFileSync(libraryPath, "utf8");

const START = "  // <watchers-music shared library>";
const END = "  // </watchers-music shared library>";

test("the custom app vendors the shared Watchers library verbatim", () => {
  const copy = readFileSync(
    join(watchersDir, "spotify", "CustomApps", "watchers-discovery", "src", "watchers-music.js"),
    "utf8"
  );
  assert.equal(copy, library, "vendored copy is stale; run: make -C apps/watchers spotify-libs");
});

test("the extension bundle embeds the shared Watchers library", () => {
  const extension = readFileSync(join(watchersDir, "spotify", "Extensions", "watchers-sync.js"), "utf8");
  const start = extension.indexOf(`${START}\n`);
  const end = extension.indexOf(END);
  assert.ok(start >= 0, "shared library start marker is missing");
  assert.ok(end > start, "shared library end marker is missing");
  assert.equal(
    extension.slice(start + START.length + 1, end),
    library,
    "bundled library is stale; run: make -C apps/watchers spotify-libs"
  );
});

test("the app manifest loads the shared library before the API", () => {
  const manifest = JSON.parse(
    readFileSync(join(watchersDir, "spotify", "CustomApps", "watchers-discovery", "manifest.json"), "utf8")
  );
  assert.deepEqual(manifest.subfiles.slice(0, 2), ["src/watchers-music.js", "src/api.js"]);
  for (const subfile of manifest.subfiles) {
    assert.ok(readFileSync(join(watchersDir, "spotify", "CustomApps", "watchers-discovery", subfile)));
  }
});

test("the topbar bundles the native app view, API, icon and styles", () => {
  const spotify = join(watchersDir, "spotify");
  const app = join(spotify, "CustomApps", "watchers-discovery");
  const extension = readFileSync(join(spotify, "Extensions", "watchers-sync.js"), "utf8");
  const bundle = extension.split("  // <watchers-discovery bundle>\n")[1]?.split("  // </watchers-discovery bundle>")[0];
  assert.ok(bundle, "Discovery bundle is missing");
  const source = bundle.replace(/^    /gm, "");
  for (const file of ["src/api.js", "index.js"]) {
    assert.ok(source.includes(readFileSync(join(app, file), "utf8").trimEnd()), `${file} drifted`);
  }
  const { discoveryIcon, discoveryStyle } = runInNewContext(bundle + "\n({ discoveryIcon, discoveryStyle })");
  const manifest = JSON.parse(readFileSync(join(app, "manifest.json"), "utf8"));
  assert.equal(discoveryIcon, readFileSync(join(app, manifest.icon), "utf8").trim());
  assert.equal(discoveryStyle, readFileSync(join(app, "style.css"), "utf8"));
});
