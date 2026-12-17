#!/usr/bin/env bash
set -euo pipefail

fuzz_dir="${1:-}"
seconds="${FUZZ_SECONDS:-1}"
if [[ -z "${fuzz_dir}" || ! -d "${fuzz_dir}" ]]; then
  echo "usage: $0 <fuzzer-directory>" >&2
  exit 2
fi

targets=(
  text-file-codec
  ini-document
  chromium-bookmarks
  color-utils
  audio-format
  media-chapters
  model-search
  media-filename
)

for name in "${targets[@]}"; do
  binary="${fuzz_dir}/common-qt-fuzz-${name}"
  corpus="$(dirname "${BASH_SOURCE[0]}")/../fuzz/corpus/${name}"
  if [[ ! -x "${binary}" ]]; then
    echo "missing fuzzer executable: ${binary}" >&2
    exit 1
  fi
  if [[ ! -d "${corpus}" ]]; then
    echo "missing corpus directory: ${corpus}" >&2
    exit 1
  fi
  "${binary}" "-max_total_time=${seconds}" -max_len=65536 "${corpus}"
done
