#!/usr/bin/env bash
# Bundle the shared music library and the route-independent Discovery view.
#
# The canonical source is userscripts/libs/watchers-music.js. The custom app
# loads it as a manifest subfile; the extension is a single file, so the library
# is spliced between the markers below along with the Discovery app sources.
# apps/watchers/tests/spotify_libs_test.cjs checks the generated copies.
set -euo pipefail

spotify_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
apps_root="$(cd -- "$spotify_dir/../.." && pwd)"
library="$apps_root/userscripts/libs/watchers-music.js"
app_dir="$spotify_dir/CustomApps/watchers-discovery"
app_copy="$app_dir/src/watchers-music.js"
extension="$spotify_dir/Extensions/watchers-sync.js"
start_marker="  // <watchers-music shared library>"
end_marker="  // </watchers-music shared library>"

[[ -f "$library" ]] || {
	printf 'error: shared library not found: %s\n' "$library" >&2
	exit 1
}
[[ -f "$extension" ]] || {
	printf 'error: extension not found: %s\n' "$extension" >&2
	exit 1
}
discovery_start="  // <watchers-discovery bundle>"
discovery_end="  // </watchers-discovery bundle>"
for marker in "$start_marker" "$end_marker" "$discovery_start" "$discovery_end"; do
	grep -Fxq -- "$marker" "$extension" || {
		printf 'error: %s is missing %s\n' "$extension" "$marker" >&2
		exit 1
	}
done

mkdir -p -- "$(dirname -- "$app_copy")"
if cmp -s -- "$library" "$app_copy"; then
	printf '  custom app copy: unchanged\n'
else
	cp -- "$library" "$app_copy"
	printf '  custom app copy: updated\n'
fi

for icon_name in icon.svg icon-active.svg; do
	src="$spotify_dir/$icon_name"
	dst="$app_dir/$icon_name"
	if [[ -f "$src" ]]; then
		if cmp -s -- "$src" "$dst"; then
			printf '  custom app %s: unchanged\n' "$icon_name"
		else
			cp -- "$src" "$dst"
			printf '  custom app %s: updated\n' "$icon_name"
		fi
	fi
done

temporary="$(mktemp)"
discovery="$(mktemp)"
trap 'rm -f -- "$temporary" "$discovery"' EXIT
node - "$app_dir" >"$discovery" <<'JS'
const fs = require("node:fs");
const path = require("node:path");
const app = process.argv[2];
const read = file => fs.readFileSync(path.join(app, file), "utf8");
const iconSvg = (read("icon.svg") || "").trim();
console.log("  const discoveryIcon = " + JSON.stringify(iconSvg) + ";");
console.log("  const discoveryStyle = [");
for (const line of read("style.css").split("\n")) console.log("    " + JSON.stringify(line) + ",");
console.log('  ].join("\\n");');
console.log("  function createDiscoveryView(Spicetify) {");
for (const file of ["src/api.js", "index.js"]) {
  for (const line of read(file).trimEnd().split("\n")) console.log(line ? "    " + line : "");
  console.log();
}
console.log("    return render;\n  }");
JS

awk -v lib="$library" -v start="$start_marker" -v end="$end_marker" \
	-v discovery="$discovery" -v app_start="$discovery_start" -v app_end="$discovery_end" '
	$0 == start || $0 == app_start {
		print
		input = $0 == start ? lib : discovery
		while ((getline line < input) > 0) print line
		close(input)
		skip = 1
		next
	}
	$0 == end || $0 == app_end { print; skip = 0; next }
	skip { next }
	{ print }
' "$extension" >"$temporary"

if cmp -s -- "$temporary" "$extension"; then
	printf '  extension bundle: unchanged\n'
else
	cat -- "$temporary" >"$extension"
	chmod 0644 -- "$extension"
	printf '  extension bundle: updated\n'
fi
