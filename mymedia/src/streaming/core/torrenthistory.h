#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <optional>

// Persisted torrent playback history entries.

struct TorrentHistoryFile {
  int id = 0;
  QString path;
  qint64 length = 0;
};

struct TorrentHistoryEntry {
  QString hash;
  QString title;
  QString source;
  /// Watchlist id when playback came from a row; empty for ad-hoc streams.
  QString itemID;
  QDateTime lastUsed;
  qint64 totalSize = 0;
  int lastFileID = 0;
  /// Torrent-relative path of the file last played, when known.
  QString lastFileName;
  /// Resume point of the last played file, in seconds.
  std::optional<double> lastPosition;
  /// Parsed from `lastFileName`, with the assignment's season as fallback.
  int lastSeason = 0;
  int lastEpisode = 0;
  QList<TorrentHistoryFile> files;

  bool isPlayable() const;
  QString displayTitle() const;
};

class TorrentHistory {
public:
  explicit TorrentHistory(QString filePath = defaultFilePath());

  const QList<TorrentHistoryEntry> &entries() const { return m_entries; }
  void reload();
  /// Upserts by infohash, moves the entry to the front and persists.
  bool remember(const TorrentHistoryEntry &entry);
  bool remove(const QString &hash);
  bool clear();

  static QString defaultFilePath();
  static QJsonObject toJson(const TorrentHistoryEntry &entry);
  static TorrentHistoryEntry fromJson(const QJsonObject &object);

private:
  QString m_path;
  QList<TorrentHistoryEntry> m_entries;
};
