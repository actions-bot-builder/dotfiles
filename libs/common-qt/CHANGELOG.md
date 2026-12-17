# Changelog

All notable changes to CommonUI are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

Releases are cut automatically as `v0.0.<run number>` (see
`.github/workflows/release.yml`): while the API is still settling, every release
is a patch of `0.0`, and a change that breaks a consumer is called out under
"Changed" or "Removed" rather than hidden behind a major bump.

## [Unreleased]

## [0.0.1] - 2026-12-06

Initial standalone package baseline.

### Added

- CMake package `CommonQt` with the `CommonQt::Core`, `CommonQt::UI`,
  `CommonQt::Code`, `CommonQt::Media` targets and the `CommonQt::CommonQt`
  umbrella; installed headers under `include/common-qt`.
- The shared style: `qcommonuistyle` Qt style plugin plus the property contract
  (`variant`, `smallButton`, `commonUiValidation`, `segmentPosition`,
  `segmentToggleColor`, `splitter*`) and `setInstanceColors()` for data colours.
- Widgets: search line edit and inline completer, debouncer, toast/notification
  helpers, media previews and thumbnails, code view.
- PySide6 bindings (`commonui`) built with Shiboken6, with generated type stubs
  and `commonui.prepare_plugin_path()` so Python and C++ render identically.
- Verified suite: 59 CTest suites, hermetic, headless, with pixel snapshots for
  the painted controls.

### Fixed

- Common message and confirmation dialogs use the shared client chrome directly,
  avoiding a second Plasma title bar around a nested message box.

[Unreleased]: https://github.com/actions-bot-builder/dotfiles/compare/common-qt-v0.0.1...HEAD
[0.0.1]: https://github.com/actions-bot-builder/dotfiles/releases/tag/common-qt-v0.0.1
