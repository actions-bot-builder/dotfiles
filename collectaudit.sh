#!/usr/bin/env bash
set -euo pipefail

if [[ ! -f release-components.json ]]; then
	echo "Run this script from the repository root (release-components.json not found)." >&2
	exit 1
fi

declare -A SEEN=()

# Pre-seed files already provided so they are not echoed again.
for already in \
	".github/common-qt-lsan.supp" \
	".github/docker/common-qt/Dockerfile.ci" \
	".github/docker/common-qt/Dockerfile.source" \
	".github/workflows/api-sanity.yml" \
	".github/workflows/common-qt-ci.yml" \
	".github/workflows/common-qt-image.yml" \
	".github/workflows/release.yml" \
	"Makefile" \
	"AGENTS.md" \
	"docs/repo-map.tsv" \
	"libs/common-qt/API.md" \
	"installer-rs/PKGBUILD" \
	"installer-rs/README.md" \
	"installer-rs/Cargo.toml" \
	"installer-rs/Makefile" \
	"installer-rs/build.rs" \
	"installer-rs/install_payload.py" \
	"installer-rs/systemd/commonui-installer.service" \
	"installer-rs/src/completions.rs" \
	"installer-rs/src/config.rs" \
	"installer-rs/src/daemon.rs" \
	"installer-rs/src/desktop.rs" \
	"installer-rs/src/github.rs" \
	"installer-rs/src/installer.rs" \
	"installer-rs/src/ipc.rs" \
	"installer-rs/src/lib.rs" \
	"installer-rs/src/logging.rs" \
	"installer-rs/src/login_check.rs" \
	"installer-rs/src/main.rs" \
	"installer-rs/src/manifest.rs" \
	"installer-rs/src/notify.rs" \
	"installer-rs/src/plasmoids.rs" \
	"installer-rs/src/self_update.rs" \
	"installer-rs/src/systemd.rs" \
	"installer-rs/tests/desktop_and_sync_gate.rs" \
	"installer-rs/tests/release_model.rs" \
	"installer-rs/tests/self_update.rs"; do
	SEEN["$already"]=1
done

is_binary() {
	python3 - "$1" <<'PY'
import sys
with open(sys.argv[1], "rb") as f:
    chunk = f.read(8192)
sys.exit(0 if b"\0" in chunk else 1)
PY
}

emit_file() {
	local f="${1#./}"
	[[ -n "$f" ]] || return 0
	if [[ -n "${SEEN["$f"]+x}" ]]; then
		return 0
	fi
	if [[ -L "$f" ]]; then
		SEEN["$f"]=1
		printf '>>>> %s (symlink -> %s)\n' "$f" "$(readlink "$f")"
		return 0
	fi
	if [[ ! -f "$f" ]]; then
		return 0
	fi
	SEEN["$f"]=1
	if is_binary "$f"; then
		printf '>>>> %s [skipped binary]\n' "$f"
		return 0
	fi
	printf '>>>> %s\n' "$f"
	cat "$f"
	if [[ -s "$f" && -n "$(tail -c1 "$f")" ]]; then
		printf '\n'
	fi
}

# 1. Core release, build, packaging, symlink, and update pipeline
EXPLICIT_FILES=(
	"release-components.json"
	"scripts/app_build.py"
	"scripts/app_layout.py"
	"scripts/app_release.py"
	"scripts/app_release_status.py"
	"scripts/app-update.sh"
	"scripts/setup_symlinks.py"
	"scripts/collect_snapshot_artifacts.py"
	"scripts/package-commonui-source.sh"
	"scripts/contract-revision.sh"
	"scripts/git-tree-id.sh"
	"scripts/build-memory-budget.sh"
	"scripts/clean-ram.sh"
	"scripts/ram-build-reaper.sh"
	"scripts/setup-ram-build-mounts.sh"
	"scripts/install-commonqt-python-bindings.sh"
	"scripts/prepare-commonqt-bindings-python.sh"
	"scripts/license-notices-go.py"
	"scripts/license-notices-node.py"
	"scripts/license-notices-rust.py"
	"commonui-sdk/PKGBUILD"
	"commonui-sdk/VERSION"
	"commonui-sdk/README.md"
	"libs/common-qt/VERSION"
	"libs/common-qt/pyproject.toml"
	"libs/common-qt/scripts/release.sh"
	"libs/common-qt/scripts/check_version.py"
	"libs/common-qt/scripts/package_smoke.sh"
	"libs/common-qt/scripts/wheel_smoke.sh"
	"musicplayer/VERSION"
	"musicplayer/scripts/check_version.py"
	"watchers/scripts/bundle_userscripts.py"
	"style-debugger-rust/scripts/bundle_runtime.py"
	"kwin-plugins/thumbnailaside/install.sh"
	"kwin-plugins/thumbnailaside/upgrade.sh"
	"rclone-go/mytoolbox/install.sh"
	"watchers/spotify/install.sh"
	"soundboard/setup.sh"
	# Build glue
	"make/native-cpp-apps.mk"
	"make/ram-build.mk"
	"make/superbuild.mk"
	"make/ctest-selection.mk"
	"make/common-qt.mk"
	"make/musicplayer.mk"
	"make/refresh-desktop-database.sh"
	"CMakeLists.txt"
	"cmake/ProjectDefaults.cmake"
	"cmake/QtApp.cmake"
	"cmake/VersionStamp.cmake"
	"cmake/WriteVersionStamp.cmake"
	"LICENSES/about.toml"
	"docs/build-dependencies.md"
	# Systemd units
	"watchlistd/watchlistd.service"
	"watchers/watchers.service"
	"rclone-go/mytoolbox/mytoolbox.service"
	"everything-search/everything-search-hdd-indexer.service"
	"everything-search/everything-search-hdd-indexer.timer"
	# Existing versioning, migration, update, and XDG JSON storage helpers
	"libs/common-qt/include/common-qt/app_config.h"
	"libs/common-qt/include/common-qt/json_store.h"
	"libs/common-qt/src/core/json_store.cpp"
	"libs/common-qt/include/common-qt/app_ui_scale.h"
	"libs/common-qt/src/ui/app_ui_scale.cpp"
	"libs/common-qt/include/common-qt/session_journal.h"
	"libs/common-qt/src/core/session_journal.cpp"
	"libs/common-qt-qml/native/NativeJsonStore.cpp"
	"libs/common-qt-qml/native/NativeSettings.cpp"
	"libs/dotfiles-qt/include/dotfiles-qt/app_updater.h"
	"libs/dotfiles-qt/src/core/app_updater.cpp"
	"libs/dotfiles-qt/include/dotfiles-qt/contract_revision.h"
	"libs/dotfiles-qt/src/core/contract_revision.cpp"
	"libs/dotfiles-qt/include/dotfiles-qt/update_checker.h"
	"libs/dotfiles-qt/src/core/update_checker.cpp"
	# Release & install contract tests
	"tests/python/test_release_workflow.py"
	"tests/python/test_app_release_install_api.py"
	"tests/python/test_app_release_status.py"
	"tests/shell/test-install-binary.sh"
	"tests/shell/test-install-idempotency.sh"
	"tests/shell/test-app-update.sh"
	"tests/shell/test-desktop-contracts.sh"
	"tests/shell/test-desktop-database.sh"
)

for f in "${EXPLICIT_FILES[@]}"; do
	emit_file "$f"
done

# 2. All desktop entries and PKGBUILDs (tiny files, directly parsed by installer-rs/src/manifest.rs)
while IFS= read -r -d '' f; do
	emit_file "$f"
done < <(find . -maxdepth 4 \( -name '*.desktop' -o -name 'PKGBUILD' \) -not -path './.git/*' -print0 | sort -z)

# 3. Makefiles for every component declared in release-components.json
while IFS= read -r -d '' f; do
	emit_file "$f"
done < <(
	python3 - <<'PY'
import json, pathlib, sys
m = json.loads(pathlib.Path("release-components.json").read_text(encoding="utf-8"))
seen = set()
for c in m.get("components", []):
    p = pathlib.Path(c.get("path", ""))
    for cand in (p / "Makefile", p / "CMakeLists.txt"):
        if cand.is_file() and cand.as_posix() not in seen:
            seen.add(cand.as_posix())
            sys.stdout.buffer.write(cand.as_posix().encode("utf-8") + b"\0")
PY
)

# 4. Catch any other non-test callers of the release/installer metadata files
while IFS= read -r -d '' f; do
	emit_file "$f"
done < <(
	rg -l -0 \
		--glob '!**/tests/**' \
		--glob '!**/test_*.py' \
		--glob '!docs/**' \
		--glob '!*.md' \
		--glob '!*.lock' \
		--glob '!go.sum' \
		--glob '!pnpm-lock.yaml' \
		'release-components\.json|commonui-apps-launcher|installed\.json|plasmoid-fingerprints\.json|desktop-icons\.json|app_release\.py|app_build\.py|app_release_status\.py|BUILD_REVISION|commonui-ci-tests|X-CommonUI-Apps-Launcher' \
		. || true
)

# 5. Compact rg index (lines only) for versioning, forward-compat, migration, and dotfiles-sync rules
printf '>>>> __RG_INDEX_VERSIONING_AND_SYNC__\n'
rg -n --no-heading --sort path \
	--glob '!*.lock' --glob '!go.sum' --glob '!pnpm-lock.yaml' --glob '!docs/repo-map.tsv' \
	--glob '!**/schema.graphql' --glob '!**/testdata/**' --glob '!**/fixtures/**' \
	'schema_version|kDataRevision|data_revision|DataRevision|DOTFILES_SYNC_REPO|DisallowUnknownFields|unknown.*field|unsupported.*(field|member)|future.?field|migrat(e|ion)|quarantine' \
	. || true

# 6. Compact rg index for app_release_plan test coverage names (avoid dumping 2900 LOC)
printf '>>>> __RG_INDEX_APP_RELEASE_PLAN_TESTS__\n'
rg -n '^def test_' tests/python/test_app_release_plan.py || true
