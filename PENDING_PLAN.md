# Pending plan: CI-built CommonUI SDK package

## User goal

Stop compiling the CommonUI SDK on the user's machine during installer updates.
Build and smoke-test the SDK package in GitHub Actions, publish it with the SDK
source release, and have installer self-update download and verify that package.
Only release apps that actually ship SDK-dependent Plasma widget bundles should
receive SDK dependency/version cascades. The user also asked whether C++ apps
use the SDK: most link CommonQt statically; the installed SDK is used by QML
widgets and Python tooling.

## Changes already made

- `.github/workflows/release.yml`
  - Release planning checks whether the SDK tag has a package asset with a
    GitHub SHA-256 digest.
  - If absent, the workflow smoke-tests, builds `commonui-sdk` in an Arch
    `base-devel` container, installs/probes it, uploads the package artifact,
    and publishes it as a GitHub Release asset.
  - The app-release `publish` job now waits for SDK package publication when
    needed, avoiding app releases becoming installable before their SDK asset.
  - Review the `runuser`/`bash -c` argument passing and `makepkg --config`
    handling in the SDK package build step.
- `installer/commonui_installer/self_update.py`
  - Replaced local SDK compilation with GitHub Release asset lookup/download,
    digest verification, and `pacman -U` install.
  - Installer package itself is still packaged locally with `makepkg`; it
    copies Python/resources and does not compile the CommonUI SDK.
  - Progress says “Packaging installer update…” now.
  - Prerequisite bootstrap no longer checks/installs GCC, G++, or `make` just
    to package the installer; it uses `makepkg`, `fakeroot`, and `git` as needed.
- `commonui-sdk/PKGBUILD`
  - Version is now 0.0.8.
  - SDK package records minimum Qt/PySide/KDE runtime versions from the CI
    build and constrains Python to the same minor version.
- `release-components.json`, `commonui-sdk/VERSION`, `musicplayer/VERSION`
  - Added SDK dependency edges for MusicPlayer and MyToolbox, and ran the
    version cascade: SDK 0.0.8, MusicPlayer 0.0.11, MyToolbox 0.0.15.
  - Other app releases were not bumped.
- `installer/README.md`, `commonui-sdk/README.md`,
  `release-build-dependencies.json`, `docs/build-dependencies.md`,
  `scripts/check_commonui_sdk.py`, and existing installer/release workflow
  tests were updated to reflect prebuilt package behavior.
- No changes have been committed.

## Compatibility approach

The current recipe uses public Qt APIs for the SDK plugins by setting
`COMMON_QT_USE_PRIVATE_WAYLAND_API=OFF`, records minimum Qt/KF6 package versions
from the CI build, and restricts Python, PySide6, and Shiboken6 to compatible
minor ABI ranges. If pacman rejects a host stack, installer self-update reports
`make install-commonui-sdk` as the local-build path. The exact runtime library
set still needs confirmation against the built SDK package; the CI builder
installs `qt6-multimedia`, while the existing package `depends` list does not.

## Remaining work

1. Confirm the SDK package's runtime `depends` list covers every shared library
   used by its installed Qt plugins, especially whether `qt6-multimedia` is
   required at runtime.
2. Review release workflow job conditions and package publication ordering,
   especially behavior for already-existing tags, draft releases, missing
   assets, and stale main revisions.
3. Ensure release workflow test assertions cover `publish` waiting for SDK
   package publication, if appropriate.
4. Rerun static checks after any edits:
   - `python3 -m py_compile installer/commonui_installer/self_update.py installer/tests/test_self_update.py tests/python/test_release_workflow.py`
   - `bash -n commonui-sdk/PKGBUILD`
   - YAML parse of `.github/workflows/release.yml`
   - `python3 scripts/app_build.py check-version-files`
   - `python3 scripts/gen-release-automation.py --check`
   - `git diff --check`
5. Do not claim the actual package build works until GitHub Actions runs it; no
   SDK package build was run in this session.
6. Final response should explain that SDK C++ compilation moves to CI, while
   the installer still does a small local Arch package packaging step for its
   Python files. Explain only MusicPlayer/MyToolbox get version cascades because
   their releases contain SDK-dependent widget bundles.

## Relevant files to read first

- `.github/workflows/release.yml`
- `commonui-sdk/PKGBUILD`
- `commonui-sdk/README.md`
- `installer/commonui_installer/self_update.py`
- `installer/PKGBUILD`
- `installer/README.md`
- `installer/tests/test_self_update.py`
- `tests/python/test_release_workflow.py`
- `release-components.json`
- `scripts/app_build.py` (`cascade_version_bump`, `stage_plasmoid_bundle`)
- `scripts/check_commonui_sdk.py`
- `Makefile` (`install-commonui-sdk`)

## Checks already run successfully

- Python syntax compilation for the changed Python implementation and test
  files.
- `bash -n commonui-sdk/PKGBUILD`.
- YAML parse for `.github/workflows/release.yml`.
- `python3 scripts/app_build.py check-version-files`.
- `python3 scripts/gen-release-automation.py --check`.
- `git diff --check`.
- `PYTHONPATH=installer python3 -m unittest discover -s installer/tests -p 'test_self_update.py' -v`
  (23 passed).
- `PYTHONPATH=installer python3 -m pytest -q tests/python/test_release_workflow.py`
  (52 passed).

No native SDK package build was run.
