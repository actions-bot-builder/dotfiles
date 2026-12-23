#!/usr/bin/env bash
set -euo pipefail

# The upstream installer pins an exact release tag through SAFEC_VERSION.
# Existing installations are left untouched; the pin applies to new installs.
readonly installer_url="https://raw.githubusercontent.com/safe-c-project/safe-c/main/clang/utils/safe-c/install.sh"
install_home="${SAFEC_HOME:-$HOME/.safe-c}"
bin_dir="${SAFEC_BIN:-$HOME/.local/bin}"
version="${SAFEC_VERSION:-safe-c-v0.5.10}"

# Do not reinstall over an existing compiler on a normal developer setup.
# CI uses a fresh SAFEC_HOME, so it always receives the version pinned above.
if [[ -x "$install_home/bin/safec++" ]]; then
  echo "Safe C++ already exists at $install_home; leaving it unchanged"
  exit 0
fi
if [[ -z "${SAFEC_HOME:-}" && -z "${SAFEC_BIN:-}" ]] &&
   existing_compiler=$(command -v safec++ 2>/dev/null); then
  echo "Safe C++ is already available at $existing_compiler; leaving it unchanged"
  exit 0
fi

temporary_dir=$(mktemp -d)
trap 'rm -rf "$temporary_dir"' EXIT

curl --proto '=https' --tlsv1.2 -fsSL "$installer_url" \
  -o "$temporary_dir/install.sh"
SAFEC_VERSION="$version" \
  SAFEC_HOME="$install_home" \
  SAFEC_BIN="$bin_dir" \
  sh "$temporary_dir/install.sh"
