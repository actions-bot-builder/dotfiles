#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd -- "${script_dir}/../../.." && pwd)"
output_root="${1:-${repo_root}/.build/desktop-memory}"
mkdir -p "${output_root}"
run_root="$(mktemp -d "${output_root%/}/run.XXXXXX")"
export RAM_BUILD_JOBS="${RAM_BUILD_JOBS:-4}"
export CARGO_BUILD_JOBS="${CARGO_BUILD_JOBS:-4}"
export CMAKE_GENERATOR=Ninja

apps=(musicplayer everything-search-gui cliphist-gui mymedia)
for kind in static shared; do
  shared_flag=OFF
  if [[ "${kind}" == shared ]]; then
    shared_flag=ON
  fi
  build_root="${run_root}/build/${kind}"
  export APPS_BUILD_ROOT="${build_root}"
  export SUPERBUILD_CONFIGURE_FLAGS="-DCOMMON_QT_EXPERIMENTAL_SHARED=${shared_flag} -DCMAKE_BUILD_RPATH_USE_ORIGIN=ON"

  for app in "${apps[@]}"; do
    make -C "${repo_root}" build APP="${app}" CPU=native
  done

  cmake_tree="${build_root}/native/cmake"
  stage="${run_root}/${kind}"
  mkdir -p "${stage}"
  cp --parents \
    "${cmake_tree}/musicplayer/musicplayer" \
    "${cmake_tree}/everything-search-gui/everything-search" \
    "${cmake_tree}/cliphist-gui/cliphist-gui" \
    "${cmake_tree}/mymedia/mymedia" \
    "${stage}"
  if [[ "${shared_flag}" == ON ]]; then
    cp -a --parents "${cmake_tree}"/libs/common-qt/libcommon-qt-*.so* "${stage}"
  fi
done

printf 'Builds and benchmark output are under %s\n' "${run_root}"
python3 "${script_dir}/desktop_memory.py" --runs 5 --solo \
  "${run_root}/static" "${run_root}/shared" | tee "${run_root}/memory.jsonl"
