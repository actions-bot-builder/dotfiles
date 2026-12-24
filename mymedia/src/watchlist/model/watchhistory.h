#pragma once

#include "core/models.h"

#include <QIcon>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

/// How many plays a watch-history menu lists; the daemon stores more.
inline constexpr int kMenuHistoryEntries = 5;

/// Where a watch-history menu would reopen one stored play.
struct WatchHistoryTarget {
  enum class Kind {
    Local,      // a file in one of this host's marked folders
    Torrent,    // a stream reopened from the torrent and file index it saved
    Remote,     // the title's copy on a LAN peer, wherever the peer keeps it
    Unavailable // nothing on this machine can open it
  };

  Kind kind = Kind::Unavailable;
  /// The local file, the torrent-relative path, or the path recorded for the
  /// peer's copy; empty when nothing can open it.
  QString path;
  double startSeconds = 0.0;

  bool isPlayable() const { return kind != Kind::Unavailable; }
};

/// One row of a watch-history menu. An empty `play` is greyed out: the file
/// may sit on a machine that is not this one.
struct HistoryMenuItem {
  QIcon icon;
  QString label;
  QString tooltip;
  std::function<void()> play;
};

namespace WatchHistory {

/// The newest plays, in the daemon's newest-first order.
QList<ViewHistoryEntry> newest(const QList<ViewHistoryEntry> &entries);

/// Resolves one stored play against this host. Only a path under a marked
/// folder is probed on disk; a mount of another machine can block while that
/// machine is away, so a peer's copy is resolved at click time.
WatchHistoryTarget resolve(const ViewHistoryEntry &entry, const QStringList &markedFolders,
                           bool peerHostsItem);

} // namespace WatchHistory
