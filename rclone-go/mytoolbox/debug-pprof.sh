#!/usr/bin/env bash
set -euo pipefail

PPROF_PORT="${MYTOOLBOX_PPROF_PORT:-6060}"
PPROF_HOST="${MYTOOLBOX_PPROF_HOST:-127.0.0.1}"
BASE_URL="http://${PPROF_HOST}:${PPROF_PORT}"
CPU_SECONDS=10
MODE="all"

usage() {
	cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Queries live Go runtime profiling (pprof) and systemd cgroup metrics for mytoolbox.

Options:
  --cpu-seconds <N>   Duration of CPU profiling in seconds (default: 10)
  --heap              Only show in-use heap space
  --alloc             Only show cumulative allocated space (churn)
  --cpu               Only show CPU sampling profile
  --goroutines        Only show active goroutine stacks
  --port <PORT>       Override pprof port (default: 6060)
  --help              Show this help message
EOF
	exit 0
}

while [[ $# -gt 0 ]]; do
	case "$1" in
	--cpu-seconds)
		CPU_SECONDS="$2"
		shift 2
		;;
	--heap)
		MODE="heap"
		shift
		;;
	--alloc)
		MODE="alloc"
		shift
		;;
	--cpu)
		MODE="cpu"
		shift
		;;
	--goroutines)
		MODE="goroutines"
		shift
		;;
	--port)
		PPROF_PORT="$2"
		BASE_URL="http://${PPROF_HOST}:${PPROF_PORT}"
		shift 2
		;;
	--help | -h)
		usage
		;;
	*)
		echo "Unknown option: $1" >&2
		usage
		;;
	esac
done

C_BOLD='\033[1m'
C_CYAN='\033[36m'
C_GREEN='\033[32m'
C_YELLOW='\033[33m'
C_RED='\033[31m'
C_RESET='\033[0m'

header() {
	echo -e "\n${C_BOLD}${C_CYAN}=== $1 ===${C_RESET}"
}

for cmd in curl go; do
	if ! command -v "$cmd" &>/dev/null; then
		echo -e "${C_RED}Error: '$cmd' is required but not installed.${C_RESET}" >&2
		exit 1
	fi
done

if ! curl -s --connect-timeout 1.5 "${BASE_URL}/debug/pprof/" >/dev/null; then
	echo -e "${C_RED}Error: Could not connect to mytoolbox pprof at ${BASE_URL}${C_RESET}" >&2
	echo "Check if mytoolbox is running: systemctl --user status mytoolbox.service" >&2
	exit 1
fi

TMP_DIR="$(mktemp -d /tmp/mytoolbox-debug.XXXXXX)"
trap 'rm -rf "$TMP_DIR"' EXIT

if [[ "$MODE" == "all" || "$MODE" == "heap" || "$MODE" == "alloc" ]]; then
	header "Process & Systemd Cgroup Memory Overview"
	PID="$(pgrep -x mytoolbox | head -n 1 || true)"
	if [[ -n "$PID" ]]; then
		echo "PID: $PID"
		if [[ -f "/proc/$PID/status" ]]; then
			grep -E '^(VmRSS|RssAnon|RssFile|VmSize|VmSwap|Threads):' "/proc/$PID/status" | sed 's/^/  /' || true
		fi
	fi

	if systemctl --user is-active mytoolbox.service &>/dev/null; then
		echo "systemd cgroup metrics:"
		systemctl --user show mytoolbox.service \
			--property=MemoryCurrent,MemoryPeak,MemorySwapCurrent,MemorySwapPeak,CPUUsageNSec |
			while IFS='=' read -r k v; do
				if [[ "$k" == *"Memory"* && "$v" =~ ^[0-9]+$ ]]; then
					v_human=$(numfmt --to=iec-i --suffix=B "$v" 2>/dev/null || echo "$v bytes")
					printf "  %-18s: %s (%s)\n" "$k" "$v_human" "$v"
				elif [[ "$k" == "CPUUsageNSec" && "$v" =~ ^[0-9]+$ ]]; then
					secs=$((v / 1000000000))
					printf "  %-18s: %ds (%s ns)\n" "$k" "$secs" "$v"
				else
					printf "  %-18s: %s\n" "$k" "$v"
				fi
			done
	fi
fi

# Fetch heap profile once (it contains both inuse and alloc metrics)
if [[ "$MODE" == "all" || "$MODE" == "heap" || "$MODE" == "alloc" ]]; then
	curl -fsSL "${BASE_URL}/debug/pprof/heap" >"$TMP_DIR/heap.pb.gz"
fi

# --- 1. In-Use Space (Current Heap) ---
if [[ "$MODE" == "all" || "$MODE" == "heap" ]]; then
	header "1. In-Use Heap Memory (Live Objects Currently Retained)"
	go tool pprof -top -sample_index=inuse_space "$TMP_DIR/heap.pb.gz"
fi

# --- 2. Lifetime Allocation Churn (Total Allocated Memory) ---
if [[ "$MODE" == "all" || "$MODE" == "alloc" ]]; then
	header "2. Cumulative Allocation Churn (Total Space Allocated Since Process Start)"
	echo -e "${C_YELLOW}Shows functions generating the garbage collection churn and memory spikes:${C_RESET}"
	go tool pprof -top -sample_index=alloc_space "$TMP_DIR/heap.pb.gz"
fi

# --- 3. CPU Profile ---
if [[ "$MODE" == "all" || "$MODE" == "cpu" ]]; then
	header "3. CPU Sampling Profile (${CPU_SECONDS}s sample)"
	echo "Collecting ${CPU_SECONDS} seconds of CPU samples..."
	curl -fsSL "${BASE_URL}/debug/pprof/profile?seconds=${CPU_SECONDS}" >"$TMP_DIR/cpu.pb.gz"
	go tool pprof -top "$TMP_DIR/cpu.pb.gz"
fi

# --- 4. Goroutines ---
if [[ "$MODE" == "all" || "$MODE" == "goroutines" ]]; then
	header "4. Active Goroutines Stack Count"
	curl -fsSL "${BASE_URL}/debug/pprof/goroutine" >"$TMP_DIR/goroutine.pb.gz"
	go tool pprof -top "$TMP_DIR/goroutine.pb.gz"
fi

echo -e "\n${C_GREEN}✓ Profile complete.${C_RESET}\n"
