#include "playlist_manager_internal.h"
#include <common-qt/prelude.h>
#include <common-qt/core.h>

#include "../playlist/m3u_sync.h"
#include "../playlist/xspf_handler.h"




QByteArray readFileBytes(const QString &path, bool &readable) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    readable = false;
    return {};
  }
  readable = true;
  return file.readAll();
}

QString digestOfBytes(const QByteArray &bytes) {
  return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex());
}

/// Empty when the file is missing or unreadable, which the sync treats as
/// "nothing is known about this side" rather than as an empty playlist.
QString fileDigest(const QString &path) {
  bool readable = false;
  const QByteArray bytes = readFileBytes(path, readable);
  return readable ? digestOfBytes(bytes) : QString();
}

QString backupsDirectory() {
  return QDir(CommonUi::JsonStore::dataDir(QStringLiteral("musicplayer")))
      .filePath(QStringLiteral("playlist-backups"));
}

/// M3U8 files live in Box and have no history, and the XSPF is only as safe as
/// the last commit, so every byte this class replaces is first copied to a
/// rotating backup directory outside both trees.
void backUpFile(const QString &path) {
  CommonUi::FileBackup::backup(path, QStringLiteral("musicplayer"), kBackupsToKeep,
                               backupsDirectory());
}

PlaylistSyncChange makeConflict(const QString &name, const QList<TrackItem> &added,
                                const QList<TrackItem> &removed, const QString &externalDigest,
                                const QString &internalDigest) {
  PlaylistSyncChange change;
  change.playlistName = name;
  change.added = added;
  change.removed = removed;
  change.externalDigest = externalDigest;
  change.internalDigest = internalDigest;
  return change;
}

QString playlistName(const QFileInfo &info) {
  const QString stem =
      info.completeBaseName().isEmpty() ? info.fileName() : info.completeBaseName();
  // Quod Libet percent-encodes playlist names in file names, e.g.
  // "Classical%2FMedieval.xspf". Decode for display while keeping the actual
  // file path untouched.
  return QUrl::fromPercentEncoding(stem.toUtf8());
}

bool isM3u(const QFileInfo &info) {
  const QString ext = info.suffix().toLower();
  return ext == QLatin1String("m3u") || ext == QLatin1String("m3u8");
}

bool isXspf(const QFileInfo &info) {
  return info.suffix().isEmpty() ||
         info.suffix().compare(QLatin1String("xspf"), Qt::CaseInsensitive) == 0;
}

QString sanitizeFilename(const QString &name) {
  QString safe = name;
  static const QRegularExpression invalid(QStringLiteral("[\\\\/*?:\"<>|]"));
  safe.replace(invalid, QStringLiteral("_"));
  return safe.trimmed();
}

std::optional<LoadedPlaylist> loadPlaylistTracks(const QFileInfo &info) {
  if (!isM3u(info)) {
    auto document = XspfHandler::readDocument(info.absoluteFilePath());
    if (document) {
      return LoadedPlaylist{std::move(document->tracks), document->dataRevision};
    }
    if (isXspf(info)) {
      // A damaged XSPF stays authoritative: a sibling M3U must not be adopted
      // over it.
      return std::nullopt;
    }
  }
  QList<TrackItem> tracks;
  const QList<QString> rawPaths =
      M3uSync::importM3u8(info.absoluteFilePath(), info.absolutePath());
  tracks.reserve(rawPaths.size());
  for (const QString &path : rawPaths) {
    TrackItem track;
    track.filePath = path;
    const QFileInfo fi(path);
    track.canonicalPath = fi.canonicalFilePath();
    if (track.canonicalPath.isEmpty()) {
      track.canonicalPath = path;
    }
    track.title = fi.completeBaseName();
    if (fi.exists()) {
      track.lastModifiedTime = fi.lastModified().toMSecsSinceEpoch();
    }
    tracks.append(track);
  }
  return LoadedPlaylist{std::move(tracks), 0};
}

int playlistPriority(const QFileInfo &info) {
  return isXspf(info) ? 0 : 1;
}

QString internalPlaylistPath(const QString &storageDir, const QString &name) {
  return QDir(storageDir).filePath(sanitizeFilename(name) + QStringLiteral(".xspf"));
}

bool playlistPathOccupied(const QString &path) {
  const QFileInfo file(path);
  return file.exists() || file.isSymLink();
}

QList<PlaylistData> copyPlaylists(const QList<PlaylistData> &source) {
  // QList is implicitly shared, so a plain copy can still alias the elements
  // whose tracks are mutated in place. Build an independent snapshot.
  QList<PlaylistData> copy;
  copy.reserve(source.size());
  for (const PlaylistData &pl : source) {
    PlaylistData item = pl;
    copy.append(item);
  }
  return copy;
}
