#!/usr/bin/env bash
set -euo pipefail

if [[ $# -eq 0 ]]; then
    echo "usage: run-isolated-cpp-test.sh <test executable> [args...]" >&2
    exit 2
fi

requested_sandbox_setting=
if [[ -n ${DOTFILES_TEST_TMPDIR:-} ]]; then
    requested_sandbox_setting=DOTFILES_TEST_TMPDIR
    sandbox_base=$DOTFILES_TEST_TMPDIR
elif [[ -n ${COMMON_QT_TEST_TMPDIR:-} ]]; then
    requested_sandbox_setting=COMMON_QT_TEST_TMPDIR
    sandbox_base=$COMMON_QT_TEST_TMPDIR
elif [[ -d /dev/shm && -w /dev/shm ]]; then
    sandbox_base=/dev/shm
elif [[ -d /tmp && -w /tmp ]]; then
    sandbox_base=/tmp
else
    echo "No writable test sandbox location (/dev/shm or /tmp)" >&2
    exit 2
fi

if [[ -n $requested_sandbox_setting ]] &&
    [[ ! -d $sandbox_base || ! -w $sandbox_base ]]; then
    echo "$requested_sandbox_setting must be an existing writable directory" >&2
    exit 2
fi

sandbox_base=$(cd -- "$sandbox_base" && pwd -P)
is_within() {
    local path=$1 parent=$2
    [[ -n $parent ]] || return 1
    parent=$(realpath -m -- "$parent")
    [[ $path == "$parent" || $path == "$parent/"* ]]
}
if is_within "$sandbox_base" "${HOME:-}"; then
    echo "${requested_sandbox_setting:-test sandbox} must not be inside HOME" >&2
    exit 2
fi
for xdg_var in XDG_CONFIG_HOME XDG_CACHE_HOME XDG_DATA_HOME XDG_STATE_HOME; do
    xdg_path=${!xdg_var:-}
    if is_within "$sandbox_base" "$xdg_path"; then
        echo "${requested_sandbox_setting:-test sandbox} must not be inside $xdg_var" >&2
        exit 2
    fi
done

sandbox=$(mktemp -d "${sandbox_base%/}/dotfiles-cpp-test.XXXXXXXX")
# Invoked indirectly by the EXIT trap.
# shellcheck disable=SC2329
cleanup() {
    rm -rf -- "$sandbox"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

mkdir -p "$sandbox"/{home,config,cache,data,state,runtime,tmp}
chmod 700 "$sandbox/runtime"

export HOME="$sandbox/home"
export XDG_CONFIG_HOME="$sandbox/config"
export XDG_CACHE_HOME="$sandbox/cache"
export XDG_DATA_HOME="$sandbox/data"
export XDG_STATE_HOME="$sandbox/state"
export XDG_RUNTIME_DIR="$sandbox/runtime"
export TMPDIR="$sandbox/tmp"
export TMP="$sandbox/tmp"
export TEMP="$sandbox/tmp"
export DOTFILES_TEST_TMPDIR="$sandbox"
export DOTFILES_TEST_SANDBOX_ROOT="$sandbox"
export DOTFILES_TEST_SANDBOX_ACTIVE=1
export COMMON_QT_TEST_TMPDIR="$sandbox"
export COMMON_QT_TEST_SANDBOX_ROOT="$sandbox"
export COMMON_QT_TEST_SANDBOX_ACTIVE=1

if "$@"; then
    exit 0
else
    status=$?
    exit "$status"
fi
