# Plasma widgets

All Plasma widget packages live in this directory, regardless of which app
owns their behavior. `make install-plasmoids` and the CommonUI Apps Installer
link these packages through the guarded `scripts/setup_symlinks.py` installer.
For checkout development, the `common-ui` link points to
`libs/common-qt-qml/CommonUi`. Downloaded app widget bundles import the
`commonui-sdk` QML module installed on the host. Their installer checks the
bundle's required SDK version before replacing widgets. Keep app-specific
contract tests with the owning app.

Plasma keeps loaded widget QML in memory while it is running. After editing a
widget in the linked checkout, run `make install-plasmoids` to refresh links and
restart the active Plasma shell so the changed QML is loaded.

The Event Calendar fork follows the maintained ALikesToCode Plasma 6 fork of
Zren's original widget. See its
[`README.md`](org.kde.plasma.eventcalendarfork/README.md) for attribution,
dependencies, and update instructions.
