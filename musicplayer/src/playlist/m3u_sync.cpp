#include "m3u_sync.h"

#include <common-qt/prelude.h>
#include <QFileDevice>
#include <QTextStream>

QString M3uSync::sanitizePath(const QString &rawPath) {
  QString path = rawPath.trimmed();
  path.replace('\\', '/');
  if (path.startsWith(QLatin1String("file://"))) {
    path = QUrl(path).toLocalFile();
  }
  // Strip standard Android storage mounts as handled in playlist_exporter.py
  static const QRegularExpression androidStorageRegex(
      QStringLiteral("^(?:/storage/emulated/0/|storage/emulated/0/|/sdcard/|sdcard/|"
                     "primary/|primary:|/storage/[^/]+/|[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}/)"));
  path.remove(androidStorageRegex);
  return QDir::cleanPath(path);
}

QString M3uSync::makeRelative(const QString &filePath, const QString &baseDir) {
  if (baseDir.isEmpty()) {
    return filePath;
  }
  return QDir(baseDir).relativeFilePath(filePath);
}

QByteArray M3uSync::m3u8Content(const QList<TrackItem> &tracks, const QString &baseDir,
                                bool useRelative, qint64 xspfMtimeMs, const QString &hostname) {
  QString content;
  content.reserve(tracks.size() * 96);
  content += QStringLiteral("#EXTM3U\n");
  if (xspfMtimeMs > 0) {
    content +=
        QStringLiteral("#QL_XSPF_MTIME: %1\n").arg(QString::number(xspfMtimeMs / 1000.0, 'f', 6));
  }
  if (!hostname.isEmpty()) {
    content += QStringLiteral("#QL_EXPORT_HOSTNAME: %1\n").arg(hostname);
  }

  for (const TrackItem &track : tracks) {
    const qint64 sec = track.durationMs > 0 ? (track.durationMs / 1000) : -1;
    const QString artistTitle = track.artist.isEmpty()
                                    ? track.displayTitle()
                                    : (track.artist + QStringLiteral(" - ") + track.displayTitle());
    content += QStringLiteral("#EXTINF:%1,%2\n").arg(sec).arg(artistTitle);

    QString path = track.filePath.isEmpty() ? track.canonicalPath : track.filePath;
    if (useRelative && !baseDir.isEmpty()) {
      path = makeRelative(path, baseDir);
    }
    content += path;
    content += QLatin1Char('\n');
  }
  return content.toUtf8();
}

bool M3uSync::exportM3u8(const QString &m3uPath, const QList<TrackItem> &tracks,
                         const QString &baseDir, bool useRelative, qint64 xspfMtimeMs,
                         const QString &hostname) {
  const QByteArray encoded = m3u8Content(tracks, baseDir, useRelative, xspfMtimeMs, hostname);

  QDir().mkpath(QFileInfo(m3uPath).dir().absolutePath());

  QFile existing(m3uPath);
  if (existing.open(QIODevice::ReadOnly) && existing.readAll() == encoded) {
    // Content is unchanged. Only align the timestamp when it has drifted, so
    // file watchers and Box do not see a pointless modification.
    if (xspfMtimeMs > 0) {
      const qint64 physical = QFileInfo(m3uPath).lastModified().toMSecsSinceEpoch();
      if (qAbs(physical - xspfMtimeMs) >= 1000) {
        QFile touch(m3uPath);
        if (touch.open(QIODevice::ReadWrite)) {
          touch.setFileTime(QDateTime::fromMSecsSinceEpoch(xspfMtimeMs),
                            QFileDevice::FileModificationTime);
        }
      }
    }
    return true;
  }

  QSaveFile file(m3uPath);
  if (!file.open(QIODevice::WriteOnly)) {
    return false;
  }
  if (file.write(encoded) != encoded.size() || !file.commit()) {
    return false;
  }

  if (xspfMtimeMs > 0) {
    QFile touch(m3uPath);
    if (touch.open(QIODevice::ReadWrite)) {
      touch.setFileTime(QDateTime::fromMSecsSinceEpoch(xspfMtimeMs),
                        QFileDevice::FileModificationTime);
    }
  }

  return true;
}

QList<QString> M3uSync::importM3u8(const QString &m3uPath, const QString &baseDir) {
  QFile file(m3uPath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return {};
  }

  QList<QString> paths;
  QTextStream in(&file);
  const QString effectiveBase = baseDir.isEmpty() ? QFileInfo(m3uPath).absolutePath() : baseDir;

  while (!in.atEnd()) {
    QString line = in.readLine().trimmed();
    if (line.isEmpty() || line.startsWith('#')) {
      continue;
    }

    QString sanitized = sanitizePath(line);
    if (!QFileInfo(sanitized).isAbsolute()) {
      sanitized = QDir(effectiveBase).filePath(sanitized);
    }
    paths.append(QDir::cleanPath(sanitized));
  }
  return paths;
}

M3uSync::Metadata M3uSync::readMetadata(const QString &m3uPath) {
  Metadata metadata;
  QFile file(m3uPath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return metadata;
  }

  QTextStream in(&file);
  while (!in.atEnd()) {
    const QString line = in.readLine().trimmed();
    if (line.startsWith(QLatin1String("#QL_XSPF_MTIME:")) ||
        line.startsWith(QLatin1String("#MP_XSPF_MTIME:"))) {
      const QString value = line.section(QLatin1Char(':'), 1).trimmed();
      bool ok = false;
      const double seconds = value.toDouble(&ok);
      if (ok) {
        metadata.xspfMtimeMs = qRound64(seconds * 1000.0);
      }
    } else if (line.startsWith(QLatin1String("#QL_EXPORT_HOSTNAME:")) ||
               line.startsWith(QLatin1String("#MP_EXPORT_HOSTNAME:"))) {
      metadata.hostname = line.section(QLatin1Char(':'), 1).trimmed();
    }
  }
  return metadata;
}
