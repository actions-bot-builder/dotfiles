#include "media/torrentresume.h"
#include <common-qt/prelude.h>

#include "media/playbackresolver.h"
#include "media/torrenthistory.h"
#include "media/torrentmetadata.h"
#include "media/torrentstreamclient.h"
#include "media/torrentstreammanager.h"

#include <common-qt/media_filename_parser.h>


namespace {

constexpr int kMetadataPollIntervalMs = 500;
constexpr int kMaxMetadataPolls = 60; // 30 s, enough for a slow magnet

QString baseName(const QString &path) {
  return QFileInfo(QDir::fromNativeSeparators(path)).fileName();
}

} // namespace

TorrentResume::TorrentResume(TorrentStreamManager *manager, Request request, Done done)
    : QObject(manager), m_manager(manager), m_request(std::move(request)), m_done(std::move(done)) {
  m_hash = TorrentStreamClient::infoHash(m_request.hash);
  if (m_hash.isEmpty()) {
    m_hash = TorrentStreamClient::infoHash(m_request.source);
  }
}

void TorrentResume::play(TorrentStreamManager *manager, const Request &request, Done done) {
  if (!manager) {
    if (done) {
      done(false, QStringLiteral("The watchlist daemon is not available."));
    }
    return;
  }
  auto *resume = new TorrentResume(manager, request, std::move(done));
  resume->start();
}

void TorrentResume::start() {
  // The file name is the last-watched truth; the stored id may be stale (a
  // daemon that records ids from a different stream URL, or a release whose
  // files were reordered). Only a request with neither can be resumed.
  if ((m_request.fileID <= 0 && m_request.fileName.trimmed().isEmpty()) ||
      (m_request.source.trimmed().isEmpty() && m_hash.isEmpty())) {
    finish(false, QStringLiteral("The saved torrent is missing its file reference."));
    return;
  }
  m_manager->ensureRunning([this](bool ok, const QString &error) {
    if (!ok) {
      finish(false, error);
      return;
    }
    addTorrent();
  });
}

void TorrentResume::addTorrent() {
  const QString input = m_request.source.trimmed().isEmpty() ? m_hash : m_request.source.trimmed();
  auto done = [this](bool ok, const QJsonObject &status, const QString &error) {
    handleAdd(ok, status, error);
  };
  if (QFileInfo(input).isFile()) {
    m_manager->client()->addTorrentFile(input, m_request.title, done);
  } else {
    m_manager->client()->addTorrent(input, m_request.title, done);
  }
}

void TorrentResume::handleAdd(bool ok, const QJsonObject &status, const QString &error) {
  if (!ok) {
    finish(false, error);
    return;
  }
  const QString hash = status.value(QStringLiteral("hash")).toString();
  if (!hash.isEmpty()) {
    m_hash = hash;
  }
  if (TorrentStreamClient::parseFileStats(status).isEmpty()) {
    m_pollAttempts = 0;
    pollMetadata();
    return;
  }
  const QList<TorrentFileInfo> files = TorrentStreamClient::parseFileStats(status);
  int fileID = 0;
  QString filePath;
  // Match the recorded file before trusting the numeric id: the id can outlive
  // the release metadata that gave it meaning, and then it points at another
  // episode (usually the first file in the torrent).
  const QString wantedPath = QDir::fromNativeSeparators(m_request.fileName).trimmed();
  for (const TorrentFileInfo &file : files) {
    if (!wantedPath.isEmpty() &&
        QDir::fromNativeSeparators(file.path).compare(wantedPath, Qt::CaseInsensitive) == 0) {
      fileID = file.id;
      filePath = file.path;
      break;
    }
  }
  if (fileID <= 0 && !m_request.fileName.isEmpty()) {
    const QString wantedName = baseName(m_request.fileName);
    for (const TorrentFileInfo &file : files) {
      if (baseName(file.path).compare(wantedName, Qt::CaseInsensitive) == 0) {
        fileID = file.id;
        filePath = file.path;
        break;
      }
    }
  }
  if (fileID <= 0) {
    const int wanted = static_cast<int>(m_request.fileID);
    for (const TorrentFileInfo &file : files) {
      if (file.id == wanted) {
        fileID = file.id;
        filePath = file.path;
        break;
      }
    }
  }
  if (fileID <= 0) {
    // A reassigned release: fall back to the episode, then the largest video.
    const QString code = TorrentMeta::episodeCode(m_request.fileName);
    fileID = TorrentStreamClient::chooseFile(files, code);
  }
  if (fileID <= 0) {
    finish(false, QStringLiteral("The release no longer contains that episode."));
    return;
  }
  playResolved(status, fileID, filePath);
}

void TorrentResume::pollMetadata() {
  if (++m_pollAttempts > kMaxMetadataPolls) {
    finish(false, QStringLiteral("Timed out waiting for the torrent metadata."));
    return;
  }
  const QString hash = m_hash;
  m_manager->client()->getTorrent(hash, [this, hash](bool ok, const QJsonObject &status,
                                                     const QString &error) {
    if (ok && !TorrentStreamClient::parseFileStats(status).isEmpty()) {
      handleAdd(true, status, QString());
      return;
    }
    if (!ok && !error.isEmpty() && m_pollAttempts > 4) {
      finish(false, error);
      return;
    }
    QTimer::singleShot(kMetadataPollIntervalMs, this, [this]() { pollMetadata(); });
  });
}

void TorrentResume::playResolved(const QJsonObject &status, int fileID, const QString &filePath) {
  QString path = filePath;
  if (path.isEmpty()) {
    for (const TorrentFileInfo &file : TorrentStreamClient::parseFileStats(status)) {
      if (file.id == fileID) {
        path = file.path;
        break;
      }
    }
  }
  if (path.isEmpty() || m_hash.isEmpty()) {
    finish(false, QStringLiteral("The release no longer contains that episode."));
    return;
  }

  const QUrl url = m_manager->client()->streamUrl(m_hash, fileID, path);
  const QString displayTitle =
      m_request.title.trimmed().isEmpty() ? baseName(path) : m_request.title.trimmed();
  const QString source = m_request.source.trimmed().isEmpty() ? m_hash : m_request.source.trimmed();
  const QList<TorrentFileInfo> files = TorrentStreamClient::parseFileStats(status);
  QStringList candidatePaths;
  for (const TorrentFileInfo &candidate : files) {
    candidatePaths.append(candidate.path);
  }
  const QString nextTorrentFile =
      CommonUi::MediaFilenameParser::findNextEpisodeFile(path, candidatePaths);
  const auto nextFile = std::find_if(files.cbegin(), files.cend(),
                                     [&nextTorrentFile](const TorrentFileInfo &candidate) {
                                       return candidate.path == nextTorrentFile;
                                     });
  const QString nextStreamUrl =
      nextFile == files.cend()
          ? QString()
          : m_manager->client()->streamUrl(m_hash, nextFile->id, nextFile->path).toString();

  QProcess *player = PlaybackResolver::openStreamInMpv(
      url.toString(), displayTitle, m_request.itemID, m_manager, m_request.positionSeconds,
      source, path, nextStreamUrl, nextTorrentFile);
  if (!player) {
    finish(false, QStringLiteral("mpv could not be started. Is it installed and on PATH?"));
    return;
  }
  connect(player, &QProcess::finished, this, [this]() { finish(true, QString()); });
  connect(player, &QProcess::finished, player, &QObject::deleteLater);

  TorrentHistoryEntry entry;
  entry.hash = m_hash;
  entry.title = displayTitle;
  entry.source = source;
  entry.itemID = m_request.itemID;
  entry.lastUsed = QDateTime::currentDateTimeUtc();
  entry.lastFileID = fileID;
  entry.lastFileName = path;
  if (m_request.positionSeconds > 0) {
    entry.lastPosition = m_request.positionSeconds;
  }
  const TorrentMeta::Episode episode = TorrentMeta::episodeFromPath(path);
  entry.lastSeason = episode.season;
  entry.lastEpisode = episode.episode;
  qint64 total = 0;
  for (const TorrentFileInfo &file : files) {
    entry.files.append(TorrentHistoryFile{file.id, file.path, file.length});
    total += file.length;
  }
  entry.totalSize = total;
  if (!TorrentHistory().remember(entry)) {
    m_historySaveError =
        QStringLiteral("Playback started, but the torrent history could not be saved.");
  }

}

void TorrentResume::finish(bool ok, const QString &error) {
  if (m_finished) {
    return;
  }
  m_finished = true;
  if (m_done) {
    m_done(ok, ok && !m_historySaveError.isEmpty() ? m_historySaveError : error);
  }
  deleteLater();
}
