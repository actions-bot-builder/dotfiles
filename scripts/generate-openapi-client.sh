#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCRIPT_FILE="$SCRIPT_DIR/$(basename "${BASH_SOURCE[0]}")"
POSTPROCESSOR="$SCRIPT_DIR/postprocess_openapi_client.py"
APPS_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

SPEC_FILE="$APPS_ROOT/watchlistd/openapi.yaml"
OUTPUT_DIR="$APPS_ROOT/mymedia/src/gen"
HASH_FILE="$OUTPUT_DIR/.generation_hash"

cd "$APPS_ROOT"

if [ ! -f "$SPEC_FILE" ]; then
	echo "Error: OpenAPI spec not found at $SPEC_FILE" >&2
	exit 1
fi

hash_cmd() {
	if command -v sha256sum >/dev/null 2>&1; then
		sha256sum | awk '{print $1}'
	elif command -v shasum >/dev/null 2>&1; then
		shasum -a 256 | awk '{print $1}'
	elif command -v md5sum >/dev/null 2>&1; then
		md5sum | awk '{print $1}'
	else
		cksum | awk '{print $1}'
	fi
}

CURRENT_HASH=$(cat "$SPEC_FILE" "$SCRIPT_FILE" "$POSTPROCESSOR" \
	"$APPS_ROOT/openapitools.json" | hash_cmd)

if [ "${OPENAPI_FORCE_GENERATE:-0}" != "1" ] && [ -f "$HASH_FILE" ] &&
	[ "$(cat "$HASH_FILE")" = "$CURRENT_HASH" ] && [ -f "$OUTPUT_DIR/client/OAIDefaultApi.h" ]; then
	exit 0
fi

if ! command -v yq >/dev/null 2>&1; then
	echo "Error: yq is required to prepare the OpenAPI client spec." >&2
	echo "Install mikefarah/yq with: go install github.com/mikefarah/yq/v4@latest" >&2
	exit 1
fi

if ! command -v java >/dev/null 2>&1; then
	echo "Error: Java is required by openapi-generator-cli." >&2
	exit 1
fi

if command -v openapi-generator-cli >/dev/null 2>&1; then
	GENERATOR=(openapi-generator-cli)
elif command -v npx >/dev/null 2>&1; then
	GENERATOR=(npx --yes @openapitools/openapi-generator-cli@2.44.0)
else
	echo "Error: openapi-generator-cli is required." >&2
	echo "Install it with: npm install -g @openapitools/openapi-generator-cli" >&2
	exit 1
fi

echo "=== Generating Qt OpenAPI client from $(basename "$SPEC_FILE") ==="
CLIENT_SPEC=$(mktemp "${TMPDIR:-/tmp}/watchlist-openapi-cpp-client.XXXXXX.yaml")
trap 'rm -f "$CLIENT_SPEC"' EXIT
# The Qt generator skips binary multipart models but still references their
# missing headers from OAIDefaultApi. Keep multipart documented in the source
# contract and omit only that upload variant from the generated Qt client.
yq 'del(.paths."/api/torrents".post.requestBody.content."multipart/form-data")' \
	"$SPEC_FILE" >"$CLIENT_SPEC"
"${GENERATOR[@]}" generate -g cpp-qt-client -i "$CLIENT_SPEC" -o "$OUTPUT_DIR" --skip-validate-spec

# The generator leaves a few scalar defaults uninitialized and emits a
# CMake minimum below this repository's floor. Keep these template workarounds
# explicit, tested and fail-fast rather than silently drifting with sed.
python3 "$POSTPROCESSOR" "$OUTPUT_DIR/client"

mkdir -p "$(dirname "$HASH_FILE")"
echo "$CURRENT_HASH" >"$HASH_FILE"
touch "$OUTPUT_DIR/client/OAIDefaultApi.h"
