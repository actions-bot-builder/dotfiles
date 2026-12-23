(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  const music = lib.music ??= {};

  const DAY_MS = 24 * 60 * 60 * 1000;

  // Listening days are local calendar dates, not UTC ones: a track played at
  // 00:30 belongs to the day the listener experienced. `getTimezoneOffset` is
  // the offset of that instant, so a DST change inside the day is ignored.
  function localDay(ms = Date.now()) {
    return Math.floor((ms - new Date(ms).getTimezoneOffset() * 60 * 1000) / DAY_MS);
  }

  // The runtime accepts integer calendar days only. Timestamp conversion is
  // confined to the one-time backup importer.
  function toDay(value) {
    if (!Number.isSafeInteger(value) || value <= 0 || value > 100_000) return null;
    return value;
  }

  // Merges `incoming` into `target` in place, keeping the earliest day for every
  // track. Returns how many entries were added or moved earlier, so a caller
  // can tell a no-op retry from a real change without comparing whole objects.
  function mergePlayed(target, incoming) {
    let changed = 0;
    for (const key in incoming) {
      const day = toDay(incoming[key]);
      if (day === null) continue;
      const existing = toDay(target[key]);
      if (existing === null || day < existing) {
        target[key] = day;
        changed++;
      }
    }
    return changed;
  }

  music.db = { DAY_MS, localDay, toDay, mergePlayed };
})();
