#pragma once

// Helpers shared by the musicplayer filter and playlist test suites.

#include "models/playlist_manager.h"
#include "models/track_model.h"

#include <common-qt/file_mtime_guard.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>

namespace musicplayer_test {

inline bool setFileMtime(const QString &path, qint64 epochMs) {
  return CommonUi::PathUtils::setFileModificationTime(path,
                                                      QDateTime::fromMSecsSinceEpoch(epochMs));
}

inline bool appendLine(const QString &path, const QString &line) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
    return false;
  }
  return file.write((line + QLatin1Char('\n')).toUtf8()) > 0;
}

inline bool writeText(const QString &path, const QByteArray &content) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  return file.write(content) == content.size();
}

inline QByteArray readAllBytes(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return file.readAll();
}

/// Points the per-machine sync state and the backup directory at this test's
/// own temporary tree.
inline void useTempXdgDirs(const QString &tempPath) {
  qputenv("XDG_CONFIG_HOME", QDir(tempPath).filePath(QStringLiteral("config")).toUtf8());
  qputenv("XDG_DATA_HOME", QDir(tempPath).filePath(QStringLiteral("share")).toUtf8());
}

inline QStringList backupFileNames() {
  return QDir(qEnvironmentVariable("XDG_DATA_HOME") +
              QStringLiteral("/musicplayer/playlist-backups"))
      .entryList(QDir::Files, QDir::Name);
}

/// The files the sync writes are text; tests read them as bytes and compare
/// them with each other, so text searches go through this.
inline QString fileText(const QString &path) {
  return QString::fromUtf8(readAllBytes(path));
}

inline TrackItem makeTrack(const QString &path, const QString &title) {
  TrackItem track;
  track.filePath = path;
  track.title = title;
  return track;
}

/// A PlaylistManager wired to its own temporary storage, export and XDG dirs.
struct SyncFixture {
  QTemporaryDir temp;
  const QString storage;
  const QString exportDir;
  PlaylistManager manager;

  SyncFixture()
      : storage(temp.filePath(QStringLiteral("playlists"))),
        exportDir(temp.filePath(QStringLiteral("export"))) {
    QVERIFY(temp.isValid());
    QDir().mkpath(storage);
    QDir().mkpath(exportDir);
    useTempXdgDirs(temp.path());
    manager.setStorageDirectory(storage);
    manager.setExportDirectory(exportDir);
    manager.setExportRelative(false);
  }

  QString xspfPath(const QString &name) const {
    return QDir(storage).filePath(name + QStringLiteral(".xspf"));
  }
  QString m3uPath(const QString &name) const {
    return QDir(exportDir).filePath(name + QStringLiteral(".m3u8"));
  }
};



inline void writeWholeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(file.write(bytes), bytes.size());
}

/// A higher revision plus an element this build does not read.
inline QByteArray playlistFromANewerBuild(const QByteArray &declaredRevision) {
  return "<?xml version=\"1.0\"?>\n<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n"
         "<title>Mix</title>\n<meta rel=\"" +
         XspfHandler::dataRevisionRel().toUtf8() + "\">" + declaredRevision +
         "</meta>\n<trackList><track><location>/music/a.mp3</location><title>A</title>"
         "<meta rel=\"urn:dotfiles:musicplayer:bpm\">120</meta></track></trackList></playlist>";
}


} // namespace musicplayer_test
