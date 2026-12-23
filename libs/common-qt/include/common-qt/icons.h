#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QStringList>
#include <QStyle>

namespace CommonUi::Icons {

/// Re-inks a monochrome pixmap with `ink`, keeping its antialiased alpha.
/// Returns `source` unchanged when either input is null/invalid.
QPixmap recolorPixmap(const QPixmap &source, const QColor &ink);

/// Re-inks a monochrome icon in every size the icon offers (or the layout
/// sizes for an SVG resource). Multi-colour artwork is not preserved; callers
/// use this for symbolic glyphs.
QIcon recolored(const QIcon &source, const QColor &ink);

/// Resolves icons from the active theme, then falls back to a style standard
/// icon when no requested name is available.

QIcon themeIcon(const QStringList &names, QStyle::StandardPixmap fallback);

/// Same lookup with an icon fallback: for chains whose last resort is not a
/// standard pixmap (a bundled or app icon). Empty when nothing matches.
QIcon themeIcon(const QStringList &names, const QIcon &fallback = {});

/// Icons shared by the native apps.
QIcon openFolder();
QIcon settings();
QIcon refresh();
QIcon fastIndex();
QIcon pin();
QIcon play();
QIcon remove();
QIcon trash();
QIcon calendar();
QIcon video();
QIcon book();
QIcon manga();
QIcon game();
QIcon web();
QIcon link();
/// Shuffle mode is on (arrows crossing) or off (crossed out).
QIcon shuffle();
QIcon shuffleOff();
/// A symbolic plus, for "add" buttons (the tab bar's new-tab affordance, a
/// list's add action). Re-inked to the theme's text colour so it stays legible
/// on dark surfaces; drawn fallback when the icon theme has no `list-add`.
QIcon plus();

}
