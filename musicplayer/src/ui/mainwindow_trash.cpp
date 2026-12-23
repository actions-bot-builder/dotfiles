#include "mainwindow.h"

#include <common-qt/core.h>
#include <common-qt/ui.h>

#include <QDir>
#include <QFile>

namespace {

class TrashTracksCommand : public QUndoCommand {
public:
  struct TrashedEntry {
    QString filePath;
    QString trashPath;
  };

  TrashTracksCommand(
      const QList<TrackItem> &tracks,
      std::function<void(const QString &path, bool isTrashed, const QString &trashPath)>
          applyCallback,
      std::function<void(const QStringList &paths)> afterTrashedCallback,
      std::function<void(const QStringList &paths)> failedCallback = {},
      std::function<QString(const QString &path)> trashPathCallback = {})
      : QUndoCommand(QStringLiteral("Move to trash")), m_applyCallback(std::move(applyCallback)),
        m_afterTrashedCallback(std::move(afterTrashedCallback)),
        m_failedCallback(std::move(failedCallback)),
        m_trashPathCallback(std::move(trashPathCallback)) {
    for (const auto &t : tracks) {
      m_entries.append({t.filePath, t.trashPath});
    }
  }

  void redo() override {
    QStringList trashedPaths;
    QStringList failedPaths;
    for (auto &entry : m_entries) {
      QString pathInTrash;
      const bool trashed = QFile::moveToTrash(entry.filePath, &pathInTrash);
      if (!trashed) {
        if (QFile::exists(entry.filePath)) {
          // The file is still where it was. Marking it trashed would hide a
          // playable track from the library and point undo() at nothing.
          failedPaths.append(entry.filePath);
          continue;
        }
        // Already gone: another tool moved it between the listing and now, so
        // there is nothing left to move and no trash path to restore from.
        entry.trashPath.clear();
      } else {
        entry.trashPath = pathInTrash;
      }
      trashedPaths.append(entry.filePath);
      if (m_applyCallback) {
        m_applyCallback(entry.filePath, true, entry.trashPath);
      }
    }
    if (m_afterTrashedCallback) {
      m_afterTrashedCallback(trashedPaths);
    }
    if (!failedPaths.isEmpty() && m_failedCallback) {
      m_failedCallback(failedPaths);
    }
  }

  void undo() override {
    for (auto &entry : m_entries) {
      if (QFile::exists(entry.filePath)) {
        if (m_applyCallback) {
          m_applyCallback(entry.filePath, false, QString());
        }
        continue;
      }

      QString trashPath = m_trashPathCallback ? m_trashPathCallback(entry.filePath) : QString();
      if (trashPath.isEmpty() || !QFile::exists(trashPath)) {
        trashPath = entry.trashPath;
      }
      if (!trashPath.isEmpty() && QFile::exists(trashPath)) {
        QDir().mkpath(QFileInfo(entry.filePath).dir().absolutePath());
        if (!QFile::rename(trashPath, entry.filePath)) {
          continue;
        }
      }
      if (m_applyCallback) {
        m_applyCallback(entry.filePath, false, QString());
      }
    }
  }

private:
  QList<TrashedEntry> m_entries;
  std::function<void(const QString &, bool, const QString &)> m_applyCallback;
  std::function<void(const QStringList &)> m_afterTrashedCallback;
  std::function<void(const QStringList &)> m_failedCallback;
  std::function<QString(const QString &)> m_trashPathCallback;
};

class RestoreTracksCommand : public QUndoCommand {
public:
  struct Entry {
    QString filePath;
    QString trashPath;
  };

  using ApplyCallback =
      std::function<void(const QString &path, bool isTrashed, const QString &trashPath)>;
  using PathCallback = std::function<QString(const QString &path)>;
  using PathsCallback = std::function<void(const QStringList &paths)>;

  RestoreTracksCommand(const QList<TrackItem> &tracks, ApplyCallback applyCallback,
                       PathCallback trashPathCallback, PathsCallback afterTrashedCallback,
                       PathsCallback failedCallback)
      : QUndoCommand(QStringLiteral("Restore from trash")),
        m_applyCallback(std::move(applyCallback)),
        m_trashPathCallback(std::move(trashPathCallback)),
        m_afterTrashedCallback(std::move(afterTrashedCallback)),
        m_failedCallback(std::move(failedCallback)) {
    for (const TrackItem &track : tracks) {
      m_entries.append({track.filePath, track.trashPath});
    }
  }

  void redo() override {
    QStringList failedPaths;
    for (Entry &entry : m_entries) {
      if (QFile::exists(entry.filePath)) {
        entry.trashPath.clear();
        if (m_applyCallback) {
          m_applyCallback(entry.filePath, false, QString());
        }
        continue;
      }

      QString trashPath = m_trashPathCallback ? m_trashPathCallback(entry.filePath) : QString();
      if (trashPath.isEmpty() || !QFile::exists(trashPath)) {
        trashPath = entry.trashPath;
      }
      if (trashPath.isEmpty() || !QFile::exists(trashPath)) {
        failedPaths.append(entry.filePath);
        continue;
      }

      QDir().mkpath(QFileInfo(entry.filePath).dir().absolutePath());
      if (!QFile::rename(trashPath, entry.filePath)) {
        failedPaths.append(entry.filePath);
        continue;
      }
      entry.trashPath = trashPath;
      if (m_applyCallback) {
        m_applyCallback(entry.filePath, false, QString());
      }
    }
    if (!failedPaths.isEmpty() && m_failedCallback) {
      m_failedCallback(failedPaths);
    }
  }

  void undo() override {
    QStringList trashedPaths;
    QStringList failedPaths;
    for (Entry &entry : m_entries) {
      if (!QFile::exists(entry.filePath)) {
        continue;
      }
      QString trashPath = entry.trashPath;
      bool trashed = false;
      if (!trashPath.isEmpty() && !QFile::exists(trashPath)) {
        QDir().mkpath(QFileInfo(trashPath).dir().absolutePath());
        trashed = QFile::rename(entry.filePath, trashPath);
      }
      if (!trashed) {
        trashed = QFile::moveToTrash(entry.filePath, &trashPath);
      }
      if (!trashed) {
        failedPaths.append(entry.filePath);
        continue;
      }
      entry.trashPath = trashPath;
      trashedPaths.append(entry.filePath);
      if (m_applyCallback) {
        m_applyCallback(entry.filePath, true, trashPath);
      }
    }
    if (!trashedPaths.isEmpty() && m_afterTrashedCallback) {
      m_afterTrashedCallback(trashedPaths);
    }
    if (!failedPaths.isEmpty() && m_failedCallback) {
      m_failedCallback(failedPaths);
    }
  }

private:
  QList<Entry> m_entries;
  ApplyCallback m_applyCallback;
  PathCallback m_trashPathCallback;
  PathsCallback m_afterTrashedCallback;
  PathsCallback m_failedCallback;
};

} // namespace

void MainWindow::handleDeletePressed() {
  if (!trackTableHasFocus()) {
    return;
  }
  if (m_isPendingTrash) {
    confirmPendingTrash();
    return;
  }

  QModelIndexList selectedRows;
  if (auto *sel = m_trackTable->selectionModel()) {
    selectedRows = sel->selectedRows();
  }
  if (selectedRows.isEmpty() && m_trackTable->currentIndex().isValid()) {
    selectedRows.append(m_trackTable->currentIndex());
  }
  if (selectedRows.isEmpty()) {
    return;
  }

  QList<int> sourceRows;
  for (const QModelIndex &viewIdx : selectedRows) {
    const QModelIndex src = m_proxyModel->mapToSource(viewIdx);
    if (src.isValid() && !m_libraryModel->trackAt(src.row())->isTrashed) {
      sourceRows.append(src.row());
    }
  }

  if (sourceRows.isEmpty()) {
    return;
  }

  startPendingTrash(sourceRows);
}

void MainWindow::startPendingTrash(const QList<int> &sourceRows) {
  m_isPendingTrash = true;
  m_pendingTrashSourceRows = sourceRows;
  m_updatingPendingTrashRows = true;
  m_libraryModel->setPendingTrashRows(sourceRows);
  m_proxyModel->setPendingTrashRows(sourceRows);
  m_updatingPendingTrashRows = false;
  m_pendingTrashTimer->start();
}

void MainWindow::cancelPendingTrash() {
  if (!m_isPendingTrash) {
    return;
  }
  m_isPendingTrash = false;
  m_pendingTrashTimer->stop();
  m_updatingPendingTrashRows = true;
  m_libraryModel->clearPendingTrashRows();
  m_proxyModel->clearPendingTrashRows();
  m_updatingPendingTrashRows = false;
  m_pendingTrashSourceRows.clear();
}

void MainWindow::confirmPendingTrash() {
  if (!m_isPendingTrash) {
    return;
  }
  m_pendingTrashTimer->stop();
  m_isPendingTrash = false;

  QList<TrackItem> toTrash;
  for (int r : m_pendingTrashSourceRows) {
    if (const TrackItem *ti = m_libraryModel->trackAt(r)) {
      toTrash.append(*ti);
    }
  }

  m_libraryModel->clearPendingTrashRows();
  m_proxyModel->clearPendingTrashRows();
  m_pendingTrashSourceRows.clear();

  if (!toTrash.isEmpty()) {
    trashTracks(toTrash);
  }
}

void MainWindow::applyTrackTrashState(const QString &filePath, bool isTrashed,
                                     const QString &trashPath) {
  for (int r = 0; r < m_libraryModel->rowCount(); ++r) {
    TrackItem *track = m_libraryModel->trackAt(r);
    if (track && (track->filePath == filePath || track->canonicalPath == filePath)) {
      track->isTrashed = isTrashed;
      track->trashPath = trashPath;
      m_libraryModel->updateTrack(r, *track);
    }
  }
  for (TrackItem &track : m_cachedLibraryTracks) {
    if (track.filePath == filePath || track.canonicalPath == filePath) {
      track.isTrashed = isTrashed;
      track.trashPath = trashPath;
    }
  }
  for (TrackItem &track : m_activePlayQueue) {
    if (track.filePath == filePath || track.canonicalPath == filePath) {
      track.isTrashed = isTrashed;
      track.trashPath = trashPath;
    }
  }
}

QString MainWindow::trashPathForFile(const QString &filePath) const {
  const auto find = [&filePath](const QList<TrackItem> &tracks) {
    for (const TrackItem &track : tracks) {
      if ((track.filePath == filePath || track.canonicalPath == filePath) && track.isTrashed) {
        return track.trashPath;
      }
    }
    return QString();
  };

  QString trashPath = find(m_cachedLibraryTracks);
  if (!trashPath.isEmpty()) {
    return trashPath;
  }
  if (m_libraryModel) {
    trashPath = find(m_libraryModel->tracks());
    if (!trashPath.isEmpty()) {
      return trashPath;
    }
  }
  return find(m_activePlayQueue);
}

void MainWindow::trashTracks(const QList<TrackItem> &tracks) {
  auto applyCallback = [this](const QString &filePath, bool isTrashed, const QString &trashPath) {
    applyTrackTrashState(filePath, isTrashed, trashPath);
  };
  auto trashPathCallback = [this](const QString &filePath) { return trashPathForFile(filePath); };

  auto afterTrashed = [this](const QStringList &trashedPaths) {
    const QString currentPlaying = m_audio->currentFilePath();
    if (!currentPlaying.isEmpty() && trashedPaths.contains(currentPlaying)) {
      onNextClicked();
    }
  };

  auto afterFailed = [this](const QStringList &failedPaths) {
    CommonUi::ApiErrorInfo error;
    error.errorCode = QStringLiteral("TRASH_FAILED");
    error.message = failedPaths.size() == 1
                        ? QStringLiteral("Could not move \"%1\" to the trash. The file is still "
                                         "in your library.")
                              .arg(QFileInfo(failedPaths.first()).fileName())
                        : QStringLiteral("Could not move %1 files to the trash. They are still in "
                                         "your library.")
                              .arg(failedPaths.size());
    auto *toast = new CommonUi::ErrorToast(error, this);
    toast->setMaximumWidth(qMin(440, qMax(240, width() - 32)));
    toast->adjustSize();
    toast->move(qMax(8, width() - toast->width() - 16), 16);
    toast->show();
  };

  m_playlistMgr->undoStack()->push(
      new TrashTracksCommand(tracks, applyCallback, afterTrashed, afterFailed,
                             trashPathCallback));
}

void MainWindow::restoreTracks(const QList<TrackItem> &tracks) {
  QList<TrackItem> trashed;
  for (const TrackItem &track : tracks) {
    if (track.isTrashed) {
      trashed.append(track);
    }
  }
  if (trashed.isEmpty()) {
    return;
  }

  auto applyCallback = [this](const QString &filePath, bool isTrashed, const QString &trashPath) {
    applyTrackTrashState(filePath, isTrashed, trashPath);
  };
  auto trashPathCallback = [this](const QString &filePath) { return trashPathForFile(filePath); };
  auto afterTrashed = [this](const QStringList &trashedPaths) {
    const QString currentPlaying = m_audio->currentFilePath();
    if (!currentPlaying.isEmpty() && trashedPaths.contains(currentPlaying)) {
      onNextClicked();
    }
  };
  auto failed = [this](const QStringList &failedPaths) {
    CommonUi::ApiErrorInfo error;
    error.errorCode = QStringLiteral("RESTORE_FAILED");
    error.message = failedPaths.size() == 1
                        ? QStringLiteral("Could not restore \"%1\" from the trash.")
                              .arg(QFileInfo(failedPaths.first()).fileName())
                        : QStringLiteral("Could not restore %1 files from the trash.")
                              .arg(failedPaths.size());
    auto *toast = new CommonUi::ErrorToast(error, this);
    toast->setMaximumWidth(qMin(440, qMax(240, width() - 32)));
    toast->adjustSize();
    toast->move(qMax(8, width() - toast->width() - 16), 16);
    toast->show();
  };

  m_playlistMgr->undoStack()->push(new RestoreTracksCommand(
      trashed, applyCallback, trashPathCallback, afterTrashed, failed));
}
