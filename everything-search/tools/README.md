# Performance tools

This directory contains checks and benchmarks for Everything Search.

Run the commands in this file from the parent `everything-search/` directory.

There are two separate performance workflows:

1. Criterion benchmarks measure application code paths, such as matching, recent-file scanning, and HDD-index operations.
2. fio storage benchmarks measure one selected physical drive and filesystem.

Do not use fio storage results to decide whether a Rust code change is faster. Do not use Criterion results to decide whether one drive is faster than another.

## First-time setup

On Arch Linux or CachyOS:

```bash
make perf-setup
make perf-audit
```

`make perf-setup` installs fio and the command-line tools used by the storage scripts.

`make perf-audit` is read-only. It reports mounted filesystems, block devices, active I/O schedulers, trim-timer status, the HDD-index timer, and the configured HDD-index SQLite database.

An audit warning that `hdd_index_path` is unset is normal when HDD indexing is not configured.

## Naming

These names look similar but serve different purposes:

| Name | Meaning |
|---|---|
| `ctime_walker` | Cargo Criterion benchmark target |
| `matching` | Cargo Criterion benchmark target |
| `hdd_index` | Cargo Criterion benchmark target |
| `hdd_index_path` | Per-host JSON configuration property (`<hostname>_config.json`) |
| `hdd_index.db` | SQLite index database filename |

Do not rename `hdd_index_path`.

Example host configuration (`<hostname>_config.json`):

```json
{
  "hdd_index_path": "/home/user/.local/share/everything-search"
}
```

The database should normally be stored on SSD or NVMe storage, rather than on the HDD being indexed.

## Quick verification

Run this after ordinary code or tooling changes:

```bash
make fmt-check
make lint
make test
make bench
```

The default Criterion run is deliberately short:

- 10 samples
- 1 second of warm-up
- 1 second of measurement per benchmark

This is intended as a local smoke test, not as a final performance conclusion.

## Criterion workflow

Criterion baselines are local-machine data stored in the Cargo target directory's
`criterion/` subdirectory (`$(TARGET_DIR)/criterion` in the Makefile). The default
Make target tree is the RAM build tree,
`/tmp/ram-build/$USER-dotfiles/everything-search/target`; `RAM_BUILD=0` uses
`target/` instead. Do not commit Criterion output.

### Create a baseline

Remove incomplete output from an interrupted run:

```bash
make clean
```

Create the baseline from the `main` commit:

```bash
git switch main
git pull --ff-only
make test
make bench-baseline
```

### Compare a change

Make one focused code change, then run:

```bash
make test
make bench-compare
```

The default regression limit is 15 percent:

```bash
make bench-compare PERF_REGRESSION_LIMIT=15
```

For a longer comparison, use identical arguments for the baseline and comparison:

```bash
make bench-baseline \
  CRITERION_ARGS="--sample-size 20 --warm-up-time 3 --measurement-time 5"

# Make the code change.

make bench-compare \
  CRITERION_ARGS="--sample-size 20 --warm-up-time 3 --measurement-time 5"
```

Available benchmark targets are:

```text
ctime_walker
matching
hdd_index
```

## Storage workflow

The storage benchmark writes one temporary fio data file and removes it when the script exits, fails, or is interrupted. It requires `CONFIRM_WRITE=1`.

Never benchmark `/`, `$HOME`, a source directory, or a directory containing important files.

Create a directory on the filesystem to measure:

```bash
mkdir -p /mnt/example-volume/benchmark/everything-search
findmnt -T /mnt/example-volume/benchmark/everything-search
```

The default writes a 128 MiB temporary file and runs each workload for five seconds:

```bash
make bench-storage \
  PERF_TARGET=/mnt/example-volume/benchmark/everything-search \
  CONFIRM_WRITE=1
```

This validates that the tool works. It is not a serious drive comparison.

Use a larger file and duration for an actual before/after storage comparison:

```bash
make bench-storage \
  PERF_TARGET=/mnt/example-volume/benchmark/everything-search \
  PERF_SIZE_MIB=1024 \
  PERF_SECONDS=30 \
  CONFIRM_WRITE=1
```

The benchmark runs:

```text
sequential-read
random-read
random-write
mixed-70r-30w
```

Results are saved under:

```text
~/.local/state/everything-search/perf/<UTC timestamp>/
```

Each run includes raw fio JSON, `environment.txt`, and `summary.tsv`.

Only compare storage runs with the same physical drive, filesystem, mount options, I/O scheduler, kernel, fio version, data-file size, runtime, workload definition, machine load, and thermal state.

## Storage change cycle

Use this process for one storage-related configuration change:

```bash
make perf-audit | tee audit-before.txt

make bench-storage \
  PERF_TARGET=/mnt/example-volume/benchmark/everything-search \
  PERF_SIZE_MIB=1024 \
  PERF_SECONDS=30 \
  CONFIRM_WRITE=1

# Apply one reversible configuration change.

make perf-audit | tee audit-after.txt

make bench-storage \
  PERF_TARGET=/mnt/example-volume/benchmark/everything-search \
  PERF_SIZE_MIB=1024 \
  PERF_SECONDS=30 \
  CONFIRM_WRITE=1
```

Repeat each storage test at least twice.

## CI policy

GitHub-hosted CI is appropriate for compilation, tests, tool checks, and Criterion smoke tests. It is not appropriate for enforced timing regressions because hosted runners are shared and noisy.

Normal GitHub-hosted CI should run:

```bash
make fmt-check
make lint
make test
make bench
```

It should not run:

```bash
make bench-baseline
make bench-compare
make bench-storage
```

Use a dedicated, idle self-hosted runner for enforced Criterion regression checks. It should use stable hardware, fixed power settings, a pinned Rust toolchain, and identical Criterion arguments for baseline and comparison.

Never run `make bench-storage` in CI unless the runner has a dedicated disposable benchmark volume and explicitly sets both `PERF_TARGET` and `CONFIRM_WRITE=1`.
