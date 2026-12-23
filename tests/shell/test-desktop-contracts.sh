#!/usr/bin/env bash
# Validate application launcher metadata from this self-contained app tree.
set -euo pipefail

APP_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
desktop_files=()
while IFS= read -r -d '' desktop; do
	desktop_files+=("$desktop")
done < <(find "$APP_ROOT" -type f -name '*.desktop' ! -name metadata.desktop \
	-not -path '*/build/*' -not -path '*/cmake-build/*' -print0)

if ((${#desktop_files[@]} == 0)); then
	printf 'FAIL: no application desktop entries found under %s\n' "$APP_ROOT" >&2
	exit 1
fi

for desktop in "${desktop_files[@]}"; do
	for key in Name Type Exec; do
		if ! grep -q "^${key}=" "$desktop"; then
			printf 'FAIL: %s is missing required key %s=\n' "$desktop" "$key" >&2
			exit 1
		fi
	done
	type="$(sed -n 's/^Type=//p' "$desktop" | head -n 1)"
	if [[ "$type" != Application ]]; then
		printf 'FAIL: %s must have Type=Application (got %s)\n' "$desktop" "$type" >&2
		exit 1
	fi
	exec_cmd="$(sed -n 's/^Exec=//p' "$desktop" | head -n 1 | awk '{print $1}')"
	if [[ -z "$exec_cmd" ]]; then
		printf 'FAIL: %s has an empty Exec command\n' "$desktop" >&2
		exit 1
	fi
done

printf 'Validated %d application desktop entries.\n' "${#desktop_files[@]}"
