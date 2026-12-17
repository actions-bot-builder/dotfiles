#include "track_icons.h"

#include <common-qt/icons.h>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QHash>
#include <QResource>
#include <QStyle>

static void initializeMusicPlayerResources() {
  Q_INIT_RESOURCE(playlist_icons);
}

namespace TrackIcons {

QIcon playlistIcon() {
  static const QIcon icon = [] {
    initializeMusicPlayerResources();
    return CommonUi::Icons::themeIcon(
        {QStringLiteral("view-media-playlist"), QStringLiteral("media-playlist-play")},
        QStyle::SP_FileDialogListView);
  }();
  return icon;
}

QIcon spotifyIcon() {
  static const QIcon icon = [] {
    initializeMusicPlayerResources();
    return QIcon(QStringLiteral(":/musicplayer/icons/spotify.svg"));
  }();
  return icon;
}

QPixmap playlistPixmap(int side, qreal dpr) {
  if (side <= 0 || dpr <= 0 ||
      !qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
    return {};
  }

  static QHash<int, QPixmap> cache;
  const int key = side * 10000 + qRound(dpr * 1000);
  if (const auto cached = cache.constFind(key); cached != cache.cend()) {
    return cached.value();
  }

  const QPixmap pixmap = playlistIcon().pixmap(QSize(side, side), dpr);
  if (cache.size() > 16) {
    cache.clear();
  }
  cache.insert(key, pixmap);
  return pixmap;
}

} // namespace TrackIcons
