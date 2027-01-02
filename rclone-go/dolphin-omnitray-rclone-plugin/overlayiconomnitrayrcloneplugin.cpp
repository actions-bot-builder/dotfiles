// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlayiconomnitrayrcloneplugin.h"

#include "placesicons.h"
#include "protectionbadge.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <sys/stat.h>
#include <utility>

namespace OverlayIconOmniTrayRclonePluginInternals {

QString cleanFilePath(const QString &path) {
  const QString trimmed = path.trimmed();
  return trimmed.isEmpty() ? QString() : QDir::cleanPath(trimmed);
}

QString normalizeRelativePath(const QString &path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) {
    return QString();
  }
  const QString cleaned = QDir::cleanPath(trimmed);
  return cleaned == QStringLiteral(".") ? QString() : cleaned;
}

QSet<QString> loadMpvMarkedFolders(const QString &path) {
  QSet<QString> folders;
  if (path.isEmpty()) {
    return folders;
  }

  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return folders;
  }

  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
  file.close();

  if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
    return folders;
  }

  for (const QJsonValue &val : doc.array()) {
    const QString p = cleanFilePath(val.toString());
    if (!p.isEmpty()) {
      const QString norm = OverlayMatcher::normalizePathNoTrailingSlash(p);
      folders.insert(norm);
      const QString canonical = OverlayMatcher::canonicalPathNoTrailingSlash(norm);
      if (!canonical.isEmpty()) {
        folders.insert(canonical);
      }
    }
  }

  return folders;
}

QHash<QString, QSet<QString>>
loadPendingStateByRoot(const QString &pendingStatePath) {
  QHash<QString, QSet<QString>> pendingByRoot;
  if (pendingStatePath.isEmpty()) {
    return pendingByRoot;
  }

  QFile file(pendingStatePath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return pendingByRoot;
  }

  QJsonParseError parseError;
  const QJsonDocument doc =
      QJsonDocument::fromJson(file.readAll(), &parseError);
  file.close();

  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    return pendingByRoot;
  }

  for (const QJsonValue &rootVal :
       doc.object().value(QStringLiteral("roots")).toArray()) {
    const QJsonObject rootObj = rootVal.toObject();
    const QString rootPath =
        cleanFilePath(rootObj.value(QStringLiteral("path")).toString());
    if (rootPath.isEmpty()) {
      continue;
    }

    QSet<QString> pendingPaths;
    for (const QJsonValue &pendingVal :
         rootObj.value(QStringLiteral("pending")).toArray()) {
      const QString pendingPath = normalizeRelativePath(pendingVal.toString());
      if (!pendingPath.isEmpty()) {
        pendingPaths.insert(pendingPath);
      }
    }
    if (!pendingPaths.isEmpty()) {
      pendingByRoot.insert(rootPath, pendingPaths);
    }
  }

  return pendingByRoot;
}

QHash<QString, SyncSnapshotEntry>
loadSnapshotEntries(const QString &snapshotPath) {
  QHash<QString, SyncSnapshotEntry> entries;
  if (snapshotPath.isEmpty()) {
    return entries;
  }

  QFile file(snapshotPath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return entries;
  }

  QTextStream stream(&file);
  while (!stream.atEnd()) {
    const QString line = stream.readLine();
    if (line.isEmpty()) {
      continue;
    }

    const int tab1 = line.indexOf(QLatin1Char('\t'));
    if (tab1 == -1)
      continue;
    const int tab2 = line.indexOf(QLatin1Char('\t'), tab1 + 1);
    if (tab2 == -1)
      continue;
    const int tab3 = line.indexOf(QLatin1Char('\t'), tab2 + 1);
    if (tab3 == -1)
      continue;
    const int tab4 = line.indexOf(QLatin1Char('\t'), tab3 + 1);
    if (tab4 == -1)
      continue;

    const QStringView kindPart = QStringView(line).mid(0, tab1);
    const QStringView sizePart =
        QStringView(line).mid(tab1 + 1, tab2 - tab1 - 1);
    const QStringView mtimePart =
        QStringView(line).mid(tab2 + 1, tab3 - tab2 - 1);
    const QStringView ctimePart =
        QStringView(line).mid(tab3 + 1, tab4 - tab3 - 1);
    const QStringView pathPart = QStringView(line).mid(tab4 + 1);

    bool sizeOk = false;
    bool mtimeOk = false;
    bool ctimeOk = false;

    const qint64 size = sizePart.toLongLong(&sizeOk);
    const qint64 mtimeMs = mtimePart.toLongLong(&mtimeOk);
    const qint64 ctimeMs = ctimePart.toLongLong(&ctimeOk);
    if (!sizeOk || !mtimeOk || !ctimeOk) {
      continue;
    }

    const QString decodedPath =
        QString::fromUtf8(QByteArray::fromBase64(pathPart.toLatin1()));
    QString relativePath;
    if (decodedPath == QStringLiteral(".")) {
      relativePath = QStringLiteral(".");
    } else {
      relativePath = normalizeRelativePath(decodedPath);
      if (relativePath.isEmpty()) {
        continue;
      }
    }

    SyncSnapshotEntry entry;
    if (kindPart == u"d") {
      entry.kind = SyncSnapshotEntry::Kind::Directory;
    } else if (kindPart == u"l") {
      entry.kind = SyncSnapshotEntry::Kind::Symlink;
    } else if (kindPart == u"f") {
      entry.kind = SyncSnapshotEntry::Kind::File;
    } else {
      continue;
    }
    entry.size = size;
    entry.mtimeMs = mtimeMs;
    entry.ctimeMs = ctimeMs;
    entries.insert(relativePath, entry);
  }

  return entries;
}

QString existingWatchDirectory(const QString &path) {
  if (path.isEmpty()) {
    return QString();
  }

  QString current = QDir::cleanPath(path);
  const QFileInfo initialInfo(current);
  if (!initialInfo.exists() || !initialInfo.isDir()) {
    const int slash = current.lastIndexOf(QLatin1Char('/'));
    if (slash <= 0) {
      current = QStringLiteral("/");
    } else {
      current = current.left(slash);
    }
  }

  while (!current.isEmpty()) {
    const QFileInfo info(current);
    if (info.exists() && info.isDir()) {
      return info.absoluteFilePath();
    }

    const int slash = current.lastIndexOf(QLatin1Char('/'));
    if (slash <= 0) {
      break;
    }
    current = current.left(slash);
  }

  return QString();
}

QString fileStateToken(const QString &path) {
  if (path.isEmpty()) {
    return QStringLiteral("empty");
  }

  struct stat state {};
  const QByteArray encodedPath = QFile::encodeName(path);
  if (::stat(encodedPath.constData(), &state) != 0) {
    return QStringLiteral("missing");
  }

  // QFileInfo exposes modification times at millisecond precision. A file
  // created and removed between overlay queries can therefore leave a watched
  // directory with the same token. Keep the filesystem's nanosecond timestamp
  // so the synchronous stale-state check observes those quick changes too.
  return QStringLiteral("%1|%2|%3|%4")
      .arg(S_ISDIR(state.st_mode) ? 1 : 0)
      .arg(static_cast<qlonglong>(state.st_size))
      .arg(static_cast<qlonglong>(state.st_mtim.tv_sec))
      .arg(static_cast<qlonglong>(state.st_mtim.tv_nsec));
}

} // namespace OverlayIconOmniTrayRclonePluginInternals

namespace {
using namespace OverlayIconOmniTrayRclonePluginInternals;
}

OverlayIconOmniTrayRclonePlugin::OverlayIconOmniTrayRclonePlugin(
    QObject *parent)
    : KOverlayIconPlugin(parent) {
  const QString cacheDir =
      QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
  m_jsonPath = QDir::cleanPath(
      cacheDir + QStringLiteral("/omnitray-rclone-plugin/dolphin_roots.json"));

  const QString configDir =
      QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
  QString dataDir =
      QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  if (dataDir.isEmpty()) {
    dataDir = QDir::homePath() + QStringLiteral("/.local/share");
  }

  if (QCoreApplication::applicationName() == QStringLiteral("dolphin")) {
    m_placesIcons = new PlacesIcons(QDir(dataDir).filePath(QStringLiteral("user-places.xbel")), dataDir, this);
  }

  m_mpvMarkedFoldersPaths = {
      QDir::cleanPath(configDir + QStringLiteral("/mymedia/marked_folders.json")),
      QDir::cleanPath(dataDir + QStringLiteral("/mpv-browser/marked_folders.json")),
      QDir::cleanPath(dataDir + QStringLiteral("/mymedia/marked_folders.json")),
  };

  connect(&m_watcher, &QFileSystemWatcher::fileChanged, this,
          &OverlayIconOmniTrayRclonePlugin::reloadConfig);
  connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
          &OverlayIconOmniTrayRclonePlugin::reloadConfig);

  reloadConfigInternal(false);
  m_protectionBadges = new ProtectionBadgeController(this);

  QTimer::singleShot(
      0, this, [this]() { Q_EMIT overlaysChanged(QUrl(), QStringList()); });

  auto *pollTimer = new QTimer(this);
  pollTimer->setInterval(5000);
  connect(pollTimer, &QTimer::timeout, this, &OverlayIconOmniTrayRclonePlugin::refreshIfStale);
  pollTimer->start();
}

void OverlayIconOmniTrayRclonePlugin::reloadConfig() {
  reloadConfigInternal(true);
}

void OverlayIconOmniTrayRclonePlugin::reloadConfigInternal(bool emitSignal) {
  loadRoots();
  resetWatchPaths();
  m_trackedFileStates = trackedFileStates();

  if (emitSignal) {
    QList<std::pair<QUrl, QStringList>> changed;
    for (auto it = m_overlayCache.constBegin(); it != m_overlayCache.constEnd(); ++it) {
      const QUrl &url = it.key();
      const QStringList &oldOverlays = it.value();
      const QStringList newOverlays = overlaysFor(url);
      if (newOverlays != oldOverlays) {
        changed.append({url, newOverlays});
      }
    }

    for (const auto &p : changed) {
      m_overlayCache.insert(p.first, p.second);
      QTimer::singleShot(0, this, [this, url = p.first, overlays = p.second]() {
        Q_EMIT overlaysChanged(url, overlays);
      });
    }
  }
}

void OverlayIconOmniTrayRclonePlugin::loadRoots() {
  m_pendingStatePath.clear();
  // The config file is authoritative for Places. File overlays continue to
  // read legacy data locations as well.
  auto mpvPath = m_mpvMarkedFoldersPaths.cbegin();
  m_mpvFolders = loadMpvMarkedFolders(*mpvPath);
  if (m_placesIcons) {
    m_placesIcons->setMediaFolders(m_mpvFolders);
  }
  for (++mpvPath; mpvPath != m_mpvMarkedFoldersPaths.cend(); ++mpvPath) {
    m_mpvFolders.unite(loadMpvMarkedFolders(*mpvPath));
  }

  m_linkConfig = SyncRoots::load(m_jsonPath);
  m_pendingStatePath = m_linkConfig.pendingStatePath;
  m_sharedIds = RcloneLinks::entryIds(m_linkConfig.linksDir);
  if (m_placesIcons && m_linkConfig.parsed) {
    m_placesIcons->setRoots(m_linkConfig.rawRoots);
  }

  const QHash<QString, QSet<QString>> pendingByRoot =
      loadPendingStateByRoot(m_pendingStatePath);

  m_roots = m_linkConfig.roots;
  for (SyncRoot &root : m_roots) {
    const QSet<QString> persisted = pendingByRoot.value(root.path);
    if (!persisted.isEmpty()) {
      root.pendingPaths = persisted;
    }
    root.snapshotEntries = loadSnapshotEntries(root.snapshotPath);
  }
}

void OverlayIconOmniTrayRclonePlugin::resetWatchPaths() {
  QSet<QString> desired;
  auto addDesired = [&](const QString &path) {
    if (path.isEmpty())
      return;
    if (QFile::exists(path))
      desired.insert(path);
    const QString watchDir = existingWatchDirectory(path);
    if (!watchDir.isEmpty())
      desired.insert(watchDir);
  };
  addDesired(m_jsonPath);
  addDesired(m_pendingStatePath);
  addDesired(m_linkConfig.linksDir);
  for (const QString &mpvPath : m_mpvMarkedFoldersPaths) {
    addDesired(mpvPath);
  }
  for (const SyncRoot &root : std::as_const(m_roots)) {
    addDesired(root.snapshotPath);
  }

  QSet<QString> current;
  for (const QString &p : m_watcher.files())
    current.insert(p);
  for (const QString &p : m_watcher.directories())
    current.insert(p);

  QStringList toRemove;
  for (const QString &p : current)
    if (!desired.contains(p))
      toRemove.append(p);
  if (!toRemove.isEmpty())
    m_watcher.removePaths(toRemove);

  QStringList toAdd;
  for (const QString &p : desired)
    if (!current.contains(p))
      toAdd.append(p);
  if (!toAdd.isEmpty())
    m_watcher.addPaths(toAdd);
}

void OverlayIconOmniTrayRclonePlugin::refreshIfStale() {
  const QHash<QString, QString> currentStates = trackedFileStates();
  if (currentStates != m_trackedFileStates) {
    reloadConfigInternal(true);
  }
}

QHash<QString, QString>
OverlayIconOmniTrayRclonePlugin::trackedFileStates() const {
  QHash<QString, QString> states;
  states.insert(m_jsonPath, fileStateToken(m_jsonPath));
  if (!m_pendingStatePath.isEmpty()) {
    states.insert(m_pendingStatePath, fileStateToken(m_pendingStatePath));
  }
  if (!m_linkConfig.linksDir.isEmpty()) {
    states.insert(m_linkConfig.linksDir, fileStateToken(m_linkConfig.linksDir));
  }
  for (const QString &mpvPath : m_mpvMarkedFoldersPaths) {
    states.insert(mpvPath, fileStateToken(mpvPath));
  }
  for (const SyncRoot &root : std::as_const(m_roots)) {
    if (!root.snapshotPath.isEmpty()) {
      states.insert(root.snapshotPath, fileStateToken(root.snapshotPath));
    }
  }
  return states;
}

bool OverlayIconOmniTrayRclonePlugin::isShared(const QString &localPath) const {
  if (m_sharedIds.isEmpty()) {
    return false;
  }

  const RcloneLinkTarget target =
      RcloneLinks::trackedTarget(m_linkConfig, localPath);
  if (!target.isValid()) {
    return false;
  }

  const SyncRoot &root = m_linkConfig.roots.at(target.rootIndex);
  return m_sharedIds.contains(RcloneLinks::entryId(
      RcloneLinks::remoteTarget(root.remoteRoot, target.relativePath)));
}

QStringList OverlayIconOmniTrayRclonePlugin::overlaysFor(const QUrl &url) const {
  QStringList overlays = OverlayMatcher::overlaysForUrl(url, m_roots, m_mpvFolders);
  // Dolphin fills the corners in list order, so the shared badge comes first and
  // keeps the bottom-left slot.
  if (url.isLocalFile() && isShared(url.toLocalFile())) {
    overlays.prepend(QStringLiteral("omnitray-rclone-emblem-shared"));
  }
  return overlays;
}

QStringList OverlayIconOmniTrayRclonePlugin::getOverlays(const QUrl &url) {
  refreshIfStale();

  // Dolphin asks for the overlays of every painted item on every repaint, which
  // is far more often than the tracked files move. The check above reloads the
  // state and rewrites a cached entry whenever its overlays change, so a hit
  // means the answer cannot differ: the matcher and its canonical path lookups
  // do not have to run again.
  const auto cached = m_overlayCache.constFind(url);
  if (cached != m_overlayCache.constEnd()) {
    return cached.value();
  }

  const QStringList overlays = overlaysFor(url);

  if (m_overlayCache.size() > 5000) {
    m_overlayCache.clear();
  }
  m_overlayCache.insert(url, overlays);

  return overlays;
}

#include "moc_overlayiconomnitrayrcloneplugin.cpp"
