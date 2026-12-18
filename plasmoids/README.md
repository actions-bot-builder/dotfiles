# Plasma widgets

All Plasma widget packages live in this directory, regardless of which app
owns their behavior. `make install-plasmoids` and the CommonUI Apps Installer
link these packages through the guarded `scripts/setup_symlinks.py` installer.
The generated `common-ui` link points to `libs/common-qt-qml/CommonUi` for
packages that import the shared QML module. Keep app-specific contract tests
with the owning app.

The Event Calendar fork follows the maintained ALikesToCode Plasma 6 fork of
Zren's original widget. See its
[`README.md`](org.kde.plasma.eventcalendarfork/README.md) for attribution,
dependencies, and update instructions.
