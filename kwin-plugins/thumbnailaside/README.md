# Pinned Thumbnails for KWin

This KWin 6 effect keeps selected windows visible as compositor-rendered
thumbnails at the bottom right of every usable output. Pinning happens through
a window picker, not through whatever window happens to be focused.

## Use

`Meta+Ctrl+W` opens the pin picker on **every** output at once. The picker lists
current windows with an icon, a caption, and a pin indicator. Clicking a row
toggles its pin immediately without closing the picker, so several windows can
be pinned or unpinned in one session; pinned windows move to a separate
**Pinned** list above the remaining windows for fast unpinning. Clicks on the
panel background are swallowed, while `Esc` or a click outside the panel closes
it without changing any pin. The picker stays open after the shortcut keys are
released, and it never activates the window it lists.

`Meta+Ctrl+R` still toggles the pin of the focused window for quick work, and
`Meta+Ctrl+Shift+R` clears all pins. Closing a pinned window removes it
automatically. All three actions are configurable under
*System Settings → Shortcuts → KWin*.

The effect owns the authoritative pin state and exposes it at
`/Effects/PinnedThumbnails` on KWin's session D-Bus service
(`toggleWindow`, `unpinWindow`, `isPinned`, `pinnedWindowIds`, `clear`, plus a
`pinnedChanged` signal).

## Build and tests

Use the app Makefile, which keeps build output in the repository's configured
RAM build tree:

```bash
make -C kwin-plugins/thumbnailaside
make -C kwin-plugins/thumbnailaside build-release
make -C kwin-plugins/thumbnailaside test
```

The tests cover output-stack geometry, the picker model and its QML role names,
the picker's click, keyboard, and accessibility contract, plus a static
`check_effect_contract` test for what needs a running compositor to verify: the
shortcut actions the effect registers itself, the picker QML install path, the
picker dismissal contract, and that the installed plugin binary matches the
source version. `make test` runs them through CTest with the offscreen Qt
platform for QML. Set `THUMBNAILASIDE_SKIP_INSTALL_CHECK=1` to skip the
installed-plugin version check.

The system plugin is built in the configured RAM build tree and installed by
the component Makefile. Run this after source changes:

```bash
make -C kwin-plugins/thumbnailaside install
```

The target installs the effect, enables it, and registers its shortcuts in the
current Plasma session. If KWin continues running a previously loaded plugin
binary, log out and back in to load the replacement. `upgrade.sh` remains a
compatibility wrapper for the same Make target.

Published releases can also be installed per-user by `commonui-installer`.
Those releases place the effect and configuration modules under the user's Qt
plugin directory and the picker QML under the user's data directory. Restart
Plasma after an update to reload an effect that KWin already has loaded.

## Rendering and lifecycle

- Pinned thumbnails are painted with `effects->drawWindow()`, the same path the
  compositor uses for the window itself. No capture pipeline, offscreen buffer,
  process, or thread is created, and nothing is rendered for a pin that is not
  visible on an output.
- The picker is a `QuickSceneEffect` scene, so KWin provides one input-capable
  QML view per output and composites it as an overlay. It exists only while the
  picker is open; its views are destroyed on close, so a closed picker costs no
  memory.
- The picker shows icons and captions only. It deliberately avoids
  `KWin.WindowThumbnail`, which would force a separate offscreen render of every
  listed window.
- Window identity is KWin's `internalId`; multiple windows from one app can be
  pinned independently.
- Only pinned windows receive damage handlers. Geometry, minimize, hidden,
  desktop, stacking, and activation changes update fullscreen suppression,
  including while a fullscreen window exists in the background.
- Fullscreen state is tracked through KWin signals. Thumbnails are suppressed
  only while a fullscreen window is actually foreground on its output; a
  fullscreen window covered by normal windows (for example a game left running
  in the background) does not hide them. Other outputs can continue to show
  thumbnails while one output is fullscreen.
- A pinned window is not shown as a thumbnail on any desktop/output while it is
  focused, while other pinned windows that are not focused continue to be shown.
- Screen lock and full-screen effects suppress thumbnail painting.
- The effect returns `false` from `blocksDirectScanout()`. This is intended to
  avoid a global scanout block; output-specific direct-scanout behavior still
  needs runtime validation on the installed compositor and GPU.
- Thumbnail dimensions preserve source aspect ratios and shrink to fit the
  output's usable geometry. Width defaults to 240 logical pixels, spacing to
  8, and margins use the shared `Space16` design token.
- The picker lists normal windows and dialogs that are visible or minimized on
  the current desktop and activity, skipping windows excluded from the task
  switcher.

These are implementation properties, not measured performance results. The
effect has not yet been profiled across the benchmark matrix in the design
plan.

## Profiling

Keep the same workload and sampling duration for stock KWin and each effect
scenario. For example, run once with no pins, once with one static pin, and
once with a dynamic source window:

```bash
make -C kwin-plugins/thumbnailaside benchmark DURATION_SECONDS=60
```

The script reports `smaps_rollup`, `pidstat` CPU and memory samples, and
`perf stat` counters when `perf` is available. `perf` may require local kernel
permissions. Record the scenario and compare PSS/private memory as well as
RSS; the script does not automate pinning or infer which scenario is active.
