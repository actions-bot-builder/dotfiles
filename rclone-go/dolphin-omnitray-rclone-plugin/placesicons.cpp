// SPDX-License-Identifier: GPL-3.0-or-later
#include "placesicons.h"

#include "overlaymatcher.h"

#include <KBookmark>
#include <QByteArray>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRectF>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include <utility>

namespace {
const auto OriginalIcon = QStringLiteral("OmniTrayOriginalIcon");
const auto IconPrefix = QStringLiteral("omnitray-place-");
const auto Tracked = QStringLiteral("tracked");
const auto Error = QStringLiteral("error");
const auto Paused = QStringLiteral("paused");

QByteArray readFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &contents) {
  QSaveFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.commit();
}

QString localPathKey(const QString &path) {
  if (!QDir::isAbsolutePath(path)) {
    return {};
  }
  const QString canonical = OverlayMatcher::canonicalPathNoTrailingSlash(path);
  return canonical.isEmpty() ? OverlayMatcher::normalizePathNoTrailingSlash(path) : canonical;
}

QRectF svgBounds(const QDomElement &svg) {
  const QStringList viewBox = svg.attribute(QStringLiteral("viewBox")).split(
      QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
  if (viewBox.size() == 4) {
    return {viewBox[0].toDouble(), viewBox[1].toDouble(),
            viewBox[2].toDouble(), viewBox[3].toDouble()};
  }
  return {0, 0, svg.attribute(QStringLiteral("width")).toDouble(),
          svg.attribute(QStringLiteral("height")).toDouble()};
}

QDomElement appendBadgeLayer(QDomDocument &document, QDomElement &svg, const QRectF &bounds, bool left) {
  const double size = qMin(bounds.width(), bounds.height()) * 0.66;
  const double x = left ? bounds.left() : bounds.right() - size;
  QDomElement badge = document.createElement(QStringLiteral("g"));
  badge.setAttribute(QStringLiteral("transform"), QStringLiteral("translate(%1 %2) scale(%3)")
      .arg(x).arg(bounds.bottom() - size).arg(size / 32.0));
  svg.appendChild(badge);
  return badge;
}

void appendSyncBadge(QDomDocument &document, QDomElement &badge, const QString &syncBadge) {
  QString fill = QStringLiteral("#4caf50");
  QString outline = QStringLiteral("#2e7d32");
  QString symbol = QStringLiteral("M9 16 l5 5 l9 -10");
  if (syncBadge == Paused) {
    fill = QStringLiteral("#f9a825");
    outline = QStringLiteral("#905519");
    symbol = QStringLiteral("M12 10 V22 M20 10 V22");
  } else if (syncBadge == Error) {
    fill = QStringLiteral("#e53935");
    outline = QStringLiteral("#8e1515");
    symbol = QStringLiteral("M10 10 L22 22 M22 10 L10 22");
  }

  QDomElement circle = document.createElement(QStringLiteral("circle"));
  circle.setAttribute(QStringLiteral("cx"), 16);
  circle.setAttribute(QStringLiteral("cy"), 16);
  circle.setAttribute(QStringLiteral("r"), 14);
  circle.setAttribute(QStringLiteral("fill"), fill);
  circle.setAttribute(QStringLiteral("stroke"), outline);
  circle.setAttribute(QStringLiteral("stroke-width"), 1.5);
  badge.appendChild(circle);

  QDomElement glyph = document.createElement(QStringLiteral("path"));
  glyph.setAttribute(QStringLiteral("d"), symbol);
  glyph.setAttribute(QStringLiteral("fill"), QStringLiteral("none"));
  glyph.setAttribute(QStringLiteral("stroke"), QStringLiteral("white"));
  glyph.setAttribute(QStringLiteral("stroke-width"), 3);
  glyph.setAttribute(QStringLiteral("stroke-linecap"), QStringLiteral("round"));
  glyph.setAttribute(QStringLiteral("stroke-linejoin"), QStringLiteral("round"));
  badge.appendChild(glyph);
}

QByteArray withBadges(const QByteArray &source, const QString &syncBadge, bool media) {
  QDomDocument document;
  if (!document.setContent(source)) {
    return {};
  }
  QDomElement svg = document.documentElement();
  const QRectF bounds = svgBounds(svg);
  if (svg.tagName() != QStringLiteral("svg") || !bounds.isValid()) {
    return {};
  }
  svg.setAttribute(QStringLiteral("viewBox"), QStringLiteral("%1 %2 %3 %4")
      .arg(bounds.x()).arg(bounds.y()).arg(bounds.width()).arg(bounds.height()));

  if (!syncBadge.isEmpty()) {
    QDomElement badge = appendBadgeLayer(document, svg, bounds, false);
    appendSyncBadge(document, badge, syncBadge);
  }
  if (media) {
    QDomDocument emblem;
    if (!emblem.setContent(readFile(QStringLiteral(":/omnitray-rclone/places/mpv.svg")))) {
      return {};
    }
    QDomElement badge = appendBadgeLayer(document, svg, bounds, !syncBadge.isEmpty());
    const QDomElement emblemRoot = emblem.documentElement();
    for (QDomElement element = emblemRoot.firstChildElement(); !element.isNull(); element = element.nextSiblingElement()) {
      badge.appendChild(document.importNode(element, true));
    }
  }
  return document.toByteArray();
}
} // namespace

PlacesIcons::PlacesIcons(const QString &bookmarksPath, const QString &dataPath, QObject *parent)
    : QObject(parent), m_bookmarksPath(bookmarksPath),
      m_iconDirectory(QDir(dataPath).filePath(QStringLiteral("omnitray-rclone-plugin/places-icons"))),
      m_mediaIconDirectory(QDir(m_iconDirectory).filePath(QStringLiteral("mpv"))),
      m_pausedIconDirectory(QDir(m_iconDirectory).filePath(QStringLiteral("paused"))) {
  m_refresh.setSingleShot(true);
  m_refresh.setInterval(100);
  connect(&m_refresh, &QTimer::timeout, this, &PlacesIcons::updateBookmarks);

  const auto bookmarksChanged = [this](const QString &path) {
    if (path == m_bookmarksPath) {
      m_refresh.start();
    }
  };
  m_watcher.addFile(m_bookmarksPath);
  connect(&m_watcher, &KDirWatch::dirty, this, bookmarksChanged);
  connect(&m_watcher, &KDirWatch::created, this, bookmarksChanged);
  m_refresh.start();
}

void PlacesIcons::setRoots(const QJsonArray &roots) {
  QHash<QString, QString> badges;
  for (const auto &value : roots) {
    const QJsonObject root = value.toObject();
    const QString path = localPathKey(root.value(QStringLiteral("path")).toString());
    if (!path.isEmpty()) {
      badges.insert(path, root.value(QStringLiteral("places_badge")).toString(Tracked));
    }
  }
  if (!m_hasRoots || badges != m_badges) {
    m_hasRoots = true;
    m_badges = std::move(badges);
    m_refresh.start();
  }
}

void PlacesIcons::setMediaFolders(const QSet<QString> &folders) {
  if (m_mediaFolders != folders) {
    m_mediaFolders = folders;
    m_refresh.start();
  }
}

QString PlacesIcons::badgedIcon(const QString &original, const QString &syncBadge, bool media,
                                const QString &lastSettledBadge) const {
  const QString base = original.isEmpty() || original == QStringLiteral("inode-directory") || original == QStringLiteral("folder")
      ? QStringLiteral("folder-blue") : original;
  static const QRegularExpression iconName(QStringLiteral("^[a-zA-Z0-9_-]+$"));
  if (!iconName.match(base).hasMatch()) {
    return {};
  }
  const QString source = QStandardPaths::locate(QStandardPaths::GenericDataLocation,
      QStringLiteral("icons/Papirus/48x48/places/%1.svg").arg(base));
  if (source.isEmpty()) {
    return {};
  }
  // Older plugin instances leave new badge variants in separate directories alone.
  const QString &directory = syncBadge == Paused ? m_pausedIconDirectory
      : media ? m_mediaIconDirectory : m_iconDirectory;
  const QByteArray svg = withBadges(readFile(source), syncBadge, media);
  if (svg.isEmpty() || !QDir().mkpath(directory)) {
    return {};
  }
  QString filename = IconPrefix + base;
  if (media) {
    filename += QStringLiteral("-mpv");
  }
  if (!syncBadge.isEmpty()) {
    filename += QLatin1Char('-') + syncBadge;
  }
  if (syncBadge == Paused && !lastSettledBadge.isEmpty()) {
    filename += QLatin1Char('-') + lastSettledBadge;
  }
  filename += QStringLiteral(".svg");
  const QString icon = QDir(directory).filePath(filename);
  return readFile(icon) == svg || writeFile(icon, svg) ? icon : QString();
}

void PlacesIcons::updateBookmarks() {
  const QByteArray current = readFile(m_bookmarksPath);
  QDomDocument document;
  if (!document.setContent(current) || document.documentElement().tagName() != QStringLiteral("xbel")) {
    return;
  }
  const KBookmarkGroup root(document.documentElement());
  bool changed = false;
  for (KBookmark bookmark = root.first(); !bookmark.isNull(); bookmark = root.next(bookmark)) {
    const QUrl url = bookmark.url();
    if (!url.isLocalFile() || !bookmark.metaDataItem(QStringLiteral("UDI")).isEmpty()) {
      continue;
    }

    const QString icon = bookmark.icon();
    const QFileInfo iconFile(icon);
    const QString iconDirectory = iconFile.absolutePath();
    const bool managed = iconFile.isAbsolute()
        && (iconDirectory == m_iconDirectory || iconDirectory == m_mediaIconDirectory || iconDirectory == m_pausedIconDirectory)
        && iconFile.fileName().startsWith(IconPrefix);
    const QString original = managed ? bookmark.metaDataItem(OriginalIcon) : icon;
    const QString path = localPathKey(url.toLocalFile());
    const bool media = m_mediaFolders.contains(path);
    // The suffix retains the previous settled result even while paused, so a
    // resume that is already syncing can immediately clear the pause badge.
    QString lastSettledBadge;
    if (managed && icon.endsWith(QStringLiteral("-tracked.svg"))) {
      lastSettledBadge = Tracked;
    } else if (managed && icon.endsWith(QStringLiteral("-error.svg"))) {
      lastSettledBadge = Error;
    }

    QString syncBadge = m_badges.value(path);
    if (!m_hasRoots) {
      syncBadge = managed && iconDirectory == m_pausedIconDirectory ? Paused : lastSettledBadge;
    } else if (!syncBadge.isEmpty() && syncBadge != Tracked && syncBadge != Error && syncBadge != Paused) {
      syncBadge = lastSettledBadge;
    }
    if (syncBadge.isEmpty() && !media) {
      if (managed) {
        bookmark.setIcon(original);
        bookmark.setMetaDataItem(OriginalIcon, QString());
        changed = true;
      }
      continue;
    }
    const QString newIcon = badgedIcon(original, syncBadge, media, lastSettledBadge);
    if (!newIcon.isEmpty() && newIcon != icon) {
      bookmark.setIcon(newIcon);
      bookmark.setMetaDataItem(OriginalIcon, original);
      changed = true;
    }
  }

  if (!changed) {
    return;
  }

  const QByteArray updated = document.toByteArray();
  QSaveFile file(m_bookmarksPath);
  if (!file.open(QIODevice::WriteOnly) || file.write(updated) != updated.size()) {
    qWarning("Could not write Places bookmark icons");
    return;
  }

  // KBookmarkManager watches atomic replacements. Re-read before committing
  // so a concurrent Places edit gets another pass.
  if (readFile(m_bookmarksPath) != current) {
    m_refresh.start();
  } else if (!file.commit()) {
    qWarning("Could not save Places bookmark icons");
  }
}
