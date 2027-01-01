#include "streaming/dialog/streamdialog.h"
#include "streaming/streamcontroller.h"

#include <common-qt/prelude.h>
#include <common-qt/ui.h>
#include "media/media_prelude.h"
#include "streaming/core/torrentstreamclient.h"

#include <common-qt/media_filename_parser.h>
#include <common-qt/widgets.h>

#include <QDateTime>
#include <QLayout>
#include <QTimer>
#include <QSizePolicy>
#include <QStandardItem>


#include "streaming/dialog/streamdialoginternal.h"

using namespace streamdialog_detail;

void StreamDialog::chooseTorrentFile() {
  const QString path = QFileDialog::getOpenFileName(
      this, QStringLiteral("Choose a torrent file"), QString(),
      QStringLiteral("Torrent files (*.torrent);;All files (*)"));
  if (path.isEmpty()) {
    return;
  }
  m_linkEdit->setText(path);
  playFromInput();
}

QString StreamDialog::sourceFromInput() const {
  return m_linkEdit ? m_linkEdit->text().trimmed() : QString();
}

bool StreamDialog::inputLooksLoadable(const QString &input) const {
  return isMagnetOrHash(input) || QFileInfo(input).isFile();
}

void StreamDialog::playFromInput() {
  const QString input = sourceFromInput();
  if (m_files->isVisible() && m_files->currentIndex().isValid() && !input.isEmpty() &&
      input == m_loadedInput) {
    playSelectedFile();
    return;
  }
  if (input.isEmpty()) {
    setStatus(QStringLiteral("Paste a magnet link, an infohash or a .torrent file first."), true);
    return;
  }
  if (!inputLooksLoadable(input)) {
    setStatus(QStringLiteral("Torrent file not found: %1").arg(input), true);
    return;
  }

  resetFiles();
  const quint64 loadGeneration = m_loadGeneration;
  setBusy(true);
  setStatus(QStringLiteral("Connecting to watchlistd…"));
  QPointer<StreamDialog> self(this);
  m_controller->ensureRunning([this, self, input, loadGeneration](bool ok, const QString &error) {
    if (!self || loadGeneration != m_loadGeneration) {
      return;
    }
    if (!ok) {
      setBusy(false);
      setStatus(error, true);
      return;
    }
    addTorrentLink(input, true);
  });
}

void StreamDialog::addTorrentLink(const QString &input, bool autoPlay, const QString &title) {
  // Drop the old file list and hash before the new add call returns, so a
  // click on a stale file row can never ask for that id in the new torrent.
  resetFiles();
  const quint64 loadGeneration = m_loadGeneration;
  m_loadedInput = QFileInfo(input).isFile() ? QFileInfo(input).absoluteFilePath() : input;
  m_loadedTitle = title.trimmed().isEmpty() ? m_title : title.trimmed();
  setStatus(QStringLiteral("Fetching torrent metadata…"));
  QPointer<StreamDialog> self(this);
  auto done = [this, self, autoPlay, loadGeneration](bool ok, const QJsonObject &status,
                                                    const QString &error) {
    if (!self || loadGeneration != m_loadGeneration) {
      return;
    }
    if (!ok) {
      setBusy(false);
      setStatus(error, true);
      setAssignmentMessage(error, true);
      m_pendingFileID = 0;
      m_pendingPosition = 0;
      return;
    }
    m_status = status;
    QString hash = status.value(QStringLiteral("hash")).toString();
    if (hash.isEmpty()) {
      hash = TorrentStreamClient::infoHash(m_loadedInput);
    }
    if (hash.isEmpty()) {
      setBusy(false);
      setStatus(QStringLiteral("watchlistd did not return an info hash. Check that the magnet is "
                               "a BitTorrent v1 link."),
                true);
      m_pendingFileID = 0;
      m_pendingPosition = 0;
      return;
    }
    m_hash = hash;
    m_loadedTitle = statusTitle(status);
    if (!TorrentStreamClient::parseFileStats(status).isEmpty()) {
      showFiles(status, autoPlay);
    } else {
      m_pollAttempts = 0;
      pollTorrent(hash, autoPlay, loadGeneration);
    }
  };

  const QString torrentTitle = m_loadedTitle.isEmpty() ? m_title : m_loadedTitle;
  m_controller->addTorrent(m_loadedInput, torrentTitle, done);
}

void StreamDialog::pollTorrent(const QString &hash, bool autoPlay, quint64 loadGeneration) {
  if (loadGeneration != m_loadGeneration) {
    return;
  }
  constexpr int kMaxPolls = 90; // 45 s at 500 ms
  if (++m_pollAttempts > kMaxPolls) {
    setBusy(false);
    setStatus(QStringLiteral(
                  "Timed out waiting for metadata. The torrent may have no peers yet; try another "
                  "release or check the VPN/proxy."),
              true);
    m_pendingFileID = 0;
    m_pendingPosition = 0;
    return;
  }
  setStatus(QStringLiteral("Waiting for metadata… (%1 s)").arg(m_pollAttempts / 2));

  QPointer<StreamDialog> self(this);
  m_controller->fetchTorrent(
      hash, [this, self, hash, autoPlay, loadGeneration](bool ok, const QJsonObject &status,
                                                         const QString &) {
    if (!self || loadGeneration != m_loadGeneration) {
      return;
    }
    if (ok && !TorrentStreamClient::parseFileStats(status).isEmpty()) {
      showFiles(status, autoPlay);
      return;
    }
    QTimer::singleShot(500, this, [this, hash, autoPlay, loadGeneration]() {
      pollTorrent(hash, autoPlay, loadGeneration);
    });
  });
}

void StreamDialog::rebuildFileTree(const QList<TorrentFileInfo> &files) {
  m_fileModel->clear();
  m_fileModel->setColumnCount(2);
  m_fileItems.clear();
  m_files->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_files->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);

  const QIcon folderIcon = CommonUi::Icons::themeIcon(
      {QStringLiteral("folder-video"), QStringLiteral("folder")}, QStyle::SP_DirIcon);
  const QIcon videoIcon = CommonUi::Icons::video();

  QHash<QString, QStandardItem *> folders;
  QHash<QString, QStandardItem *> folderSizeItems;
  QHash<QString, qint64> folderSizes;

  for (const TorrentFileInfo &file : files) {
    const QString path = QDir::fromNativeSeparators(file.path);
    const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
      continue;
    }

    QStandardItem *parent = nullptr;
    QString prefix;
    for (int part = 0; part + 1 < parts.size(); ++part) {
      prefix = prefix.isEmpty() ? parts.at(part) : prefix + QLatin1Char('/') + parts.at(part);
      QStandardItem *folder = folders.value(prefix);
      if (!folder) {
        folder = new QStandardItem(folderIcon, parts.at(part));
        folder->setEditable(false);
        folder->setData(prefix, MediaTreeModel::FullPathRole);
        folder->setData(false, MediaTreeModel::IsMediaRole);
        folder->setToolTip(QDir::toNativeSeparators(prefix));
        auto *sizeItem = new QStandardItem();
        sizeItem->setEditable(false);
        sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        QList<QStandardItem *> row{folder, sizeItem};
        if (parent) {
          parent->appendRow(row);
        } else {
          m_fileModel->appendRow(row);
        }
        folders.insert(prefix, folder);
        folderSizeItems.insert(prefix, sizeItem);
      }
      folderSizes[prefix] += file.length;
      parent = folder;
    }

    const QString name = parts.last();
    auto *nameItem = new QStandardItem(videoIcon, name);
    nameItem->setEditable(false);
    nameItem->setData(file.id, Qt::UserRole);
    nameItem->setData(path, MediaTreeModel::FullPathRole);
    nameItem->setData(true, MediaTreeModel::IsMediaRole);
    nameItem->setToolTip(QStringLiteral("%1\n%2")
                             .arg(QDir::toNativeSeparators(path),
                                  CommonUi::PathUtils::formatBytes(
                                      static_cast<quint64>(file.length))));
    auto *sizeItem = new QStandardItem(CommonUi::PathUtils::formatBytes(
        static_cast<quint64>(file.length)));
    sizeItem->setEditable(false);
    sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    QList<QStandardItem *> row{nameItem, sizeItem};
    if (parent) {
      parent->appendRow(row);
    } else {
      m_fileModel->appendRow(row);
    }
    m_fileItems.insert(file.id, nameItem);
  }

  for (auto it = folderSizeItems.cbegin(); it != folderSizeItems.cend(); ++it) {
    it.value()->setText(CommonUi::PathUtils::formatBytes(
        static_cast<quint64>(folderSizes.value(it.key()))));
  }
  m_files->sortByColumn(0, Qt::AscendingOrder);
}

void StreamDialog::focusFile(int fileId) {
  QStandardItem *item = m_fileItems.value(fileId);
  if (!item) {
    return;
  }
  QModelIndex index = item->index().siblingAtColumn(0);
  for (QModelIndex parent = index.parent(); parent.isValid(); parent = parent.parent()) {
    m_files->expand(parent);
  }
  m_files->setCurrentIndex(index);
  m_files->scrollTo(index, QAbstractItemView::PositionAtCenter);
}

int StreamDialog::selectedFileId() const {
  if (!m_fileModel || !m_files) {
    return 0;
  }
  QStandardItem *item = m_fileModel->itemFromIndex(m_files->currentIndex().siblingAtColumn(0));
  if (!item) {
    return 0;
  }
  if (item->data(MediaTreeModel::IsMediaRole).toBool()) {
    return item->data(Qt::UserRole).toInt();
  }

  const QString folder = item->data(MediaTreeModel::FullPathRole).toString();
  QList<TorrentFileInfo> videos;
  for (const TorrentFileInfo &file : TorrentStreamClient::parseFileStats(m_status)) {
    if (TorrentStreamClient::isVideoFile(file.path) &&
        streamAssignmentFolderContains(folder, file.path)) {
      videos.append(file);
    }
  }
  const int chosen = TorrentStreamClient::chooseFile(videos, m_episodeHint);
  return chosen > 0 ? chosen : 0;
}

void StreamDialog::showFiles(const QJsonObject &status, bool autoPlay) {
  m_torrentLoadedInServer = true;
  m_status = status;
  const QString hash = status.value(QStringLiteral("hash")).toString();
  if (!hash.isEmpty()) {
    m_hash = hash;
  }
  if (!statusTitle(status).isEmpty()) {
    m_loadedTitle = statusTitle(status);
    m_heading->setText(QStringLiteral("Stream “%1”").arg(m_loadedTitle));
  }
  QList<TorrentFileInfo> files = TorrentStreamClient::parseFileStats(status);
  std::sort(files.begin(), files.end(),
            [](const TorrentFileInfo &left, const TorrentFileInfo &right) {
              return left.path.compare(right.path, Qt::CaseInsensitive) < 0;
            });

  rebuildFileTree(files);
  m_filterEdit->setVisible(files.size() > 1);
  setFileAreaVisible(true);
  m_filterEdit->clear();
  applyFileFilter(m_filterEdit->text());

  const int preferred = m_pendingFileID > 0
                            ? m_pendingFileID
                            : TorrentStreamClient::chooseFile(files, m_episodeHint);
  focusFile(preferred);
  const bool historySaved = rememberCurrentTorrent(preferred, m_pendingPosition);
  setBusy(false);
  refreshTargets(false);
  refreshAssignmentEditor();

  if (m_pendingFileID > 0) {
    const int fileID = m_pendingFileID;
    const double position = m_pendingPosition;
    m_pendingFileID = 0;
    m_pendingPosition = 0;
    playFile(fileID, position);
    return;
  }
  if (!historySaved) {
    setStatus(QStringLiteral("The torrent history could not be saved."), true);
  }

  int videoCount = 0;
  for (const TorrentFileInfo &file : files) {
    if (TorrentStreamClient::isVideoFile(file.path)) {
      ++videoCount;
    }
  }
  if (videoCount == 0) {
    setStatus(QStringLiteral("No video file was recognized; choose the file to play."));
    return;
  }
  if (!autoPlay) {
    setStatus(QStringLiteral("Choose the file to play (%1 video files).").arg(videoCount));
    return;
  }
  if (videoCount == 1) {
    setStatus(QStringLiteral("Starting playback…"));
    QTimer::singleShot(0, this, [this, preferred]() { playFile(preferred); });
    return;
  }
  setStatus(QStringLiteral("Choose the file to play (%1 video files).").arg(videoCount));
}

void StreamDialog::playSelectedFile() {
  const int fileId = selectedFileId();
  if (fileId <= 0) {
    setStatus(QStringLiteral("Choose a file or a folder with a video first."), true);
    return;
  }
  double startSeconds = 0;
  if (fileId == m_currentEpisodeFileID && m_currentEpisodePosition > 0) {
    startSeconds = m_currentEpisodePosition;
  }
  playFile(fileId, startSeconds);
}

void StreamDialog::playFile(int fileId, double startSeconds) {
  const QList<TorrentFileInfo> files = TorrentStreamClient::parseFileStats(m_status);
  const auto file = std::find_if(files.cbegin(), files.cend(),
                                 [fileId](const TorrentFileInfo &candidate) {
                                   return candidate.id == fileId;
                                 });
  if (file == files.cend() || m_hash.isEmpty()) {
    setBusy(false);
    setStatus(QStringLiteral("That file is no longer part of the torrent."), true);
    return;
  }

  const QUrl url = m_controller->streamUrl(m_hash, file->id, file->path);
  const QString displayTitle = m_loadedTitle.isEmpty() ? QFileInfo(file->path).fileName()
                                                       : m_loadedTitle;
  const QString torrentSource = sourceForHash(m_hash);
  QStringList candidatePaths;
  for (const TorrentFileInfo &candidate : files) {
    candidatePaths.append(candidate.path);
  }
  const QString nextTorrentFile =
      CommonUi::MediaFilenameParser::findNextEpisodeFile(file->path, candidatePaths);
  const auto nextFile = std::find_if(files.cbegin(), files.cend(),
                                     [&nextTorrentFile](const TorrentFileInfo &candidate) {
                                       return candidate.path == nextTorrentFile;
                                     });
  const QString nextStreamUrl =
      nextFile == files.cend()
          ? QString()
          : m_controller->streamUrl(m_hash, nextFile->id, nextFile->path).toString();

  // Move the current-episode markers as soon as the file is chosen, so the
  // double-click lands on that row in the tree even while mpv is starting.
  m_currentEpisodeFileID = fileId;
  m_currentEpisodePosition = startSeconds;
  markFileAsCurrent(fileId);
  markTargetChild(fileId);
  refreshTargets(false);

  stopCurrentPlayer();
  m_playbackTitle = displayTitle;
  m_playbackResumeAt = humanPosition(startSeconds);
  m_playbackFileSize = file->length;
  m_playbackLastBytes = 0;
  m_playbackLastPollMs = 0;
  m_playbackBytesPerSecond = 0;
  QProcess *player =
      m_controller
          ? m_controller->openStreamInMpv(url.toString(), displayTitle, m_itemID, startSeconds,
                                          torrentSource, file->path, nextStreamUrl,
                                          nextTorrentFile)
          : nullptr;
  if (!player) {
    setBusy(false);
    setStatus(QStringLiteral("mpv could not be started. Is it installed and on PATH?"), true);
    return;
  }
  m_player = player;
  connect(player, &QProcess::finished, player, &QObject::deleteLater);
  connect(player, &QProcess::finished, this,
          [this, player, displayTitle](int exitCode, QProcess::ExitStatus exitStatus) {
            if (m_player != player) {
              return;
            }
            stopPlaybackPolling();
            m_player = nullptr;
            if (exitStatus == QProcess::CrashExit || exitCode != 0) {
              setStatus(QStringLiteral("mpv exited (%1) for “%2”.").arg(exitCode).arg(displayTitle),
                        true);
            } else {
              setStatus(QStringLiteral("mpv closed for “%1”.").arg(displayTitle));
            }
          });
  connect(player, &QProcess::errorOccurred, this,
          [this, player, displayTitle](QProcess::ProcessError error) {
            if (m_player != player || error == QProcess::Crashed) {
              return;
            }
            stopPlaybackPolling();
            setStatus(QStringLiteral("mpv stopped while playing “%1” (%2).")
                          .arg(displayTitle, QString::number(static_cast<int>(error))),
                      true);
          });
  const bool historySaved = rememberCurrentTorrent(fileId, startSeconds);
  setBusy(false);
  if (player->state() == QProcess::NotRunning) {
    const int code = player->exitCode();
    m_player = nullptr;
    player->deleteLater();
    setStatus(QStringLiteral("mpv exited (%1) for “%2”.").arg(code).arg(displayTitle), true);
    return;
  }
  PlaybackFeedback initial;
  initial.title = m_playbackTitle;
  initial.resumeAt = m_playbackResumeAt;
  QString statusText = playbackFeedbackText(initial);
  if (!historySaved) {
    statusText += QStringLiteral(" The torrent history could not be saved.");
  }
  setStatus(statusText, !historySaved);
  if (!m_playbackTimer) {
    m_playbackTimer = new QTimer(this);
    m_playbackTimer->setInterval(1000);
    connect(m_playbackTimer, &QTimer::timeout, this, &StreamDialog::pollPlaybackStatus);
  }
  m_playbackTimer->start();
  QTimer::singleShot(0, this, [this]() { pollPlaybackStatus(); });
}

void StreamDialog::pollPlaybackStatus() {
  if (!m_player || !m_controller || m_hash.isEmpty()) {
    return;
  }
  const QString hash = m_hash;
  QPointer<StreamDialog> self(this);
  m_controller->fetchTorrent(
      hash, [this, self, hash](bool ok, const QJsonObject &status, const QString &error) {
        if (!self || !m_player || hash.compare(m_hash, Qt::CaseInsensitive) != 0) {
          return;
        }
        PlaybackFeedback feedback;
        feedback.title = m_playbackTitle;
        feedback.resumeAt = m_playbackResumeAt;
        if (!ok) {
          setStatus(playbackFeedbackText(feedback) + QStringLiteral(" (%1)").arg(error),
                    true);
          return;
        }
        feedback.statusKnown = true;
        feedback.progressSupported = status.contains(QStringLiteral("bytes_completed")) ||
                                     status.contains(QStringLiteral("active_peers")) ||
                                     status.contains(QStringLiteral("readers"));
        feedback.bytesCompleted = playbackStatusInt(status, QStringLiteral("bytes_completed"));
        feedback.bytesTotal = playbackStatusInt(status, QStringLiteral("torrent_size"));
        if (feedback.bytesTotal <= 0) {
          feedback.bytesTotal = m_playbackFileSize;
        }
        feedback.activePeers = playbackStatusInt(status, QStringLiteral("active_peers"));
        feedback.totalPeers = playbackStatusInt(status, QStringLiteral("total_peers"));
        feedback.readers = static_cast<int>(playbackStatusInt(status, QStringLiteral("readers")));
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        if (m_playbackLastPollMs > 0 && nowMs > m_playbackLastPollMs &&
            feedback.bytesCompleted >= m_playbackLastBytes) {
          const double instant =
              static_cast<double>(feedback.bytesCompleted - m_playbackLastBytes) * 1000.0 /
              static_cast<double>(nowMs - m_playbackLastPollMs);
          m_playbackBytesPerSecond = m_playbackBytesPerSecond > 0.0
                                         ? m_playbackBytesPerSecond * 0.6 + instant * 0.4
                                         : instant;
        } else if (feedback.bytesCompleted == 0 && m_playbackLastBytes == 0) {
          m_playbackBytesPerSecond = 0.0;
        }
        m_playbackLastPollMs = nowMs;
        m_playbackLastBytes = feedback.bytesCompleted;
        feedback.bytesPerSecond = feedback.progressSupported ? m_playbackBytesPerSecond : 0.0;
        setStatus(playbackFeedbackText(feedback));
      });
}

void StreamDialog::stopPlaybackPolling() {
  if (m_playbackTimer) {
    m_playbackTimer->stop();
  }
  m_playbackLastPollMs = 0;
  m_playbackLastBytes = 0;
  m_playbackBytesPerSecond = 0;
}

void StreamDialog::stopCurrentPlayer() {
  stopPlaybackPolling();
  if (!m_player) {
    return;
  }
  QPointer<QProcess> player = m_player;
  m_player = nullptr;
  if (player->state() == QProcess::NotRunning) {
    return;
  }
  player->terminate();
  QTimer::singleShot(800, player, [player]() {
    if (player && player->state() != QProcess::NotRunning) {
      player->kill();
    }
  });
}

bool StreamDialog::rememberCurrentTorrent(int fileID, double positionSeconds) {
  if (m_hash.isEmpty()) {
    return true;
  }
  TorrentHistoryEntry entry;
  entry.hash = m_hash;
  entry.title = m_loadedTitle.isEmpty() ? statusTitle(m_status) : m_loadedTitle;
  entry.source = sourceForHash(m_hash);
  entry.itemID = m_itemID;
  entry.lastUsed = QDateTime::currentDateTimeUtc();
  entry.lastFileID = fileID;
  const QList<TorrentFileInfo> files = TorrentStreamClient::parseFileStats(m_status);
  qint64 total = 0;
  for (const TorrentFileInfo &file : files) {
    entry.files.append(TorrentHistoryFile{file.id, file.path, file.length});
    total += file.length;
    if (file.id == fileID) {
      entry.lastFileName = file.path;
      const TorrentMeta::Episode episode = TorrentMeta::episodeFromPath(file.path);
      entry.lastSeason = episode.season;
      entry.lastEpisode = episode.episode;
    }
  }
  if (entry.lastFileName.isEmpty()) {
    for (const StreamAssignment &assignment : m_controller->assignmentsForItem(m_itemID)) {
      if (assignment.hash.compare(m_hash, Qt::CaseInsensitive) == 0 && fileID == assignment.fileID) {
        entry.lastFileName = assignment.fileName;
        break;
      }
    }
  }
  if (positionSeconds > 0) {
    entry.lastPosition = positionSeconds;
  }
  if (total <= 0) {
    total = m_status.value(QStringLiteral("torrent_size")).toInteger();
  }
  entry.totalSize = total;
  if (entry.lastFileID <= 0) {
    entry.lastFileID = TorrentStreamClient::chooseFile(files, m_episodeHint);
  }
  if (entry.lastFileName.isEmpty() && entry.lastFileID > 0) {
    for (const TorrentFileInfo &file : files) {
      if (file.id == entry.lastFileID) {
        entry.lastFileName = file.path;
        break;
      }
    }
  }
  if (!m_controller->rememberHistory(entry)) {
    return false;
  }
  refreshRecentSources();
  return true;
}
