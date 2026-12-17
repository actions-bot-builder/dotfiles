#!/usr/bin/env bash
set -euo pipefail

guard_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if (($# == 0)); then
  echo "cxx-compile-guard: expected a compiler command" >&2
  exit 2
fi

if ! command -v flock >/dev/null 2>&1; then
  echo "cxx-compile-guard: util-linux flock is required to limit C++ build memory" >&2
  exit 127
fi

# A compiler was reported at 24 GiB PSS. Keep an individual compiler below
# 4 GiB of virtual memory so it fails at the compiler boundary instead of
# consuming desktop memory until the kernel kills unrelated processes. The
# repository's measured heaviest translation unit used just under 1 GiB PSS;
# ccache and its compiler child inherit this limit.
max_virtual_memory_mb="${DOTFILES_CXX_MAX_VIRTUAL_MEMORY_MB:-4096}"
case "$max_virtual_memory_mb" in
  ''|*[!0-9]*|0)
    echo "cxx-compile-guard: DOTFILES_CXX_MAX_VIRTUAL_MEMORY_MB must be a positive integer" >&2
    exit 2
    ;;
esac
max_virtual_memory_mb=$((10#$max_virtual_memory_mb))
if ((max_virtual_memory_mb > 4096)); then
  echo "cxx-compile-guard: virtual-memory limit must not exceed 4096 MiB" >&2
  exit 2
fi
requested_limit_kb=$((max_virtual_memory_mb * 1024))
inherited_limit_kb="$(ulimit -v)"
if [[ "$inherited_limit_kb" == "unlimited" ]] ||
   ((inherited_limit_kb > requested_limit_kb)); then
  ulimit -v "$requested_limit_kb"
fi

# Mark the compiler -- and the cc1plus, assembler and ccache children below it,
# which inherit this -- as the kernel's preferred OOM victim. oom_score_adj 1000
# outranks every ordinary desktop process, so a memory spike kills the build
# instead of the terminal, the browser or the session that started it. Raising
# the value needs no privilege; lowering it does, so a value already at or above
# the target is left alone and a rejected write is not an error.
oom_score_adj="${DOTFILES_CXX_OOM_SCORE_ADJ:-1000}"
case "$oom_score_adj" in
  ''|*[!0-9]*)
    echo "cxx-compile-guard: DOTFILES_CXX_OOM_SCORE_ADJ must be an integer 0-1000" >&2
    exit 2
    ;;
esac
oom_score_adj=$((10#$oom_score_adj))
if ((oom_score_adj > 1000)); then
  echo "cxx-compile-guard: DOTFILES_CXX_OOM_SCORE_ADJ must be at most 1000" >&2
  exit 2
fi
if [[ -w /proc/self/oom_score_adj ]]; then
  current_oom_score_adj="$(cat /proc/self/oom_score_adj 2>/dev/null || true)"
  if [[ "$current_oom_score_adj" != "$oom_score_adj" ]]; then
    printf '%s' "$oom_score_adj" >/proc/self/oom_score_adj 2>/dev/null || true
  fi
fi

# Share a bounded number of compiler slots across app trees. This lets one
# build use the whole memory budget without allowing several independent builds
# to multiply their local Ninja/Make job counts.
#
# The slot count is the one the memory budget buys (build-memory-budget.sh).
# BUILD_JOBS is what the Makefiles export, so make and a direct `cmake --build`
# agree; without an export the same script sizes it from the live memory, which
# keeps an IDE build inside the budget too.
max_compile_jobs="${DOTFILES_CXX_MAX_COMPILE_JOBS:-}"
if [[ -z "$max_compile_jobs" ]]; then
  max_compile_jobs="$(bash "$guard_dir/build-memory-budget.sh" --jobs 2>/dev/null || true)"
  if [[ -z "$max_compile_jobs" ]]; then
    max_compile_jobs=2
  fi
fi
case "$max_compile_jobs" in
  ''|*[!0-9]*|0)
    echo "cxx-compile-guard: DOTFILES_CXX_MAX_COMPILE_JOBS must be a positive integer" >&2
    exit 2
    ;;
esac
max_compile_jobs=$((10#$max_compile_jobs))
if ((max_compile_jobs < 1)); then
  echo "cxx-compile-guard: compile slot count must be positive" >&2
  exit 2
fi
# More concurrent compilers than CPUs only adds address space, never throughput.
# The job count is already capped by the core count upstream; this keeps a
# hand-typed DOTFILES_CXX_MAX_COMPILE_JOBS from doing something silly.
cores="$(nproc 2>/dev/null || true)"
if [[ "$cores" =~ ^[0-9]+$ ]] && ((cores > 0 && max_compile_jobs > cores)); then
  max_compile_jobs=$cores
fi

# Keep the lock path stable across app trees and agent shells. New launchers
# share the unsuffixed lock so they can coexist in multiple slots; this also
# keeps them from overlapping an older launcher that holds the same lock
# exclusively. Slot files are never removed while compiles may be waiting.
lock_prefix="${DOTFILES_CXX_COMPILE_LOCK_FILE:-/tmp/dotfiles-cxx-compile-${UID}.lock}"
while true; do
  exec {legacy_lock_fd}>>"$lock_prefix"
  if ! flock --shared --nonblock "$legacy_lock_fd"; then
    exec {legacy_lock_fd}>&-
    sleep 0.05
    continue
  fi
  for ((slot = 0; slot < max_compile_jobs; ++slot)); do
    exec {lock_fd}>>"${lock_prefix}.${slot}"
    if flock --exclusive --nonblock "$lock_fd"; then
      if "$@"; then
        status=0
      else
        status=$?
      fi
      exec {lock_fd}>&-
      exec {legacy_lock_fd}>&-
      exit "$status"
    fi
    exec {lock_fd}>&-
  done
  exec {legacy_lock_fd}>&-
  sleep 0.05
done
