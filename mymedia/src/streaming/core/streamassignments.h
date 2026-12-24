#pragma once

#include "streaming/core/torrentstreamclient.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// Binds watchlist items and local streams to playback targets.

struct MediaItem;
struct WatchOrderRecord;

struct StreamAssignmentTarget {
  QString key;
  QString label;
  int season = 0;
  quint64 anilistId = 0;
  bool allowsFile = false;

  bool allowsFileSelection() const {
    return allowsFile || (season <= 0 && (anilistId > 0 || key == QLatin1String("movie")));
  }
};

struct StreamAssignment {
  QString itemID;
  QString targetKey;
  QString label;
  /// Magnet, infohash or `.torrent` path as originally supplied.
  QString source;
  QString hash;
  QString title;
  QString folder;
  int fileID = 0;
  QString fileName;
  qint64 totalSize = 0;
  QDateTime updatedAt;

  bool isValid() const;
  bool isFolderAssignment() const { return fileID <= 0; }
  QString displayFolder() const;
};

class StreamAssignmentStore {
public:
  explicit StreamAssignmentStore(QString filePath = defaultFilePath());

  const QList<StreamAssignment> &entries() const { return m_entries; }
  QList<StreamAssignment> forItem(const QString &itemID) const;
  const StreamAssignment *find(const QString &itemID, const QString &targetKey) const;

  /// Upserts by item and target key, moves the entry to the front and persists.
  bool save(const StreamAssignment &assignment);
  bool remove(const QString &itemID, const QString &targetKey);
  void reload();

  static QString defaultFilePath();
  static QJsonObject toJson(const StreamAssignment &assignment);
  static StreamAssignment fromJson(const QJsonObject &object);

private:
  QString m_path;
  QList<StreamAssignment> m_entries;
};

QList<StreamAssignmentTarget> streamAssignmentTargets(const MediaItem &item,
                                                      const WatchOrderRecord &record);

QString streamAssignmentSeasonKey(int season);
QString streamAssignmentAniListKey(quint64 anilistId);

/// Torrent-relative parent folder of `filePath`; empty for a root-level file.
QString streamAssignmentFolderForFile(const QString &filePath);
bool streamAssignmentFolderContains(const QString &folder, const QString &filePath);
/// Distinct parent folders of the video files, root first, then case-insensitive.
QStringList streamAssignmentFolders(const QList<TorrentFileInfo> &files);
QList<TorrentFileInfo> streamAssignmentFiles(const QString &folder,
                                             const QList<TorrentFileInfo> &files);

StreamAssignment streamAssignmentFromFile(const QString &itemID,
                                          const StreamAssignmentTarget &target,
                                          const QString &source, const QString &hash,
                                          const QString &title, const QString &folder,
                                          int fileID, const QList<TorrentFileInfo> &files);

StreamAssignment streamAssignmentFromFolder(const QString &itemID,
                                            const StreamAssignmentTarget &target,
                                            const QString &source, const QString &hash,
                                            const QString &title, const QString &folder,
                                            const QList<TorrentFileInfo> &files);
