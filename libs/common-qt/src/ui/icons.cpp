#include "common-qt/icons.h"

#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QPointF>

/// Must live outside every namespace: Q_INIT_RESOURCE declares the generated
/// initializer in the global namespace, and the resource object of a static
/// library is only pulled out of the archive when this reference exists.
static bool initCustomIconsResource() {
  Q_INIT_RESOURCE(custom_icons);
  return true;
}

namespace CommonUi::Icons {

QPixmap recolorPixmap(const QPixmap &source, const QColor &ink) {
  if (source.isNull() || !ink.isValid()) {
    return source;
  }
  QPixmap tinted(source.size());
  tinted.setDevicePixelRatio(source.devicePixelRatio());
  tinted.fill(Qt::transparent);
  QPainter painter(&tinted);
  painter.drawPixmap(0, 0, source);
  painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
  painter.fillRect(tinted.rect(), ink);
  return tinted;
}

/// The desktop theme draws a symbolic icon as a nearly-black glyph (Qt's SVG
/// loader ignores the colour-scheme `currentColor`). Re-inking it with the
/// theme's text role keeps a monochrome icon visible on the dark surfaces and
/// lets it follow a palette change.
QIcon recolored(const QIcon &source, const QColor &ink) {
  if (source.isNull() || !ink.isValid()) {
    return source;
  }

  QList<QSize> sizes = source.availableSizes();
  if (sizes.isEmpty()) {
    // An SVG resource has no fixed sizes: give it the layout sizes the suite
    // actually asks for so it is not a single upscaled bitmap.
    sizes = {QSize(16, 16), QSize(22, 22), QSize(24, 24), QSize(32, 32), QSize(48, 48)};
  }

  QIcon result;
  for (const QSize &size : sizes) {
    // Both scale factors so a HiDPI screen gets a crisp glyph instead of a
    // 1x bitmap stretched by the compositor.
    for (const qreal dpr : {1.0, 2.0}) {
      const QPixmap sourcePixmap = source.pixmap(size, dpr);
      if (sourcePixmap.isNull()) {
        continue;
      }
      result.addPixmap(recolorPixmap(sourcePixmap, ink));
    }
  }
  return result;
}

namespace {

// Registered at load time, not on first fallback: the resource must exist even
// on a desktop whose theme provides every icon.
[[maybe_unused]] const bool kCustomIconsResourceInitialized = initCustomIconsResource();

/// Bundled SVG fallback, re-inked so it is legible whatever the palette is.
QIcon resourceIcon(const char *name) {
  const QIcon bundled(QStringLiteral(":/icons/%1").arg(QLatin1String(name)));
  return recolored(bundled, themeColor(ColorRole::PrimaryText));
}

/// The suite's own glyph first -- the category pills and settings buttons are
/// designed around @icons -- then the desktop theme, then the style icon.
QIcon bundledOrTheme(const char *resource, const QStringList &names,
                     QStyle::StandardPixmap fallback) {
  const QIcon bundled = resourceIcon(resource);
  if (!bundled.isNull()) {
    return bundled;
  }
  return themeIcon(names, fallback);
}

/// Desktop theme first -- it follows the Plasma colour scheme, scales with DPI
/// and costs no binary size -- then the bundled glyph, then the style icon.
QIcon themeOrResource(const QStringList &names, QStyle::StandardPixmap fallback,
                      const char *resource) {
  for (const QString &name : names) {
    const QIcon icon = QIcon::fromTheme(name);
    if (!icon.isNull()) {
      return icon;
    }
  }
  if (resource) {
    const QIcon bundled = resourceIcon(resource);
    if (!bundled.isNull()) {
      return bundled;
    }
  }
  return themeIcon(names, fallback);
}

/// A monochrome theme icon, preferred over the coloured variant when the user
/// asked for a black/white glyph (e.g. the calendar button).
QIcon symbolicThemeIcon(const QStringList &names) {
  for (const QString &name : names) {
    const QIcon icon = QIcon::fromTheme(name);
    if (!icon.isNull()) {
      return recolored(icon, themeColor(ColorRole::PrimaryText));
    }
  }
  return {};
}

}
QIcon themeIcon(const QStringList &names, QStyle::StandardPixmap fallback) {
  for (const QString &name : names) {
    const QIcon icon = QIcon::fromTheme(name);
    if (!icon.isNull()) {
      return icon;
    }
  }
  if (QApplication *app = qApp) {
    return app->style()->standardIcon(fallback);
  }
  return {};
}

QIcon themeIcon(const QStringList &names, const QIcon &fallback) {
  for (const QString &name : names) {
    const QIcon icon = QIcon::fromTheme(name);
    if (!icon.isNull()) {
      return icon;
    }
  }
  return fallback;
}

QIcon openFolder() {
  const QIcon icon =
      themeIcon({QStringLiteral("folder-open"), QStringLiteral("document-open-folder")},
                QStyle::SP_DirOpenIcon);
  return recolored(icon, themeColor(ColorRole::PrimaryText));
}

QIcon settings() {
  return bundledOrTheme("settings-symbolic.svg",
                        {QStringLiteral("settings-configure"), QStringLiteral("preferences-system"),
                         QStringLiteral("configure")},
                        QStyle::SP_FileDialogDetailedView);
}

QIcon refresh() {
  return themeIcon({QStringLiteral("view-refresh")}, QStyle::SP_BrowserReload);
}

QIcon fastIndex() {
  return themeIcon({QStringLiteral("folder-sync"), QStringLiteral("view-refresh")},
                   QStyle::SP_BrowserReload);
}

QIcon pin() {
  return themeIcon({QStringLiteral("pin"), QStringLiteral("window-pin")},
                   QStyle::SP_FileDialogListView);
}

QIcon play() {
  return themeIcon({QStringLiteral("media-playback-start")}, QStyle::SP_MediaPlay);
}

QIcon remove() {
  return themeIcon({QStringLiteral("edit-delete"), QStringLiteral("window-close")},
                   QStyle::SP_TrashIcon);
}

QIcon trash() {
  // Symbolic first so the glyph is monochrome; a button with a coloured fill
  // re-inks it through recolorButtonIcon().
  const QIcon symbolic = symbolicThemeIcon(
      {QStringLiteral("user-trash-symbolic"), QStringLiteral("edit-delete-symbolic")});
  if (!symbolic.isNull()) {
    return symbolic;
  }
  return themeOrResource({QStringLiteral("user-trash"), QStringLiteral("edit-delete")},
                         QStyle::SP_TrashIcon, "trash-symbolic.svg");
}

QIcon calendar() {
  const QIcon symbolic = symbolicThemeIcon(
      {QStringLiteral("x-office-calendar-symbolic"), QStringLiteral("view-calendar-symbolic")});
  if (!symbolic.isNull()) {
    return symbolic;
  }
  // Breeze's calendar is coloured; the bundled monochrome glyph keeps the
  // button black/white when the theme has no symbolic variant (as it does not
  // on many Breeze versions).
  const QIcon bundled = resourceIcon("calendar-symbolic.svg");
  if (!bundled.isNull()) {
    return bundled;
  }
  return themeIcon({QStringLiteral("x-office-calendar"), QStringLiteral("view-calendar")},
                   QStyle::SP_FileDialogContentsView);
}

QIcon video() {
  return bundledOrTheme(
      "video-symbolic.svg",
      {QStringLiteral("video-x-generic"), QStringLiteral("applications-multimedia")},
      QStyle::SP_MediaPlay);
}

QIcon book() {
  return bundledOrTheme(
      "book-symbolic.svg",
      {QStringLiteral("x-office-document"), QStringLiteral("application-epub+zip")},
      QStyle::SP_FileIcon);
}

QIcon manga() {
  return bundledOrTheme(
      "book-symbolic.svg",
      {QStringLiteral("application-epub+zip"), QStringLiteral("x-office-document")},
      QStyle::SP_FileIcon);
}

QIcon game() {
  return bundledOrTheme("game-symbolic.svg", {QStringLiteral("applications-games")},
                        QStyle::SP_DesktopIcon);
}

QIcon web() {
  return themeIcon({QStringLiteral("internet-web-browser")}, QStyle::SP_ComputerIcon);
}

QIcon link() {
  const QIcon symbolic = symbolicThemeIcon(
      {QStringLiteral("insert-link-symbolic"), QStringLiteral("emblem-symbolic-link")});
  if (!symbolic.isNull()) {
    return symbolic;
  }
  return themeIcon({QStringLiteral("insert-link"), QStringLiteral("link")},
                   QStyle::SP_FileLinkIcon);
}

QIcon shuffle() {
  return bundledOrTheme(
      "fluent_arrow_shuffle.svg",
      {QStringLiteral("media-playlist-shuffle"), QStringLiteral("media-playlist-shuffle-symbolic")},
      QStyle::SP_BrowserReload);
}

QIcon shuffleOff() {
  return bundledOrTheme(
      "fluent_arrow_shuffle_off.svg",
      {QStringLiteral("media-playlist-shuffle"), QStringLiteral("media-playlist-shuffle-symbolic")},
      QStyle::SP_BrowserReload);
}

QIcon plus() {
  const QIcon symbolic =
      symbolicThemeIcon({QStringLiteral("list-add-symbolic"), QStringLiteral("list-add"),
                         QStringLiteral("plus"), QStringLiteral("add")});
  if (!symbolic.isNull()) {
    return symbolic;
  }

  // No icon theme entry: draw the glyph so an "add" button still offers one
  // instead of falling back to a standard pixmap that is not a plus.
  constexpr int kSide = 16;
  constexpr qreal kInset = 3.0;
  QPixmap pixmap(kSide, kSide);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(themeColor(ColorRole::PrimaryText), 2.0, Qt::SolidLine, Qt::RoundCap));
  const qreal center = kSide / 2.0;
  painter.drawLine(QPointF(center, kInset), QPointF(center, kSide - kInset));
  painter.drawLine(QPointF(kInset, center), QPointF(kSide - kInset, center));
  painter.end();
  return QIcon(pixmap);
}

}
