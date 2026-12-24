#pragma once

#include <QDateTime>
#include <QString>

#include <QtGlobal>

// Watch-history entry data model.

struct HistoryEntry {
  QString rawPath;
  QString fileName;
  QString directory;
  bool exists = false;
  bool isIncomplete = false;
  QDateTime timestamp = {};

  /// Torrent stream; the stored release/file index lets a click resume it.
  bool isTorrent = false;
  QString itemID = {};
  QString torrentSource = {};
  QString torrentHash = {};
  qint64 torrentFileID = 0;
  QString torrentFileName = {};
  double torrentPositionSeconds = 0;
  int season = 0;
  int episode = 0;
};
