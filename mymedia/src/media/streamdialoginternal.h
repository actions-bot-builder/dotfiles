#pragma once

#include "media/torrenthistory.h"

#include <common-qt/json_store.h>
#include <common-qt/path_utils.h>
#include <common-qt/recent_values.h>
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

constexpr int kTargetKeyRole = Qt::UserRole;
constexpr int kFileIDRole = Qt::UserRole;
constexpr int kFilePathRole = Qt::UserRole + 1;
constexpr int kFilePositionRole = Qt::UserRole + 2;
constexpr int kSearchSourceRole = Qt::UserRole;
constexpr int kSearchPageRole = Qt::UserRole + 1;
constexpr int kMaxTorrentSearchHistory = 50;

inline QString torrentSearchHistoryPath() {
  return CommonUi::JsonStore::hostConfigPath(QStringLiteral("mymedia"),
                                             QStringLiteral("torrent_search_history.json"));
}

inline CommonUi::RecentValues torrentSearchHistoryStore(const QString &path) {
  return CommonUi::RecentValues(
      path, {.maxEntries = kMaxTorrentSearchHistory,
             .duplicateMatch = Qt::CaseInsensitive,
             .normalizer = {}});
}

inline QStringList torrentSearchHistory(const QString &path) {
  return torrentSearchHistoryStore(path).load();
}

inline void rememberTorrentSearch(const QString &path, const QString &query) {
  torrentSearchHistoryStore(path).remember(query);
}


} // namespace streamdialog_detail
