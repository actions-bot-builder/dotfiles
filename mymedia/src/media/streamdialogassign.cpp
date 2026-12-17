#include "media/streamdialog.h"

#include <common-qt/prelude.h>
#include <common-qt/ui.h>
#include "media_prelude.h"
#include "media/playbackresolver.h"
#include "media/torrentstreamclient.h"
#include "media/torrentstreammanager.h"

#include <common-qt/json_store.h>
#include <common-qt/widgets.h>

#include <QLayout>
#include <QSizePolicy>
#include <QStandardItem>


#include "media/streamdialoginternal.h"

using namespace streamdialog_detail;

void StreamDialog::refreshAssignmentEditor() {
  if (!m_editor) {
    return;
  }
  const StreamAssignmentTarget *target = currentTarget();
  const StreamAssignment *assignment = currentAssignment();
  m_editor->setVisible(!m_assignmentTargets.isEmpty());
  m_targetPlayButton->setEnabled(!m_assignmentBusy && assignment != nullptr);

  if (!target) {
    m_assignmentHint->setText(
        m_assignmentTargets.isEmpty()
            ? QStringLiteral("This title has no seasons or watch-order movies to assign.")
            : QStringLiteral("Select a season or movie"));
    m_folderCombo->clear();
    m_fileCombo->clear();
    m_fileRow->hide();
    m_assignButton->setText(QStringLiteral("Assign"));
    m_assignButton->setEnabled(false);
    m_targetPlayButton->setEnabled(false);
    return;
  }

  refreshAssignmentFolders();
  refreshAssignmentFiles();
  const bool allowsFile = target->allowsFileSelection();
  m_fileRow->setVisible(allowsFile);
  m_assignButton->setText(assignment ? QStringLiteral("Unassign") : QStringLiteral("Assign"));
  CommonUi::setStyleVariant(m_assignButton,
                            assignment ? CommonUi::StyleVariant::Danger : CommonUi::StyleVariant::Accent);
  m_assignButton->setToolTip(
      assignment ? QStringLiteral("Remove this target's saved release")
                 : QStringLiteral("Save the selected folder/file for this target"));
  m_assignButton->setEnabled(!m_assignmentBusy &&
                             (assignment != nullptr ||
                              (m_torrentLoadedInServer && m_folderCombo->count() > 0)));
  m_targetPlayButton->setEnabled(!m_assignmentBusy && assignment != nullptr);

  if (assignment) {
    QString text = QStringLiteral("“%1” · %2")
                       .arg(assignmentTitle(*assignment), assignment->displayFolder());
    if (!assignment->fileName.isEmpty()) {
      text += QStringLiteral(" · %1").arg(baseName(assignment->fileName));
    }
    const QString current = resumeFileNameForAssignment(*assignment);
    const QString code = TorrentMeta::episodeCode(current);
    if (!code.isEmpty()) {
      text += QStringLiteral(" · at %1").arg(code);
    }
    setAssignmentMessage(text);
  } else if (m_torrentLoadedInServer) {
    setAssignmentMessage(QStringLiteral("Not assigned. Choose the folder that holds this "
                                        "season, then Assign."));
  } else {
    setAssignmentMessage(QStringLiteral("Not assigned. Load the release to choose a folder."));
  }
}

void StreamDialog::refreshAssignmentFolders() {
  if (!m_folderCombo) {
    return;
  }
  const QString previous = m_folderCombo->currentData().toString();
  QList<TorrentFileInfo> files;
  if (m_torrentLoadedInServer) {
    files = TorrentStreamClient::parseFileStats(m_status);
  } else if (const StreamAssignment *assignment = currentAssignment()) {
    if (const TorrentHistoryEntry *entry = findHistoryEntry(assignment->hash)) {
      for (const TorrentHistoryFile &file : entry->files) {
        files.append(TorrentFileInfo{file.id, file.path, file.length});
      }
    }
  }

  const QSignalBlocker blocker(m_folderCombo);
  m_folderCombo->clear();
  const StreamAssignment *current = currentAssignment();
  if (!files.isEmpty() || current) {
    m_folderCombo->addItem(QStringLiteral("Whole torrent"), QString());
    for (const QString &folder : streamAssignmentFolders(files)) {
      if (!folder.isEmpty()) {
        m_folderCombo->addItem(folder, folder);
      }
    }
  }
  if (const StreamAssignment *assignment = current) {
    if (!assignment->folder.isEmpty() && m_folderCombo->findData(assignment->folder) < 0) {
      m_folderCombo->addItem(QStringLiteral("%1 (saved)").arg(assignment->folder),
                             assignment->folder);
    }
    const int assigned = m_folderCombo->findData(assignment->folder);
    if (assigned >= 0) {
      m_folderCombo->setCurrentIndex(assigned);
      return;
    }
  }
  const int restored = m_folderCombo->findData(previous);
  if (restored >= 0) {
    m_folderCombo->setCurrentIndex(restored);
  }
}

void StreamDialog::refreshAssignmentFiles() {
  if (!m_fileCombo || !m_fileRow) {
    return;
  }
  const StreamAssignmentTarget *target = currentTarget();
  const bool allowsFile = target && target->allowsFileSelection();
  if (!allowsFile) {
    const QSignalBlocker blocker(m_fileCombo);
    m_fileCombo->clear();
    m_fileCombo->setEnabled(false);
    return;
  }

  const int previous = m_fileCombo->currentData().toInt();
  const QString folder = m_folderCombo->currentData().toString();
  QList<TorrentFileInfo> files;
  if (m_torrentLoadedInServer) {
    files = TorrentStreamClient::parseFileStats(m_status);
  } else if (const StreamAssignment *assignment = currentAssignment()) {
    if (const TorrentHistoryEntry *entry = findHistoryEntry(assignment->hash)) {
      for (const TorrentHistoryFile &file : entry->files) {
        files.append(TorrentFileInfo{file.id, file.path, file.length});
      }
    }
  }

  const QSignalBlocker blocker(m_fileCombo);
  m_fileCombo->clear();
  if (files.isEmpty()) {
    m_fileCombo->setEnabled(false);
    return;
  }
  m_fileCombo->addItem(QStringLiteral("Whole folder"), 0);
  const QList<TorrentFileInfo> videos = streamAssignmentFiles(folder, files);
  const QString prefix = folder.isEmpty() ? QString() : folder + QLatin1Char('/');
  for (const TorrentFileInfo &file : videos) {
    QString label = QDir::fromNativeSeparators(file.path);
    if (!prefix.isEmpty() && label.startsWith(prefix, Qt::CaseInsensitive)) {
      label = label.mid(prefix.size());
    }
    m_fileCombo->addItem(label, file.id);
    m_fileCombo->setItemData(m_fileCombo->count() - 1,
                             QStringLiteral("%1 (%2)")
                                 .arg(file.path, CommonUi::PathUtils::formatBytes(
                                                     static_cast<quint64>(file.length))),
                             Qt::ToolTipRole);
  }
  if (const StreamAssignment *assignment = currentAssignment();
      assignment && assignment->fileID > 0 &&
      (!m_hash.isEmpty() && assignment->hash.compare(m_hash, Qt::CaseInsensitive) == 0)) {
    const int index = m_fileCombo->findData(assignment->fileID);
    if (index >= 0) {
      m_fileCombo->setCurrentIndex(index);
      return;
    }
  }
  if (previous > 0) {
    const int restored = m_fileCombo->findData(previous);
    if (restored >= 0) {
      m_fileCombo->setCurrentIndex(restored);
    }
  }
  m_fileCombo->setEnabled(!m_assignmentBusy && m_fileCombo->count() > 1);
}

void StreamDialog::loadCachedAssignment(const StreamAssignment &assignment) {
  m_loadedInput = usableTorrentSource(assignment.source, assignment.hash);
  m_loadedTitle = assignmentTitle(assignment);
  m_hash = assignment.hash;
  m_status = cachedStatusForHash(assignment.hash);
  m_torrentLoadedInServer = false;
  m_fileFolderBoundary = assignment.folder;
  rebuildFileTree(TorrentStreamClient::parseFileStats(m_status));
  applyFileFilter(m_filterEdit->text());
  m_currentEpisodeFileID = 0;
  m_currentEpisodePosition = 0;
  const QString current = resumeFileNameForAssignment(assignment);
  const std::optional<double> position = resumePositionForAssignment(assignment);
  if (!current.isEmpty()) {
    for (const TorrentFileInfo &file : TorrentStreamClient::parseFileStats(m_status)) {
      if (baseName(file.path) == baseName(current)) {
        m_currentEpisodeFileID = file.id;
        m_currentEpisodePosition = position.value_or(0);
        focusFile(file.id);
        markFileAsCurrent(file.id);
        break;
      }
    }
  }
  const QString code = TorrentMeta::episodeCode(current, assignmentSeason(assignment));
  if (m_status.isEmpty()) {
    setStatus(code.isEmpty()
                  ? QStringLiteral("Release saved but not cached yet. Press Play to load it.")
                  : QStringLiteral("%1 is saved. Press Play to load the release.").arg(code));
  } else {
    setStatus(code.isEmpty() ? QStringLiteral("Choose an episode to play.")
                             : QStringLiteral("At %1. Double-click an episode to resume it.")
                                   .arg(code));
  }
  refreshAssignmentEditor();
}

void StreamDialog::markFileAsCurrent(int fileID) {
  QStandardItem *item = m_fileItems.value(fileID);
  if (!item) {
    return;
  }
  for (int column = 0; column < 2; ++column) {
    if (QStandardItem *cell = item->parent() ? item->parent()->child(item->row(), column)
                                             : m_fileModel->item(item->row(), column)) {
      QFont font = cell->font();
      font.setBold(true);
      cell->setFont(font);
    }
  }
  item->setData(QStringLiteral("Current episode"), Qt::ToolTipRole);
}

void StreamDialog::assignLoadedTorrent() {
  const StreamAssignmentTarget *target = currentTarget();
  if (!target) {
    setAssignmentMessage(QStringLiteral("Choose a season or movie first."), true);
    return;
  }
  if (m_hash.isEmpty() || m_loadedInput.isEmpty() || m_folderCombo->count() == 0) {
    setAssignmentMessage(QStringLiteral("Load a release first, then choose its folder."), true);
    return;
  }
  const QString folder = m_folderCombo->currentData().toString();
  const int fileID = target->allowsFileSelection() && m_fileCombo
                         ? m_fileCombo->currentData().toInt()
                         : 0;
  const QList<TorrentFileInfo> files = TorrentStreamClient::parseFileStats(m_status);
  const StreamAssignment assignment =
      fileID > 0
          ? streamAssignmentFromFile(m_itemID, *target, m_loadedInput, m_hash, m_loadedTitle,
                                     folder, fileID, files)
          : streamAssignmentFromFolder(m_itemID, *target, m_loadedInput, m_hash, m_loadedTitle,
                                       folder, files);
  if (!assignment.isValid()) {
    setAssignmentMessage(fileID > 0 ? QStringLiteral("The selected file is not a valid video.")
                                    : QStringLiteral("That folder has no video file to stream."),
                         true);
    return;
  }
  if (!m_assignments.save(assignment)) {
    setAssignmentMessage(QStringLiteral("Could not save the stream assignment."), true);
    return;
  }
  const QString key = target->key;
  refreshTargets(false);
  selectTarget(key, false);
  refreshRecentSources();
  QString confirmation = QStringLiteral("Assigned “%1” to %2")
                              .arg(assignmentTitle(assignment), target->label);
  if (!assignment.fileName.isEmpty()) {
    confirmation += QStringLiteral(" · %1").arg(assignment.fileName);
  } else if (!assignment.folder.isEmpty()) {
    confirmation += QStringLiteral(" · %1").arg(assignment.folder);
  }
  setAssignmentMessage(confirmation + QLatin1Char('.'));
}

void StreamDialog::toggleAssignment() {
  if (currentAssignment()) {
    unassignCurrentTarget();
    return;
  }
  assignLoadedTorrent();
}

void StreamDialog::unassignCurrentTarget() {
  const StreamAssignmentTarget *target = currentTarget();
  if (!target || !currentAssignment()) {
    return;
  }
  if (!m_assignments.remove(m_itemID, target->key)) {
    setAssignmentMessage(QStringLiteral("Could not remove the stream assignment."), true);
    return;
  }
  const QString key = target->key;
  refreshTargets(false);
  selectTarget(key, false);
  refreshRecentSources();
  setAssignmentMessage(QStringLiteral("Removed the assignment for %1.").arg(target->label));
}

void StreamDialog::playTarget() {
  const StreamAssignmentTarget *target = currentTarget();
  const StreamAssignment *assignment = currentAssignment();
  if (!target || !assignment) {
    setAssignmentMessage(QStringLiteral("This target has no assigned release yet."), true);
    return;
  }

  QList<TorrentFileInfo> files;
  if (m_torrentLoadedInServer && !m_hash.isEmpty() &&
      assignment->hash.compare(m_hash, Qt::CaseInsensitive) == 0) {
    files = TorrentStreamClient::parseFileStats(m_status);
  } else if (const TorrentHistoryEntry *entry = findHistoryEntry(assignment->hash)) {
    for (const TorrentHistoryFile &file : entry->files) {
      files.append(TorrentFileInfo{file.id, file.path, file.length});
    }
  }
  if (files.isEmpty() && assignment->fileID > 0) {
    files.append(TorrentFileInfo{assignment->fileID, assignment->fileName,
                                 assignment->totalSize});
  }

  QList<TorrentFileInfo> videos;
  for (const TorrentFileInfo &file : files) {
    if (TorrentStreamClient::isVideoFile(file.path) &&
        streamAssignmentFolderContains(assignment->folder, file.path)) {
      videos.append(file);
    }
  }
  std::sort(videos.begin(), videos.end(), [](const TorrentFileInfo &left,
                                             const TorrentFileInfo &right) {
    return left.path.compare(right.path, Qt::CaseInsensitive) < 0;
  });
  if (videos.isEmpty()) {
    setAssignmentMessage(QStringLiteral("This release has no playable video in that folder."), true);
    return;
  }

  const QString current = resumeFileNameForAssignment(*assignment);
  const std::optional<double> resume = resumePositionForAssignment(*assignment);
  TorrentFileInfo chosen = videos.first();
  bool resumeChosen = false;
  if (assignment->fileID > 0) {
    for (const TorrentFileInfo &file : videos) {
      if (file.id == assignment->fileID) {
        chosen = file;
        resumeChosen = !current.isEmpty() && baseName(current) == baseName(file.path);
        break;
      }
    }
  } else if (!current.isEmpty()) {
    for (const TorrentFileInfo &file : videos) {
      if (baseName(current) == baseName(file.path)) {
        chosen = file;
        resumeChosen = true;
        break;
      }
    }
  }
  const double startSeconds = resumeChosen && resume.has_value() ? *resume : 0;

  if (m_torrentLoadedInServer && !m_hash.isEmpty() &&
      assignment->hash.compare(m_hash, Qt::CaseInsensitive) == 0) {
    playFile(chosen.id, startSeconds);
    return;
  }

  m_pendingFileID = chosen.id;
  m_pendingPosition = startSeconds;
  const QString source = usableTorrentSource(assignment->source, assignment->hash);
  if (source.isEmpty()) {
    setAssignmentMessage(QStringLiteral("The assignment has no magnet or torrent file."), true);
    return;
  }
  resetFiles();
  const quint64 loadGeneration = m_loadGeneration;
  setBusy(true);
  setStatus(QStringLiteral("Connecting to watchlistd…"));
  setAssignmentMessage(QStringLiteral("Loading “%1”…").arg(assignmentTitle(*assignment)));
  QPointer<StreamDialog> self(this);
  m_manager->ensureRunning([this, self, source, loadGeneration](bool ok, const QString &error) {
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
    addTorrentLink(source, false);
  });
}

void StreamDialog::playTargetFile(int fileID, const QString &fileName, double positionSeconds) {
  if (!fileName.isEmpty()) {
    setStatus(QStringLiteral("Playing %1…").arg(TorrentMeta::labelForFile(fileName)));
  }
  const StreamAssignmentTarget *target = currentTarget();
  const StreamAssignment *assignment = currentAssignment();
  if (fileID <= 0 || !target || !assignment) {
    return;
  }
  m_currentEpisodeFileID = fileID;
  m_currentEpisodePosition = positionSeconds;
  markTargetChild(fileID);
  if (m_torrentLoadedInServer && !m_hash.isEmpty() &&
      assignment->hash.compare(m_hash, Qt::CaseInsensitive) == 0) {
    playFile(fileID, positionSeconds);
    return;
  }
  m_pendingFileID = fileID;
  m_pendingPosition = positionSeconds;
  const QString source = usableTorrentSource(assignment->source, assignment->hash);
  resetFiles();
  const quint64 loadGeneration = m_loadGeneration;
  setBusy(true);
  setStatus(QStringLiteral("Connecting to watchlistd…"));
  QPointer<StreamDialog> self(this);
  m_manager->ensureRunning([this, self, source, loadGeneration](bool ok, const QString &error) {
    if (!self || loadGeneration != m_loadGeneration) {
      return;
    }
    if (!ok) {
      setBusy(false);
      setStatus(error, true);
      m_pendingFileID = 0;
      m_pendingPosition = 0;
      return;
    }
    addTorrentLink(source, false);
  });
}
