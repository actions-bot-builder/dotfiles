#pragma once

#include "streaming/core/torrenthistory.h"

#include <common-qt/path_utils.h>
#include <common-qt/text_utils.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QTreeWidgetItem>

namespace streamdialog_detail {

/// A resume position is blank when nothing has been played; the clock format
/// itself is shared.
inline QString humanPosition(double seconds) {
  return seconds > 0 ? CommonUi::Text::formatClockSeconds(static_cast<qint64>(seconds))
                     : QString();
}

/// Sorts sizes and seed counts numerically while text columns compare
/// case-insensitively.
class SearchResultItem : public QTreeWidgetItem {
public:
  using QTreeWidgetItem::QTreeWidgetItem;

  bool operator<(const QTreeWidgetItem &other) const override {
    const QTreeWidget *tree = treeWidget();
    const int column = tree ? tree->sortColumn() : 0;
    const QVariant left = data(column, Qt::UserRole);
    const QVariant right = other.data(column, Qt::UserRole);
    if (left.isValid() && right.isValid()) {
      return left.toLongLong() < right.toLongLong();
    }
    return text(column).compare(other.text(column), Qt::CaseInsensitive) < 0;
  }
};

inline bool isMagnetOrHash(const QString &text) {
  return text.startsWith(QStringLiteral("magnet:"), Qt::CaseInsensitive) ||
         !TorrentStreamClient::infoHash(text).isEmpty();
}

inline QString usableTorrentSource(const QString &source, const QString &hash) {
  const QString cleanSource = source.trimmed();
  const QString cleanHash = hash.trimmed();
  if (cleanSource.isEmpty()) {
    return cleanHash;
  }
  if (isMagnetOrHash(cleanSource)) {
    return cleanSource;
  }
  const QFileInfo info(cleanSource);
  if (info.isFile()) {
    return info.absoluteFilePath();
  }
  if (!cleanHash.isEmpty()) {
    return cleanHash;
  }
  if (info.isAbsolute() || cleanSource.startsWith(QStringLiteral("./")) ||
      cleanSource.startsWith(QStringLiteral("../")) ||
      cleanSource.endsWith(QStringLiteral(".torrent"), Qt::CaseInsensitive)) {
    return {};
  }
  return cleanSource;
}

inline QJsonObject statusFromHistoryEntry(const TorrentHistoryEntry &entry) {
  QJsonArray stats;
  for (const TorrentHistoryFile &file : entry.files) {
    stats.append(QJsonObject{{QStringLiteral("id"), file.id},
                             {QStringLiteral("path"), file.path},
                             {QStringLiteral("length"), file.length}});
  }
  return QJsonObject{{QStringLiteral("hash"), entry.hash},
                     {QStringLiteral("title"), entry.displayTitle()},
                     {QStringLiteral("name"), entry.displayTitle()},
                     {QStringLiteral("torrent_size"), entry.totalSize},
                     {QStringLiteral("file_stats"), stats}};
}

inline QString baseName(const QString &path) {
  return QFileInfo(QDir::fromNativeSeparators(path)).fileName();
}

inline bool sameEpisodeFile(const QString &left, const QString &right) {
  return !left.isEmpty() && !right.isEmpty() && baseName(left) == baseName(right);
}

/// Snapshot shown in the dialog while mpv plays a torrent stream.
struct PlaybackFeedback {
  QString title;
  QString resumeAt;
  bool statusKnown = false;
  bool progressSupported = false;
  qint64 bytesCompleted = 0;
  qint64 bytesTotal = 0;
  qint64 activePeers = 0;
  qint64 totalPeers = 0;
  int readers = 0;
  double bytesPerSecond = 0;
};

inline QString playbackFeedbackText(const PlaybackFeedback &feedback) {
  const QString title = feedback.title.trimmed().isEmpty() ? QStringLiteral("video")
                                                          : feedback.title.trimmed();
  QString text = feedback.resumeAt.isEmpty()
                     ? QStringLiteral("Playing “%1” in mpv").arg(title)
                     : QStringLiteral("Resuming “%1” at %2 in mpv").arg(title, feedback.resumeAt);
  if (!feedback.statusKnown) {
    return text + QStringLiteral(" — waiting for torrent status…");
  }
  if (!feedback.progressSupported) {
    return text + QStringLiteral(
                      " — streaming torrent (watchlistd does not report download progress)");
  }
  QStringList parts;
  const qint64 total = feedback.bytesTotal > 0 ? feedback.bytesTotal : 0;
  const qint64 completed = qBound<qint64>(0, feedback.bytesCompleted, total > 0 ? total : feedback.bytesCompleted);
  if (total > 0) {
    const double percent = 100.0 * static_cast<double>(completed) / static_cast<double>(total);
    parts << QStringLiteral("%1 of %2 downloaded (%3%)")
                 .arg(CommonUi::PathUtils::formatBytes(static_cast<quint64>(completed)))
                 .arg(CommonUi::PathUtils::formatBytes(static_cast<quint64>(total)))
                 .arg(percent, 0, 'f', 1);
  } else if (completed > 0) {
    parts << QStringLiteral("%1 downloaded")
                 .arg(CommonUi::PathUtils::formatBytes(static_cast<quint64>(completed)));
  }
  if (feedback.readers > 0) {
    parts << (completed == 0 ? QStringLiteral("mpv connected, buffering…")
                             : QStringLiteral("mpv connected to stream"));
  } else {
    parts << (completed == 0 ? QStringLiteral("waiting for mpv to connect and buffer…")
                             : QStringLiteral("waiting for mpv to connect to stream…"));
  }
  if (feedback.activePeers > 0) {
    parts << QStringLiteral("%1 active peers").arg(feedback.activePeers);
  } else if (feedback.totalPeers > 0) {
    parts << QStringLiteral("%1 peers known").arg(feedback.totalPeers);
  } else {
    parts << QStringLiteral("no peers yet");
  }
  if (feedback.bytesPerSecond > 0.0) {
    parts << QStringLiteral("%1/s")
                 .arg(CommonUi::PathUtils::formatBytes(
                     static_cast<quint64>(feedback.bytesPerSecond)));
  }
  return text + QStringLiteral(" — ") + parts.join(QStringLiteral(" · "));
}

inline qint64 playbackStatusInt(const QJsonObject &status, const QString &key) {
  const QJsonValue value = status.value(key);
  if (value.isDouble()) {
    return value.toInteger();
  }
  return 0;
}

constexpr int kTargetKeyRole = Qt::UserRole;
constexpr int kFileIDRole = Qt::UserRole;
constexpr int kFilePathRole = Qt::UserRole + 1;
constexpr int kFilePositionRole = Qt::UserRole + 2;
constexpr int kSearchSourceRole = Qt::UserRole;
constexpr int kSearchPageRole = Qt::UserRole + 1;
} // namespace streamdialog_detail
