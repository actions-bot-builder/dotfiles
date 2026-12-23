const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

const source = readFileSync(join(__dirname, "..", "spotify", "CustomApps", "watchers-discovery", "index.js"), "utf8");

function createDiscovery(search, { clickTab = "Discography" } = {}) {
  const states = [];
  const effects = [];
  const timers = new Set();
  let stateIndex;
  let effectIndex;
  let pendingEffects;
  let tree;

  const React = {
    createElement: (type, props, ...children) => ({ type, props, children }),
    useState(initial) {
      const index = stateIndex++;
      if (!(index in states)) states[index] = typeof initial === "function" ? initial() : initial;
      return [states[index], update => {
        states[index] = typeof update === "function" ? update(states[index]) : update;
      }];
    },
    useEffect(effect, deps) {
      const index = effectIndex++;
      const previous = effects[index];
      if (previous && deps.every((value, i) => Object.is(value, previous.deps[i]))) return;
      pendingEffects.push(() => {
        previous?.cleanup?.();
        effects[index] = { deps, cleanup: effect() };
      });
    },
    useCallback: callback => callback,
    useMemo: callback => callback()
  };
  const render = runInNewContext(source + "\nWatchersDiscovery;", {
    Spicetify: { React },
    WatchersDiscoveryApi: {
      search,
      watchersRequest: async () => ({ status: {} }),
      followedReleases: async () => ({ items: [] }),
      artistAlbums: async () => ({ items: [], total: 0 })
    },
    window: { addEventListener() {}, removeEventListener() {} },
    localStorage: { getItem: () => null },
    setInterval() {},
    clearInterval() {},
    setTimeout(callback) { timers.add(callback); return callback; },
    clearTimeout(callback) { timers.delete(callback); }
  });

  function update() {
    stateIndex = 0;
    effectIndex = 0;
    pendingEffects = [];
    tree = render();
    pendingEffects.forEach(effect => effect());
  }
  function find(match) {
    function walk(node) {
      if (Array.isArray(node)) return node.map(walk).find(Boolean);
      if (!node?.type) return undefined;
      return match(node) ? node : walk(node.children);
    }
    return walk(tree);
  }
  update();
  if (clickTab) {
    find(node => node.props?.className === "wd-tab" && node.children.includes(clickTab)).props.onClick();
    update();
  }
  return { update, find, timers };
}

test("the followed releases view defaults to a 30-day window", () => {
  const { find } = createDiscovery(() => Promise.resolve([]), { clickTab: null });
  assert.equal(find(node => node.type === "select").props.value, 30);
});

test("submitting an artist query discards late suggestions, including for an empty result", async () => {
  let completeSuggestion;
  let calls = 0;
  const artist = { name: "Radiohead", id: "artist-id", uri: "spotify:artist:artist-id" };
  const { update, find, timers } = createDiscovery(() => {
    calls++;
    if (calls === 1) return new Promise(resolve => { completeSuggestion = resolve; });
    return Promise.resolve(calls === 2 ? [] : [artist]);
  });
  const suggestions = () => find(node => node.props?.className === "wd-suggest");
  const type = value => {
    find(node => node.type === "input" && node.props.type === "search").props.onChange({ target: { value } });
    update();
  };
  const startTypeahead = () => {
    const callback = timers.values().next().value;
    assert.ok(timers.delete(callback));
    callback();
    update();
  };
  const settle = async () => {
    await new Promise(resolve => setImmediate(resolve));
    update();
  };

  type("Radiohe");
  startTypeahead();
  assert.ok(suggestions());
  await find(node => node.type === "form").props.onSubmit({ preventDefault() {} });
  update();
  assert.ok(find(node => node.children.includes("No matches found.")));
  completeSuggestion([artist]);
  await settle();
  assert.equal(suggestions(), undefined);

  type("Radiohea");
  startTypeahead();
  await settle();
  find(node => node.props?.className === "wd-suggest-item").props.onClick();
  await settle();
  assert.ok(find(node => node.children.includes("0 releases by Radiohead")));
  assert.equal(suggestions(), undefined);
  assert.equal(timers.size, 0, "selecting a suggestion does not debounce its completed name");
});
