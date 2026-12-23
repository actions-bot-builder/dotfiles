# Everything Search

[![CI](https://github.com/actions-bot-builder/dotfiles/actions/workflows/release.yml/badge.svg)](https://github.com/actions-bot-builder/dotfiles/actions/workflows/release.yml)

A fast, desktop-agnostic file search application for Linux — inspired by [Everything](https://www.voidtools.com/) on Windows.

Everything Search answers from a warm in-RAM metadata index, with **fd** as both a cold-start fallback and an explicit live "all files, no exclusions" escape hatch.

Run the commands in this file from this `everything-search/` directory unless a section says to run from the repository root.

---

## Architecture & System Design

Everything Search is split into a GUI frontend and a multi-threaded core search engine:

```text
┌──────────────────────────────────────────────────────────────────────────┐
│                        Qt 6 GUI (KDE Plasma)                             │
│     (Keyboard-driven table, async result streaming, settings UI)         │
└────────────────────────────────────┬─────────────────────────────────────┘
                                     │ Single Instance (local socket)
┌────────────────────────────────────▼─────────────────────────────────────┐
│                         Tokio Async Runtime                              │
├────────────────────────────────────┬─────────────────────────────────────┤
│  Warm metadata index (all roots)   │  Cold fallback (index not ready)    │
│ ┌──────────────────────────────┐   │ ┌────────────────────────────────┐  │
│ │ In-RAM arena (32 B records)  │   │ │ fd (live scan)                 │  │
│ │ OCR text for images          │   │ │ Rust statx ctime walker        │  │
│ │ SQLite as durable truth      │   │ │ Live-all fd (`/`, no excludes) │  │
│ └───────────────┬──────────────┘   │ └────────────────┬───────────────┘  │
└─────────────────┼──────────────────┴──────────────────┼──────────────────┘
                  │                                     │
                  └────────────────┬────────────────────┘
                                   │
                   ┌───────────────▼──────────────┐
                   │ Parallel Rayon Matcher Engine│
                   │  - Path & Basename filtering │
                   │  - Duplicate path dedup      │
                   │  - Exclude rules / globs     │
                   │  - Content search via rga    │
                   └──────────────────────────────┘
```

### Key Components

1. **GUI & IPC (`everything-search-gui`)**
   - Qt 6 Widgets on KDE Plasma, with a keyboard-driven `QTableView` model and a syntax help popover inside the search field.
   - Enforces a single-instance model over a local socket. Subsequent launches bring the existing window into focus instantly.
2. **Hybrid Search Pipeline (`everything-search-core`)**
   - **Warm Index**: Every search root is crawled into SQLite once and answered from the in-RAM arena, so a keystroke never spawns a scanner.
   - **Cold startup**: An empty query shows recent rows from SQLite while the RAM index loads. The same search refreshes once the RAM index is ready. With no usable saved index, the app scans for recent entries — files *and* folders — with `fd` and its ctime walker.
   - **Live-all mode**: The backend dropdown can bypass the index and all configured exclusions, scanning each searchable filesystem mount with `fd` in parallel for files the warm index cannot know about. Results appear as each mount finishes, and the GUI names mounts whose results are still pending. It is slow and meant for occasional use.
   - **Recent Files Walker (`statx`)**: Runs a multi-threaded ctime pass in native Rust using `statx(2)` to find newly created or copied files and folders even if their original modification times (`mtime`) were preserved, so a tree copied in with `cp -a` still appears in the empty-query view. The directories it visits are the same ones the walk already recurses into, so the extra `statx` calls are one per directory.
3. **Warm Metadata Index**
   - A background crawler indexes every search root — home, `extra_roots`, `follow_symlinks_roots` and the mechanical-drive `hdd_roots` — into a local SQLite database (`hdd_index.db`). SQLite is the durable truth; it is never queried per keystroke.
   - On startup the whole metadata set is loaded into a contiguous, padding-free arena in RAM (`InMemIndex`): 32 bytes per entry (parent, name offset, mtime, sort key, size, path bloom, kind), with symlink targets and sub-4 GiB overflow sizes in side tables, and one shared name arena. Search answers come from that arena with a bloom-filter prescreen, so a keystroke at 735k entries costs a few milliseconds instead of spawning `fd`.
   - Image files (`png`, `jpg`, `gif`, `webp`, `bmp`, `tiff`) are OCR'd once with `tesseract`, and the text is matched by `content:` queries straight from the arena. Only the **home tree** is read — screenshots, scans and notes live there, while `/tmp`, `/dev/shm` and media mounts are churn — newest images first, images under 2 KB (icons, sprites) skipped, and at most 1500 per pass. The app runs a pass at startup and then hourly; passes are paused while the window is unfocused, and a pass is skipped whenever the systemd crawl/indexer holds the index lock, because that job runs the same home-only pass itself.
   - PDFs have their text layer extracted with `pdftotext` (poppler) and matched the same way. Only the directories listed in `pdf_text_roots` are read: a book library's text is worth keeping, every PDF on the machine's is not. PDFs above 200 MB are skipped, the text is capped at 256 KiB per file, and at most 400 PDFs are read per pass. A PDF with no text layer — a scan that was never OCR'd — is recorded as "read, nothing to match" and is not read again until the file changes, so a scan-heavy library costs one `pdftotext` run per file and nothing after that. The same startup/periodic pass as the images drives it; removing a directory from the list (or clearing it) drops the text it stored.
   - Extracted text (images and PDFs together) is **budgeted in RAM**: the 32 MiB belonging to the newest files stays resident with the arena, and the rest remains in SQLite. `content:` still finds the capped files — the pipeline runs `rga` over the indexed paths too — they just miss the instant first snapshot. The arena itself is shrunk to the exact entry/name count after loading, so a million-row index does not keep the spare capacity its growth left behind.
   - Between crawls the index stays fresh on its own: a background sweep re-stats the indexed directories in slices, re-reads only the folders whose mtime moved, and publishes what it found to a live overlay. While edits are arriving it sweeps every second; after a full quiet pass it backs off to a small batch every ten seconds, so an idle window does not keep re-stat'ing the whole tree (a screenshot saved a moment ago is in the results of the next query, and deleted entries stop being offered; where fanotify is available the overlay also receives kernel events). While the window is not focused the sweep parks entirely and catches up on refocus, so a backgrounded app uses no CPU. The arena itself is rebuilt only when another connection committed (the periodic systemd crawl, a text pass) or the sweep has queued 1000 changes for the live overlay, so a quiet session does not re-read — and briefly double — the whole index every five minutes; the overlay bridges the gap in between and is capped safely above that backlog.
4. **Streaming Engine & Matcher**
   - Search results stream asynchronously over Tokio channels into Rayon worker threads.
   - Deduplicates results by filesystem path, then applies global path exclusions before updating the UI model.

---

## Search Syntax

| Syntax | Example | Description |
|--------|---------|-------------|
| **AND Search** | `src main.rs` | Match paths containing all words |
| **Prefix Match** | `/home doc` | `home` must follow a `/` boundary |
| **Suffix Match** | `src/` | `src` must precede a `/` boundary |
| **Exact Dir** | `/src/` | Exact directory component match |
| **Quoted Name** | `"test file"` | Words inside quotes must appear in the **filename/basename** |
| **Type Filter** | `type:f report` | Files only (`type:file`, `type:f`) |
| **Type Filter** | `type:d src` | Directories only (`type:dir`, `type:d`) |
| **Content** | `content:TODO` | Search inside file contents (requires `ripgrep-all` / `rga`) |
| **Image text** | `content:invoice ext:png` | Find images whose OCR text contains `invoice` |
| **PDF text** | `content:invoice ext:pdf` | Find PDFs whose indexed text layer contains `invoice` |

---

## Keyboard Shortcuts

| Shortcut | Action |
|----------|--------|
| `Escape` | Clear search bar / close window |
| `Ctrl+L` | Focus search bar |
| `Ctrl+Space` | Show stored queries (typing already suggests matching ones) |
| `Enter` | Open selected file or directory |
| `Ctrl+Enter` | Open containing directory in file manager |
| `Ctrl+C` | Copy selected file URIs to clipboard |
| `Ctrl+A` | Select all results |
| `F5` | Re-run the current search |
| `Ctrl+1` | Toggle Fuzzy search |
| `Ctrl+2` | Toggle Case sensitive search |
| `Ctrl+3` | Toggle Search folders only |

---

## Installation

### Prerequisites

- **`fd`** (or `fd-find`) — live filesystem scanner and the live-all escape hatch (required)
- **`ripgrep-all`** (`rga`) — content searching inside PDF/Docx/ZIP (optional)
- **`tesseract`** + `tesseract-data-eng` — text search inside images (optional)
- **`poppler`** (`pdftotext`) — text search inside the PDFs under `pdf_text_roots` (optional)
- **Rust 1.95+**, `pkg-config`, Qt 6 Widgets, KF6 SyntaxHighlighting, `cmake`

The GUI is the Qt application in `everything-search-gui/`; the Rust workspace
here builds only the search core it links against. Because the GUI builds in
the shared C++ superbuild, the `setup-arch` and `setup-debian` targets also
install its native dependencies (Qt 6, KF6 SyntaxHighlighting, SQLite, LuaJIT,
mpv, TagLib, Rubber Band, libzip, and ALSA).

### Arch Linux / CachyOS (Recommended)

From the repository root:

```bash
make -C everything-search setup-arch
make -C everything-search-gui install
```

### Ubuntu / Debian

From the repository root:

```bash
make -C everything-search setup-debian
make -C everything-search-gui install
```

---

## Configuration

Configuration is managed via `~/.config/everything-search/config.json` or edited visually via the **⚙ Settings** button in the app toolbar.

Shared settings (`extra_roots`, exclusions, …) live in `config.json`. Machine-specific settings (`hdd_roots`, `hdd_index_path`, `pdf_text_roots`, `query_history`) are read from and written to `<hostname>_config.json` in the same directory. Keeping them separate lets a synced dotfiles repository share the common configuration without applying another host's drives, index location, or search history. Window geometry already lives in `window_state_<hostname>.json`.

```json
{
  "extra_roots": [],
  "follow_symlinks_roots": [
    "/home/testuser/Games"
  ],
  "exclude_patterns": [
    ".cache",
    "*cache*",
    "*Cache*",
    "build",
    "*build*",
    "target",
    "*target*",
    "**/drive_c/windows",
    "**/dosdevices"
  ],
  "exclude_path_prefixes": [
    "/proc",
    "/sys",
    "/dev",
    "/run",
    "/tmp",
    "/var/tmp",
    "/var/cache",
    "/var/log"
  ],
  "fd_changed_within": null,
  "hdd_roots": ["/mnt/hdd_data"],
  "pdf_text_roots": [],
  "deprioritized_folder_names": [".git", ".venv", "venv", "node_modules", "__pycache__", ".mypy_cache", ".pytest_cache", ".ruff_cache", ".tox", ".nox", "target", "build", "dist", ".next", ".nuxt", ".turbo"],
  "hdd_index_path": "/home/user/.local/share/everything-search"
}
```

### Options Explanation

- **`extra_roots`**: Additional mount points or directories to include in live `fd` searches (scanned without following symlinks).
- **`follow_symlinks_roots`**: Specific directories where `fd` will follow symlinks (`fd -L`), such as Wine/Proton game prefixes (`/home/user/Games`). Prevents slow global symlink resolution across `$HOME`.
- **`exclude_patterns`**: Globs matched against path components (e.g. `.cache`, `*.tmp`, `**/node_modules`).
- **`exclude_path_prefixes`**: Absolute system paths never traversed during search or indexing. A prefix *inside* a configured root excludes just that subtree, so `~/go/pkg/mod` can be dropped while `$HOME` stays indexed; a prefix that *contains* a root yields to it, so excluding `/run` does not hide a mounted `/run/media/…` HDD root. Rows for newly excluded paths are purged by the next crawl (Rebuild Index); run `sqlite3 hdd_index.db "VACUUM;"` afterwards to shrink the file.
- **`fd_changed_within`**: Manual override for the recent-file window used when no warm index is available (e.g. `"24h"`, `"7d"`). When set to `null`, the boot time is used to pick a window.
- **`hdd_roots`**: Rotational hard drive paths. Never scanned live; queried exclusively through the offline index.
- **`hdd_index_path`**: Directory where `hdd_index.db` is stored (should be placed on an SSD/NVMe volume). Leave empty to disable HDD indexing.
- **`pdf_text_roots`**: Directories whose PDFs have their text layer extracted into the warm index (`content:` queries). Empty disables PDF text indexing. The directories must already be indexed (home, `extra_roots` or `hdd_roots`); nothing outside them is ever opened, and removing an entry drops the text it stored.
- **`deprioritized_folder_names`**: Directory names whose matching results are dimmed and sorted after useful results. Defaults include VCS metadata, virtual environments, dependency trees, and common build/cache outputs; edit the list in Settings.

When `omnitray-rclone-plugin` is installed, result names also show the matching Dolphin sync state. Everything Search reads `~/.cache/omnitray-rclone-plugin/dolphin_roots.json` (respecting `XDG_CACHE_HOME`), its pending-state file, and the exported snapshots; it does not independently read rclone configuration.

---

## HDD Indexing & Background Service

To index rotational drives listed in `hdd_roots`:

1. Set `hdd_index_path` in settings to an SSD directory (e.g. `/home/user/.local/share/everything-search`).
2. Enable the periodic systemd background timer (every three hours):

```bash
systemctl --user enable --now everything-search-hdd-indexer.timer
```

To run a manual index crawl at any time:

```bash
everything-search --index-hdd
```

To see what fills the index before excluding anything, run the breakdown report (read-only, prints to stdout):

```bash
tools/index_breakdown.py                       # biggest roots, subtrees and directories
tools/index_breakdown.py --depth 4 --top 40     # finer and longer
tools/index_breakdown.py --exclude go/pkg/mod --exclude .nosnap   # simulate excludes
```

The systemd user service runs at idle CPU (`Nice=19`, `CPUSchedulingPolicy=idle`) and idle I/O priorities (`IOSchedulingClass=idle`) to ensure background crawls do not cause UI stutter.

---

## Content Search

`content:…` queries run `rga` (`ripgrep-all`) over the filename candidates supplied by the warm index or live scan. Image and PDF text comes from the text extracted into the warm arena. Content search is capped at three quarters of the available cores, aborted searches kill their `rga` process group immediately, and every helper process (`rga`, `rga-preproc`) is terminated when the GUI exits.

The warm metadata index itself is a plain SQLite file, sized by the row count rather than by anything growing unbounded. Directories are stored once in `hdd_dirs` and every file points at them (`dir_id`), so a path's directory and its full path are not repeated on every row: on a 735k-entry index that is ~104 MB in total (`hdd_files` 46 MB, its two indexes 33 MB, `hdd_dirs` and its index 20 MB). The running app keeps a 16 MiB mmap window and small page caches so the mapped pages do not dominate its resident set, and returns freed heap pages to the kernel after loading the arena; `sqlite3 hdd_index.db "VACUUM;"` compacts the file after rows are dropped. Databases written by the older `dir`/`full_path` schema are migrated in place on first open.

---

## Benchmarking & Performance Verification

The repository includes a suite separating **Application Code Benchmarks** (Criterion) from **Storage Disk I/O Benchmarks** (fio).

```text
┌────────────────────────────────────────────────────────────────────────┐
│                        Performance Workflows                           │
├───────────────────────────────────────┬────────────────────────────────┤
│    Application Benchmarks (Criterion) │    Storage Benchmarks (fio)    │
│  - ctime_walker (Rayon vs find/bfs)   │  - Read/Write throughput       │
│  - matching (Query parsing/SIMD)      │  - Random 4K IOPS & Latency    │
│  - hdd_index (SQLite FTS5 vs In-Mem)  │  - Filesystem & scheduler audit│
└───────────────────────────────────────┴────────────────────────────────┘
```

### 1. Application Code Benchmarks (Criterion)

Criterion benchmarks measure core application performance on warm page caches.

Run all micro-benchmarks:

```bash
make bench
```

#### Benchmarking Targets

- **`ctime_walker`**: Evaluates parallel ctime scanning against external processes (`bfs` / GNU `find`). Demonstrates how process spawning and pipe overhead eclipse native memory-mapped traversal.
- **`matching`**: Measures substring matching, ASCII fast-path detection, case folding, and streaming chunk exclude filters (`filter_excluded_chunk`).
- **`hdd_index`**: Benchmarks SQLite crawling, FTS5 trigram queries vs LIKE fallbacks across 10k/50k file fixtures, and RAM flat-buffer SIMD querying.

#### Baseline Comparison Workflow

To catch performance regressions during development:

```bash
# 1. Save a baseline from main branch
git switch main
make bench-baseline

# 2. Make code changes and compare against baseline
git switch your-feature-branch
make bench-compare
```

By default, `make bench-compare` fails if any benchmark regresses by more than 15%. Customize the regression threshold via:

```bash
make bench-compare PERF_REGRESSION_LIMIT=10
```

---

### 2. Storage System Auditing & fio Benchmarks

The storage workflow evaluates physical storage devices, mount settings, and filesystem overhead.

#### Install Performance Tooling

```bash
make perf-setup
```

#### Storage System Audit

Inspect mounted filesystems, mount options (`noatime`), active I/O schedulers, trim timers, and SQLite index integrity:

```bash
make perf-audit
```

#### Physical Drive Benchmark (fio)

> **Warning:** Storage benchmarks write a temporary benchmark file to disk. Verify the target parameter before running.

To measure drive throughput and latency (sequential read/write, random 4K, 70/30 mixed I/O):

```bash
mkdir -p /mnt/data/perf-test
make bench-storage PERF_TARGET=/mnt/data/perf-test CONFIRM_WRITE=1
```

Benchmarking summaries and raw JSON reports are saved automatically to `~/.local/state/everything-search/perf/<timestamp>/summary.tsv`.

---

## Optional Workload-Specific System Tuning (Arch Linux / CachyOS)

> **Note:** The following adjustments are **optional system-level tuning options**. They are not mandatory for Everything Search to function properly. Always verify and measure performance changes on your specific hardware using `make perf-audit` or benchmark tools before committing to non-default system configurations.

### 1. Evaluating VFS Cache Pressure (`vm.vfs_cache_pressure`)

When searching files, the Linux kernel caches directory structures (**dentries**) and file metadata (**inodes**) in RAM.

#### Inspecting Active Value
```bash
sysctl vm.vfs_cache_pressure
```
*(Kernel default is `100`)*

#### Trade-offs & Recommendations
- **At `100` (Default):** The kernel reclaims cached file metadata (dentries/inodes) at the same rate as file content page caches. Under high application memory pressure, directory structures are evicted from RAM, requiring subsequent file scans to re-read metadata from disk.
- **At `50` (Optional for Systems with Ample Free RAM, e.g. 16 GB+):** Tells the kernel to reclaim metadata at **half** the rate of regular page caches. Directory trees stay cached in RAM longer, accelerating repeated path lookups.
- **Drawback:** Holds Slab memory allocated to directory structures longer, reducing RAM available for active applications or page caches during heavy memory contention. On 8 GB systems or RAM-constrained VMs, keep the default `100`.

To inspect active Slab memory allocated to directory and inode caches:

```bash
sudo slabtop -o
# or
cat /proc/sys/fs/dentry-state
```

To set `50`, create `/etc/sysctl.d/99-vfs-cache.conf`:

```ini
vm.vfs_cache_pressure = 50
```

Apply immediately:

```bash
sudo sysctl -p /etc/sysctl.d/99-vfs-cache.conf
```

---

### 2. Filesystem Mount Options & `/etc/fstab`

Reading file metadata updates access timestamps (`atime`) by default. Linux defaults to `relatime`, which limits access-time updates to once per day or when modified.

#### Consideration: `noatime` vs `relatime`
- **`relatime` (Default):** Compatible with POSIX-compliant software (e.g. `mutt`, mail servers, file archiving tools, or `tmpwatch`) that rely on accurate file access times.
- **`noatime` (Opt-in):** Disables access timestamp updates completely upon read. Reduces write cycles on SSDs/HDDs during bulk directory scans. Use if no application on your partition depends on `atime`.

#### Btrfs Options (`compress=zstd:1`)
- Use standard `compress=zstd:1` for fast, CPU-efficient compression on NVMe/SSD storage.
- Avoid `compress-force=zstd:1` as a global setting: `compress-force` bypasses Btrfs's heuristic check and spends CPU cycles attempting to compress non-compressible formats (MP4s, JPEGs, ZIPs, ISOs). Reserve `compress-force` only for specific, measured uncompressed datasets.

#### Extended Commit Intervals (`commit=N`)
- **Default (5s / 30s):** Flushes filesystem metadata to disk regularly.
- **Extended (`commit=60` or `commit=120`):** Batches metadata flushes to reduce IOPS during bursty write operations.
- **Trade-off:** Expands the recovery window in the event of an abrupt power loss or system crash (up to $N$ seconds of recent metadata writes may be lost, though filesystem structure integrity is preserved). Use only if accepting this crash-recovery trade-off is intentional.

#### Example Reference `/etc/fstab` Template

```ini
# /etc/fstab: static file system information.

# EFI Boot Partition
UUID=XXXX-XXXX                              /boot/efi               vfat    defaults,noatime,umask=0077                                 0       2

# Btrfs System & Home Subvolumes
UUID=xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx   /                       btrfs   subvol=/@,defaults,noatime,compress=zstd:1                  0       0
UUID=xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx   /home                   btrfs   subvol=/@home,defaults,noatime,compress=zstd:1              0       0
UUID=xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx   /var/cache              btrfs   subvol=/@cache,defaults,noatime,compress=zstd:1             0       0
UUID=xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx   /var/log                btrfs   subvol=/@log,defaults,noatime,compress=zstd:1              0       0

# RAM Temporary Storage
tmpfs                                       /tmp                    tmpfs   defaults,noatime,mode=1777                                  0       0

# Ext4 Data Volume (e.g. secondary drive)
UUID=yyyyyyyy-yyyy-yyyy-yyyy-yyyyyyyyyyyy   /mnt/data               ext4    defaults,noatime                                            0       2
```

---

### 3. Inspecting & Configuring I/O Schedulers

An **I/O Scheduler** controls how the kernel sequences and prioritizes block-layer read and write requests sent to physical storage devices.

#### Checking Active Device Schedulers
Inspect what scheduler a block device is currently using:

```bash
cat /sys/block/nvme0n1/queue/scheduler
# or
cat /sys/block/sda/queue/scheduler
```
*(The option enclosed in brackets `[...]` is active)*

#### General Heuristics
- **NVMe SSDs (`none`):** Modern NVMe devices handle tens of thousands of parallel hardware queues. Software reordering in the kernel adds unnecessary CPU overhead. Setting `none` passes requests directly to hardware.
- **SATA SSDs (`mq-deadline` or `none`):** Single-queue SATA devices benefit from `mq-deadline` to prevent read starvation under heavy write loads.
- **Rotational HDDs (`bfq`):** Mechanical HDDs suffer high seek latency (~10ms per seek). `bfq` (Budget Fair Queueing) assigns time budgets so interactive applications remain responsive during heavy background indexing.

To inspect all block devices across your system, run:

```bash
make perf-audit
```

#### Optional Udev Rules (`/etc/udev/rules.d/60-ioschedulers.rules`)

If your distribution does not automatically assign optimal schedulers by drive type, you can define custom udev rules:

```ini
# NVMe SSDs
ACTION=="add|change", KERNEL=="nvme[0-n]*", ATTR{queue/scheduler}="none"

# SATA SSDs (non-rotational)
ACTION=="add|change", KERNEL=="sd[a-z]", ATTR{queue/rotational}=="0", ATTR{queue/scheduler}="mq-deadline"

# Mechanical HDDs (rotational)
ACTION=="add|change", KERNEL=="sd[a-z]", ATTR{queue/rotational}=="1", ATTR{queue/scheduler}="bfq"
```

Apply immediately:

```bash
sudo udevadm control --reload-rules && sudo udevadm trigger
```

---

## License

Licensed under either of:

- Apache License, Version 2.0 ([LICENSE-APACHE](LICENSE-APACHE) or http://www.apache.org/licenses/LICENSE-2.0)
- MIT License ([LICENSE-MIT](LICENSE-MIT) or http://opensource.org/licenses/MIT)
