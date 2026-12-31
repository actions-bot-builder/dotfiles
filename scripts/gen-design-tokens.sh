#!/usr/bin/env bash
# Validate DTCG 2025.10 design tokens & contracts against the JSON schemas,
# resolve references, and generate C++, QML, Python, Rust, Slint, web, Zed, Winc, KDE, and Chrome outputs.
#
#   gen-design-tokens.sh           validate and write updated outputs
#   gen-design-tokens.sh --check   validate and fail if any output is stale
set -euo pipefail

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
apps_dir=$(dirname -- "$script_dir")
tokens_dir="$apps_dir/libs/design-tokens"

mode_flags=()
for arg in "$@"; do
    case "$arg" in
        --check)
            mode_flags+=(--check)
            ;;
        --validate-only)
            mode_flags+=(--validate-only)
            ;;
        *)
            printf 'usage: %s [--check|--validate-only]\n' "$(basename "$0")" >&2
            exit 2
            ;;
    esac
done

cd "$tokens_dir"
exec go run ./cmd/designtokens "${mode_flags[@]}"
