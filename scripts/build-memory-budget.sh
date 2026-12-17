#!/usr/bin/env bash
# Memory budget for native builds, and the compile-job count that fits in it.
#
# The budget is what every concurrent build may use together: half of physical
# RAM or 14 GiB, whichever is lower, and never more than the kernel reports
# available right now.
#
# One implementation, two callers, so their numbers cannot disagree:
#   * apps/make/ram-build.mk asks for --budget-mb and --jobs and uses them for
#     BUILD_JOBS, the Ninja job count, the machine-wide compiler-slot count and
#     the build slice's MemoryMax.
#   * apps/scripts/cxx-compile-guard.sh asks for --jobs when no slot count was
#     exported, so a direct `cmake --build` (an IDE, a bare cmake, a second
#     checkout) is bounded the same way as `make`.
#
# A job count per core is what exhausts RAM on a 16-32 thread machine; the
# budget is what turns the same machine into a bounded number of compilers.
#
# Usage: build-memory-budget.sh [--budget-mb] [--jobs] [--describe]
#
# Knobs (environment, all optional):
#   BUILD_RAM_BUDGET_MB       pinned budget in MB; skips the calculation
#   BUILD_RAM_BUDGET_PERCENT  share of physical RAM (default 50)
#   BUILD_RAM_BUDGET_MAX_MB   ceiling on the budget (default 14336 = 14 GiB)
#   BUILD_JOB_MEM_MB          memory reserved per compile job (default 1024;
#                             the heaviest measured cc1plus peaked at 995 MiB)
#   BUILD_RESERVE_MB          headroom for linkers, make and build output
#                             (default 2048)
#   BUILD_JOB_MAX             ceiling on the job count (default: nproc)
#   MEM_TOTAL_MB, MEM_AVAILABLE_MB  replace the /proc/meminfo readings; 0 means
#                             "unreadable". Only tests set these.
set -euo pipefail

usage() {
	cat <<'EOF'
Usage: build-memory-budget.sh [--budget-mb] [--jobs] [--describe]

  --budget-mb   print the build memory budget in MiB
  --jobs        print the number of parallel compile jobs that fit in it
  --describe    print every input and both results as key=value lines
EOF
}

die() {
	printf 'build-memory-budget: %s\n' "$*" >&2
	exit 2
}

require_positive_int() { # <knob name> <value>
	if ! [[ "$2" =~ ^[0-9]+$ ]] || ((10#$2 < 1)); then
		die "$1 must be a positive integer (got '$2')"
	fi
}

percent="${BUILD_RAM_BUDGET_PERCENT:-50}"
max_mb="${BUILD_RAM_BUDGET_MAX_MB:-14336}"
pinned_mb="${BUILD_RAM_BUDGET_MB:-}"
job_mem_mb="${BUILD_JOB_MEM_MB:-1024}"
reserve_mb="${BUILD_RESERVE_MB:-2048}"
job_max="${BUILD_JOB_MAX:-}"
mem_total_override="${MEM_TOTAL_MB:-}"
mem_available_override="${MEM_AVAILABLE_MB:-}"

require_positive_int BUILD_RAM_BUDGET_PERCENT "$percent"
if ((10#$percent > 100)); then
	die "BUILD_RAM_BUDGET_PERCENT must be at most 100 (got '$percent')"
fi
require_positive_int BUILD_RAM_BUDGET_MAX_MB "$max_mb"
require_positive_int BUILD_JOB_MEM_MB "$job_mem_mb"
require_positive_int BUILD_RESERVE_MB "$reserve_mb"
if [[ -n "$pinned_mb" ]]; then
	require_positive_int BUILD_RAM_BUDGET_MB "$pinned_mb"
fi

meminfo_mb() { # <meminfo field> <override value>
	local override="$2" value
	if [[ -n "$override" ]]; then
		[[ "$override" =~ ^[0-9]+$ ]] ||
			die "$1 override must be an integer (got '$override')"
		printf '%s\n' "$((10#$override))"
		return 0
	fi
	value="$(awk -v field="$1:" '$1 == field { printf "%d", $2 / 1024; exit }' /proc/meminfo 2>/dev/null || true)"
	if ! [[ "$value" =~ ^[0-9]+$ ]]; then
		value=0
	fi
	printf '%s\n' "$value"
}

compute_budget_mb() {
	local total available budget
	if [[ -n "$pinned_mb" ]]; then
		printf '%s\n' "$((10#$pinned_mb))"
		return 0
	fi
	total="$(meminfo_mb MemTotal "$mem_total_override")"
	available="$(meminfo_mb MemAvailable "$mem_available_override")"
	if ((total > 0)); then
		budget=$((total * 10#$percent / 100))
	else
		budget=$((10#$max_mb))
	fi
	if ((budget > 10#$max_mb)); then
		budget=$((10#$max_mb))
	fi
	# MemAvailable already subtracts active memory, so a busier desktop claims
	# less of the budget instead of pushing the machine into reclaim.
	if ((available > 0 && available < budget)); then
		budget=$available
	fi
	if ((budget < 1)); then
		budget=1
	fi
	printf '%s\n' "$budget"
}

detect_cores() {
	local cores
	if [[ -n "$job_max" ]]; then
		require_positive_int BUILD_JOB_MAX "$job_max"
		printf '%s\n' "$((10#$job_max))"
		return 0
	fi
	cores="$(nproc 2>/dev/null || true)"
	if ! [[ "$cores" =~ ^[0-9]+$ ]] || ((cores < 1)); then
		cores=4
	fi
	printf '%s\n' "$cores"
}

compute_jobs() {
	local budget jobs cores
	budget="$(compute_budget_mb)"
	cores="$(detect_cores)"
	jobs=$(((budget - 10#$reserve_mb) / (10#$job_mem_mb)))
	if ((jobs > cores)); then
		jobs=$cores
	fi
	if ((jobs < 1)); then
		jobs=1
	fi
	printf '%s\n' "$jobs"
}

describe() {
	printf 'mem_total_mb=%s\n' "$(meminfo_mb MemTotal "$mem_total_override")"
	printf 'mem_available_mb=%s\n' "$(meminfo_mb MemAvailable "$mem_available_override")"
	printf 'budget_percent=%s\n' "$percent"
	printf 'budget_max_mb=%s\n' "$max_mb"
	printf 'job_mem_mb=%s\n' "$job_mem_mb"
	printf 'reserve_mb=%s\n' "$reserve_mb"
	printf 'cores=%s\n' "$(detect_cores)"
	printf 'budget_mb=%s\n' "$(compute_budget_mb)"
	printf 'jobs=%s\n' "$(compute_jobs)"
}

case "${1:---describe}" in
--budget-mb) compute_budget_mb ;;
--jobs) compute_jobs ;;
--describe) describe ;;
-h | --help)
	usage
	;;
*)
	usage >&2
	exit 2
	;;
esac
