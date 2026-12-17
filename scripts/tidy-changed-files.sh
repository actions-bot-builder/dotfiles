#!/usr/bin/env bash
# clang-tidy or Clazy over the C++ files one change touched.
#
# The whole tree takes too long to analyse on every push, and a full run mostly
# repeats findings the previous one already reported. This script narrows the
# analysis to the files in the diff, so a new warning appears in the job that
# introduced it.
#
# Usage: scripts/tidy-changed-files.sh <build-dir> [base-ref]
# Set CPP_ANALYZER=clazy-standalone to run Clazy instead of clang-tidy.
#
# `<build-dir>` must hold a compile_commands.json for this tree (the lint job
# configures one without compiling). `base-ref` defaults to the merge base with
# origin/main; a push without a base falls back to the parent commit.
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
build_dir="${1:-}"
base_ref="${2:-}"
analyzer="${CPP_ANALYZER:-clang-tidy}"

if [ -z "${build_dir}" ]; then
  echo "usage: $0 <build-dir> [base-ref]" >&2
  exit 2
fi
if [ ! -f "${build_dir}/compile_commands.json" ]; then
  echo "error: ${build_dir}/compile_commands.json is missing; configure the tree first" >&2
  exit 2
fi
if ! command -v "${analyzer}" >/dev/null 2>&1; then
  echo "error: ${analyzer} is required" >&2
  exit 2
fi

if [ -z "${base_ref}" ]; then
  if git rev-parse --verify --quiet "origin/main" >/dev/null; then
    base_ref="origin/main"
  else
    base_ref="HEAD~1"
  fi
fi

compiled_files="$(python3 - "${build_dir}/compile_commands.json" <<'PY'
import json
import sys
from pathlib import Path

database = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
for entry in database:
    source = Path(entry["file"])
    if not source.is_absolute():
        source = Path(entry["directory"]) / source
    print(source.resolve())
PY
)"

files=()
while IFS= read -r file; do
  [ -n "${file}" ] || continue
  [ -f "${file}" ] || continue
  resolved_file="$(realpath "${file}")"
  if grep -Fxq "${resolved_file}" <<<"${compiled_files}"; then
    files+=("${resolved_file}")
  fi
done < <(
  {
    git diff --name-only --diff-filter=ACMR "${base_ref}"
    git diff --cached --name-only --diff-filter=ACMR "${base_ref}"
    git ls-files --others --exclude-standard
  } 2>/dev/null |
    sort -u |
    grep -E '\.(cpp|cc|cxx|h|hpp|hxx)$' |
    grep -vE '(^|/)mymedia/src/gen/' || true
)

if [ "${#files[@]}" -eq 0 ]; then
  echo "No changed C++ files with compile commands against ${base_ref}."
  echo "Set TIDY_BASE_REF=HEAD~1 to analyze the latest commit."
  exit 0
fi

# Configure-only CMake trees have no generated moc includes yet. Generate Qt's
# autogen outputs for just the targets containing changed files; do not build
# their library dependencies merely to run a source analyzer.
mapfile -t autogen_infos < <(
  python3 - "${build_dir}/compile_commands.json" "${files[@]}" <<'PY'
import json
import re
import sys
from pathlib import Path

database = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
changed = {Path(name).resolve() for name in sys.argv[2:]}
infos = set()
for entry in database:
    source = Path(entry["file"])
    if not source.is_absolute():
        source = Path(entry["directory"]) / source
    if source.resolve() not in changed:
        continue
    output = entry.get("output")
    if not output:
        continue
    object_file = Path(output)
    if not object_file.is_absolute():
        object_file = Path(entry["directory"]) / object_file
    match = re.search(r"^(.*)/CMakeFiles/([^/]+)\.dir/", object_file.as_posix())
    if not match:
        continue
    info_dir = Path(match.group(1)) / "CMakeFiles"
    info = info_dir / f"{match.group(2)}_autogen.dir" / "AutogenInfo.json"
    if info.is_file():
        infos.add(str(info))

for info in sorted(infos):
    print(info)
PY
)

if [ "${#autogen_infos[@]}" -gt 0 ]; then
  build_type="$(sed -n 's/^CMAKE_BUILD_TYPE:STRING=//p' "${build_dir}/CMakeCache.txt" | head -n 1)"
  build_type="${build_type:-Release}"
  for info in "${autogen_infos[@]}"; do
    python3 "${script_dir}/tidy_autogen_info.py" "${info}"
    cmake -E cmake_autogen "${info}" "${build_type}"
  done
fi

echo "Running ${analyzer} on ${#files[@]} changed file(s) (base ${base_ref})"
header_filter="$(python3 - "${files[@]}" <<'PY'
import re
import subprocess
import sys
from pathlib import Path

repo = Path(subprocess.check_output(
    ["git", "rev-parse", "--show-toplevel"], text=True
).strip())
roots = set()
for name in sys.argv[1:]:
    parts = Path(name).resolve().relative_to(repo).parts
    if len(parts) < 2 or parts[0] != "apps":
        continue
    depth = 3 if len(parts) > 2 and parts[1] == "libs" else 2
    roots.add(str(repo.joinpath(*parts[:depth])) + "/")

if roots:
    print("^(" + "|".join(re.escape(root) for root in sorted(roots)) + ")")
else:
    print(r"^$")
PY
  )"

if [ "${analyzer}" = "clazy-standalone" ]; then
  "${analyzer}" "-checks=${CLAZY_CHECKS:-level0,level1,old-style-connect}" \
    -p "${build_dir}" "--header-filter=${header_filter}" "${files[@]}"
else
  "${analyzer}" -p "${build_dir}" --quiet "--header-filter=${header_filter}" \
    "${files[@]}"
fi
