#!/usr/bin/env bash
# Builds the distributable CommonUI source archive and rejects personal paths
# or credentials before the archive is written.
set -euo pipefail

version="${VERSION:-0.0.1}"
output_dir="${1:-$(pwd)/dist}"
app_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo_dir="$app_root"
source_dir="$app_root/libs/common-qt"
stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT

archive_root="commonui-$version"
mkdir -p "$output_dir" "$stage/$archive_root"

tar -C "$source_dir" \
    --exclude='./.cache' \
    --exclude='./Testing' \
    --exclude='./dist' \
    --exclude='./build' \
    --exclude='./compile_commands.json' \
    --exclude='./package-smoke/build*' \
    --exclude='./bindings/__pycache__' \
    --exclude='./Makefile' \
    -cf - . | tar -C "$stage/$archive_root" -xf -

# Personal identifiers, private checkout paths, and credentials have no reason
# to be in a published source package. Derive the local identifiers at run time
# so this repository tool never stores them. Generic fixture home paths are
# allowed; the local user's actual home is not.
personal_fixed=()
for value in \
    "$(git -C "$repo_dir" config user.name || true)" \
    "$(git -C "$repo_dir" config user.email || true)" \
    "${USER:-}" "${LOGNAME:-}" "${HOME:-}" \
    "$(hostname 2>/dev/null || true)" "$(hostname -s 2>/dev/null || true)"; do
    if [[ -n "$value" ]]; then
        personal_fixed+=(-e "$value")
    fi
done

credential_pattern='ssh-(rsa|ed25519)|BEGIN [A-Z ]*PRIVATE KEY|ghp_[A-Za-z0-9]{20,}|AKIA[0-9A-Z]{16}|[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.(com|net|org|io|dev|me|co|edu|gov|info|xyz|app|ai|cloud|systems|tech|email|name|tv|cc|biz|uk|de|fr|es|ca|au|jp|ru|ch|se|no|fi|nl|be|at|it|pt|pl|cz|gr|tr|in|br|mx|ar|cl|za|nz)\b'
scan_args=(--glob '!*.png' --glob '!*.ttf' --glob '!Atkinson-OFL.txt')
if { (( ${#personal_fixed[@]} > 0 )) &&
     rg -n -i -F "${scan_args[@]}" "${personal_fixed[@]}" "$stage/$archive_root"; } ||
   rg -n -i "${scan_args[@]}" -e "$credential_pattern" "$stage/$archive_root"; then
    echo "Refusing to package: personal data or credentials found:" >&2
    exit 1
fi

tar -C "$stage" -czf "$output_dir/$archive_root.tar.gz" "$archive_root"
echo "$output_dir/$archive_root.tar.gz"
