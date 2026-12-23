#pragma once

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QString>

// Single track item data model.

struct TrackItem {
  QString filePath;
  QString canonicalPath;
  QString title;
  QString artist;
  QString album;
  QString genre;
  int year = 0;
  int trackNumber = 0;
  qint64 durationMs = 0;
  qint64 lastModifiedTime = 0;
  bool isFolderHidden = false;
  bool isInPlaylist = false;
  bool isTrashed = false;
  QString trashPath;

  QString displayTitle() const {
    if (!title.trimmed().isEmpty()) {
      return title;
    }
    const QString base = QFileInfo(filePath).completeBaseName();
    return base.isEmpty() ? filePath : base;
  }

  static QString formatDuration(qint64 ms) {
    if (ms <= 0) {
      return QStringLiteral("0:00");
    }
    const qint64 totalSeconds = ms / 1000;
    const qint64 minutes = totalSeconds / 60;
    const qint64 seconds = totalSeconds % 60;
    return QStringLiteral("%1:%2")
        .arg(minutes)
        .arg(seconds, 2, 10, QLatin1Char('0'));
  }

  static QString formatDate(qint64 epochMs) {
    if (epochMs <= 0) {
      return QString();
    }
    const QDate date = QDateTime::fromMSecsSinceEpoch(epochMs).date();
    const QDate today = QDate::currentDate();
    if (date == today) {
      return QStringLiteral("Today");
    }
    if (date == today.addDays(-1)) {
      return QStringLiteral("Yesterday");
    }
    return date.toString(QStringLiteral("yyyy-MM-dd"));
  }

  static QString formatDateTime(qint64 epochMs) {
    if (epochMs <= 0) {
      return QString();
    }
    return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
  }
};

inline bool trackMatchesResolvedPath(const TrackItem &track, const QString &cleanPath,
                                    const QString &canonicalPath) {
  const auto matches = [&](const QString &candidate) {
    if (candidate.isEmpty()) {
      return false;
    }
    const QString cleaned = QDir::cleanPath(candidate);
    return cleaned == cleanPath ||
           (!canonicalPath.isEmpty() && cleaned == canonicalPath);
  };
  return matches(track.filePath) || matches(track.canonicalPath);
}
