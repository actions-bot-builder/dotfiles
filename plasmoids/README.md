# Plasma widgets

Application-owned widgets live beside their app, such as
`musicplayer/plasmoids/` and `rclone-go/plasmoids/`. Standalone packages live
here and are linked by `make install-plasmoids` through the same guarded setup
script. `common-ui` links to `libs/common-qt-qml/CommonUi` for widgets that can
load that module directly.

Event Calendar is a package copied from the maintained ALikesToCode fork, with
a package-local CommonUI theme for generated design tokens. See its
[`README.md`](org.kde.plasma.eventcalendarfork/README.md) for attribution,
dependencies, and update instructions.
