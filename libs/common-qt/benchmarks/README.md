# Desktop app memory comparison

Run the supported root build and measure the four daily desktop apps in two
fresh build trees:

```sh
libs/common-qt/benchmarks/build_desktop_memory.sh
```

The script uses `make build APP=... CPU=native` for MusicPlayer, Everything
Search, Cliphist, and MyMedia. It makes a static build and an experimental
versioned shared CommonQt build, then launches both sets inside `bwrap`, a
private D-Bus session, and Xvfb. The helper has no unsandboxed fallback. It
uses fresh home/config directories, waits three seconds after all windows are
visible, then samples `/proc/<pid>/smaps_rollup` and exercises window resizing.
Five interleaved runs reduce order bias. Build trees, staged binaries, and
machine-readable results remain in a new directory under `.build/desktop-memory/`.

## Measurement from this review

Five interleaved headless runs gave these median per-process PSS values. KiB is
reported as read from `smaps_rollup`.

| Processes | Static PSS | Shared PSS | Static private dirty | Shared private dirty |
|---|---:|---:|---:|---:|
| MusicPlayer alone | 58,310 | 59,253 | 32,920 | 33,020 |
| Everything Search alone | 33,552 | 34,564 | 18,712 | 18,896 |
| Cliphist alone | 26,579 | 27,556 | 15,692 | 15,796 |
| MyMedia alone | 55,573 | 56,336 | 31,128 | 31,208 |
| All four open | 155,055 | 151,692 | 97,784 | 98,048 |

With all four open, shared CommonQt saves 3,363 KiB of aggregate PSS, about
2.2%. Private dirty memory rises by 264 KiB. The latest of the four windows
appeared at a median of 805 ms for static and 939 ms for shared. After resize,
aggregate PSS was 155,097 KiB static and 151,597 KiB shared.

For a single open app, shared builds used 0.7–1.0 MiB more PSS. The shared
build therefore helps only when enough of these apps are open together, and
the measured saving is small. Keep the supported release builds static. This
also lets downloaded app versions continue to run across skewed machines
without requiring a matching CommonQt shared-library package at every upgrade.

For context, the four staged static executables total 31,448,824 bytes. The
shared executables plus their two required CommonQt libraries total 25,006,840
bytes, about 6.1 MiB smaller before packaging and compression. That modest disk
saving does not offset the runtime package and ABI coordination for these
releases.

The measurement does not include plasmashell or live application data. A
separate passive sample of the running Plasma session was about 615–621 MiB
PSS. It was taken on one desktop state and is not a before/after comparison.
