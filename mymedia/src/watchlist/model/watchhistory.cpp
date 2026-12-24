#include "watchlist/model/watchhistory.h"

#include "media/playback/foldermanager.h"

#include <QDir>
#include <QFileInfo>

QList<ViewHistoryEntry> WatchHistory::newest(const QList<ViewHistoryEntry> &entries) {
  QList<ViewHistoryEntry> newest;
  for (const ViewHistoryEntry &entry : entries) {
    if (entry.path.trimmed().isEmpty()) {
      continue;
    }
    newest.append(entry);
    if (newest.size() == kMenuHistoryEntries) {
      break;
    }
  }
  return newest;
}

WatchHistoryTarget WatchHistory::resolve(const ViewHistoryEntry &entry,
                                         const QStringList &markedFolders,
                                         bool peerHostsItem) {
  WatchHistoryTarget target;
  target.startSeconds = entry.position.value_or(0.0);
  const QString trimmed = entry.path.trimmed();
  if (trimmed.isEmpty()) {
    return target;
  }
  // Only after the emptiness check: cleanPath("") is ".", which would offer
  // the working directory as a playable file.
  const QString path = QDir::cleanPath(trimmed);

  if (entry.isTorrentStream()) {
    // Without the hash there is nothing to add, and without the file index the
    // stream would open the whole torrent instead of the episode.
    if (entry.hash.isEmpty() || !entry.fileId.has_value()) {
      return target;
    }
    target.kind = WatchHistoryTarget::Kind::Torrent;
    target.path = path;
    return target;
  }

  // Lexical first, then a stat: a path outside the marked roots may belong to a
  // mount that is not answering right now.
  if (pathIsInsideMarkedFolder(path, markedFolders) && QFileInfo(path).isFile()) {
    target.kind = WatchHistoryTarget::Kind::Local;
    target.path = path;
    return target;
  }

  if (peerHostsItem) {
    target.kind = WatchHistoryTarget::Kind::Remote;
    target.path = path;
  }
  return target;
}
