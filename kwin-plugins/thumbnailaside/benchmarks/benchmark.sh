#!/usr/bin/env bash
# Samples KWin CPU counters and process memory for manual thumbnail scenarios.
set -euo pipefail

duration_seconds="${1:-60}"
if [[ ! "$duration_seconds" =~ ^[1-9][0-9]*$ ]]; then
	echo "Usage: $0 [duration-seconds]" >&2
	exit 2
fi

pid="$(pidof -s kwin_wayland || true)"
if [[ -z "$pid" || ! -r "/proc/$pid/smaps_rollup" ]]; then
	echo "Could not find a readable kwin_wayland process." >&2
	exit 1
fi

if ! command -v pidstat >/dev/null 2>&1; then
	echo "pidstat is required (install sysstat)." >&2
	exit 1
fi

echo "KWin PID: $pid"
echo "Sample duration: ${duration_seconds}s per sampler"
echo "Run this separately for stock KWin and each pinned-window scenario."

echo
echo "=== Memory before sampling ==="
cat "/proc/$pid/smaps_rollup"

echo
echo "=== CPU and process memory (pidstat) ==="
pidstat -u -r -p "$pid" 1 "$duration_seconds"

if command -v perf >/dev/null 2>&1; then
	echo
	echo "=== Hardware counters (perf) ==="
	perf stat -p "$pid" \
		-e task-clock,cycles,instructions,context-switches,cache-misses \
		-- sleep "$duration_seconds"
else
	echo "perf is unavailable; skipping hardware counters."
fi

echo
echo "=== Memory after sampling ==="
if [[ -r "/proc/$pid/smaps_rollup" ]]; then
	cat "/proc/$pid/smaps_rollup"
else
	echo "KWin exited during sampling." >&2
	exit 1
fi
