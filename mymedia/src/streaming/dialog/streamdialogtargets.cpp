#include "streaming/dialog/streamdialog.h"
#include "streaming/streamcontroller.h"

#include <common-qt/prelude.h>
#include <common-qt/ui.h>
#include "media/media_prelude.h"
#include "media/playback/playbackresolver.h"
#include "streaming/core/torrentstreamclient.h"

#include <common-qt/widgets.h>

#include <QLayout>
#include <QSizePolicy>
#include <QStandardItem>


#include "streaming/dialog/streamdialoginternal.h"

using namespace streamdialog_detail;

void StreamDialog::playAssignmentTarget(const QString &targetKey) {
  if (targetKey.isEmpty() || m_assignmentTargets.isEmpty()) {
    return;
  }
  if (!targetForKey(targetKey)) {
    setAssignmentMessage(QStringLiteral("That assignment target is no longer available."), true);
    return;
  }
  selectTarget(targetKey, true);
  playTarget();
}

const StreamAssignmentTarget *StreamDialog::targetForKey(const QString &key) const {
  for (const StreamAssignmentTarget &target : m_assignmentTargets) {
    if (target.key == key) {
      return &target;
    }
  }
  return nullptr;
}

QTreeWidgetItem *StreamDialog::currentTargetItem() const {
  QTreeWidgetItem *item = m_targetTree ? m_targetTree->currentItem() : nullptr;
  while (item && item->parent()) {
    item = item->parent();
  }
  return item;
}

const StreamAssignmentTarget *StreamDialog::currentTarget() const {
  const QTreeWidgetItem *item = currentTargetItem();
  if (!item) {
    return nullptr;
  }
  return targetForKey(item->data(0, kTargetKeyRole).toString());
}

const StreamAssignment *StreamDialog::currentAssignment() const {
  const StreamAssignmentTarget *target = currentTarget();
  if (!target || m_itemID.isEmpty()) {
    return nullptr;
  }
  return m_controller->findAssignment(m_itemID, target->key);
}

const TorrentHistoryEntry *StreamDialog::findHistoryEntry(const QString &hash) const {
  return m_controller ? m_controller->historyEntryForHash(hash) : nullptr;
}

QJsonObject StreamDialog::cachedStatusForHash(const QString &hash) const {
  const TorrentHistoryEntry *entry = findHistoryEntry(hash);
  return entry ? statusFromHistoryEntry(*entry) : QJsonObject();
}

QString StreamDialog::sourceForHash(const QString &hash) const {
  if (hash.isEmpty()) {
    return {};
  }
  if (!m_resumeHash.isEmpty() && m_resumeHash.compare(hash, Qt::CaseInsensitive) == 0 &&
      !m_resumeSource.isEmpty()) {
    return usableTorrentSource(m_resumeSource, hash);
  }
  for (const StreamAssignment &assignment : m_controller->assignmentsForItem(m_itemID)) {
    if (assignment.hash.compare(hash, Qt::CaseInsensitive) == 0) {
      return usableTorrentSource(assignment.source, hash);
    }
  }
  if (const TorrentHistoryEntry *entry = findHistoryEntry(hash); entry && !entry->source.isEmpty()) {
    return usableTorrentSource(entry->source, hash);
  }
  return hash;
}

QString StreamDialog::assignmentTitle(const StreamAssignment &assignment) const {
  if (!assignment.title.isEmpty()) {
    return assignment.title;
  }
  if (const TorrentHistoryEntry *entry = findHistoryEntry(assignment.hash)) {
    return entry->displayTitle();
  }
  return assignment.hash;
}

int StreamDialog::assignmentSeason(const StreamAssignment &assignment) const {
  const QString prefix = QStringLiteral("season:");
  if (!assignment.targetKey.startsWith(prefix)) {
    return 0;
  }
  bool ok = false;
  const int season = assignment.targetKey.mid(prefix.size()).toInt(&ok);
  return ok ? season : 0;
}

QString StreamDialog::currentFileNameForAssignment(const StreamAssignment &assignment) const {
  if (!m_torrentLoadedInServer || m_currentEpisodeFileID <= 0 || m_hash.isEmpty() ||
      assignment.hash.compare(m_hash, Qt::CaseInsensitive) != 0) {
    return {};
  }
  for (const TorrentFileInfo &file : TorrentStreamClient::parseFileStats(m_status)) {
    if (file.id == m_currentEpisodeFileID &&
        (assignment.folder.isEmpty() ||
         streamAssignmentFolderContains(assignment.folder, file.path))) {
      return file.path;
    }
  }
  return {};
}

QString StreamDialog::resumeFileNameForAssignment(const StreamAssignment &assignment) const {
  // The episode just played in this window is newer than the resume context the
  // dialog opened with, so it wins while the same release is loaded.
  const QString played = currentFileNameForAssignment(assignment);
  if (!played.isEmpty()) {
    return played;
  }
  if (!m_resumeFileName.isEmpty() && !assignment.hash.isEmpty() &&
      (m_resumeHash.isEmpty() || m_resumeHash.compare(assignment.hash, Qt::CaseInsensitive) == 0) &&
      (assignment.folder.isEmpty() ||
       streamAssignmentFolderContains(assignment.folder, m_resumeFileName))) {
    return m_resumeFileName;
  }
  const TorrentHistoryEntry *entry = findHistoryEntry(assignment.hash);
  if (!entry) {
    return {};
  }
  QString path = entry->lastFileName;
  if (path.isEmpty() && entry->lastFileID > 0) {
    for (const TorrentHistoryFile &file : entry->files) {
      if (file.id == entry->lastFileID) {
        path = file.path;
        break;
      }
    }
  }
  if (!path.isEmpty() &&
      (assignment.folder.isEmpty() || streamAssignmentFolderContains(assignment.folder, path))) {
    return path;
  }
  return {};
}

std::optional<double> StreamDialog::resumePositionForAssignment(
    const StreamAssignment &assignment) const {
  if (!currentFileNameForAssignment(assignment).isEmpty()) {
    return m_currentEpisodePosition > 0 ? std::optional<double>(m_currentEpisodePosition)
                                        : std::nullopt;
  }
  const QString path = resumeFileNameForAssignment(assignment);
  if (path.isEmpty()) {
    return std::nullopt;
  }
  if (!m_resumeFileName.isEmpty() && path == m_resumeFileName) {
    return m_resumePosition > 0 ? std::optional<double>(m_resumePosition) : std::nullopt;
  }
  if (const TorrentHistoryEntry *entry = findHistoryEntry(assignment.hash)) {
    if (entry->lastPosition.has_value() && entry->lastPosition.value() > 0) {
      return entry->lastPosition;
    }
  }
  return std::nullopt;
}

void StreamDialog::refreshTargets(bool selectResumeTarget) {
  if (!m_targetTree) {
    return;
  }
  const QString previous = m_selectedTargetKey;
  m_selectingTarget = true;
  m_targetTree->clear();
  m_selectingTarget = false;

  QTreeWidgetItem *preferred = nullptr;
  for (const StreamAssignmentTarget &target : m_assignmentTargets) {
    const StreamAssignment *assignment = m_controller->findAssignment(m_itemID, target.key);
    auto *item = new QTreeWidgetItem(m_targetTree);
    item->setData(0, kTargetKeyRole, target.key);
    QString label = assignment ? QStringLiteral("✓ %1").arg(target.label) : target.label;
    const QString current =
        assignment ? resumeFileNameForAssignment(*assignment) : QString();
    const QString code = TorrentMeta::episodeCode(current, target.season);
    if (!code.isEmpty()) {
      label += QStringLiteral(" · %1").arg(code);
    }
    item->setText(0, label);
    if (assignment) {
      item->setToolTip(0, QStringLiteral("%1\n%2").arg(assignmentTitle(*assignment),
                                                       assignment->displayFolder()));
    } else {
      item->setToolTip(0, QStringLiteral("No torrent assigned yet"));
    }
    if (!code.isEmpty()) {
      QFont font = item->font(0);
      font.setBold(true);
      item->setFont(0, font);
    }
    refreshTargetChildren(item, target);
    if (!preferred && assignment) {
      preferred = item;
    }
  }

  QTreeWidgetItem *wanted = nullptr;
  if (selectResumeTarget && !m_resumeFileName.isEmpty()) {
    const int season = TorrentMeta::episodeFromPath(m_resumeFileName).season;
    for (int i = 0; i < m_targetTree->topLevelItemCount() && !wanted; ++i) {
      QTreeWidgetItem *item = m_targetTree->topLevelItem(i);
      const StreamAssignment *assignment =
          m_controller->findAssignment(m_itemID, item->data(0, kTargetKeyRole).toString());
      const StreamAssignmentTarget *category =
          targetForKey(item->data(0, kTargetKeyRole).toString());
      if (assignment && !assignment->folder.isEmpty() &&
          streamAssignmentFolderContains(assignment->folder, m_resumeFileName)) {
        wanted = item;
      } else if (season > 0 && category && category->season == season) {
        wanted = item;
      }
    }
  }
  if (!wanted && !previous.isEmpty()) {
    for (int i = 0; i < m_targetTree->topLevelItemCount(); ++i) {
      if (m_targetTree->topLevelItem(i)->data(0, kTargetKeyRole).toString() == previous) {
        wanted = m_targetTree->topLevelItem(i);
        break;
      }
    }
  }
  if (!wanted) {
    wanted = preferred;
  }
  if (!wanted && m_targetTree->topLevelItemCount() > 0) {
    wanted = m_targetTree->topLevelItem(0);
  }

  if (wanted) {
    // A played episode stays selected after the rebuild; otherwise the folder
    // takes the blue highlight even though its child is what was double-clicked.
    QTreeWidgetItem *selection = wanted;
    if (m_torrentLoadedInServer && m_currentEpisodeFileID > 0 && !m_hash.isEmpty()) {
      const StreamAssignment *assignment =
          m_controller->findAssignment(m_itemID, wanted->data(0, kTargetKeyRole).toString());
      if (assignment && assignment->hash.compare(m_hash, Qt::CaseInsensitive) == 0) {
        for (int child = 0; child < wanted->childCount(); ++child) {
          if (wanted->child(child)->data(0, kFileIDRole).toInt() == m_currentEpisodeFileID) {
            selection = wanted->child(child);
            break;
          }
        }
      }
    }
    m_selectingTarget = true;
    m_targetTree->setCurrentItem(selection);
    m_selectingTarget = false;
    wanted->setExpanded(true);
    m_selectedTargetKey = wanted->data(0, kTargetKeyRole).toString();
    onTargetSelectionChanged();
  } else {
    m_selectedTargetKey.clear();
    refreshAssignmentEditor();
  }
}

QList<TorrentFileInfo> StreamDialog::filesForAssignment(const StreamAssignment *assignment,
                                                        bool requireSameTorrent) const {
  QList<TorrentFileInfo> files;
  const bool useLoaded =
      m_torrentLoadedInServer &&
      (!requireSameTorrent ||
       (assignment && !m_hash.isEmpty() &&
        assignment->hash.compare(m_hash, Qt::CaseInsensitive) == 0));
  if (useLoaded) {
    files = TorrentStreamClient::parseFileStats(m_status);
  } else if (assignment) {
    if (const TorrentHistoryEntry *entry = findHistoryEntry(assignment->hash)) {
      for (const TorrentHistoryFile &file : entry->files) {
        files.append(TorrentFileInfo{file.id, file.path, file.length});
      }
    }
  }
  return files;
}

QList<TorrentFileInfo> StreamDialog::videosForAssignment(
    const QList<TorrentFileInfo> &files, const StreamAssignment &assignment) const {
  QList<TorrentFileInfo> videos;
  for (const TorrentFileInfo &file : files) {
    if (TorrentStreamClient::isVideoFile(file.path) &&
        streamAssignmentFolderContains(assignment.folder, file.path)) {
      videos.append(file);
    }
  }
  std::sort(videos.begin(), videos.end(), [](const TorrentFileInfo &left,
                                             const TorrentFileInfo &right) {
    return left.path.compare(right.path, Qt::CaseInsensitive) < 0;
  });
  return videos;
}

void StreamDialog::refreshTargetChildren(QTreeWidgetItem *item, const StreamAssignmentTarget &target) {
  const StreamAssignment *assignment = m_controller->findAssignment(m_itemID, target.key);
  if (!assignment) {
    return;
  }

  const QList<TorrentFileInfo> files = filesForAssignment(assignment, true);
  QList<TorrentFileInfo> videos = videosForAssignment(files, *assignment);
  if (videos.isEmpty() && !assignment->fileName.isEmpty()) {
    videos.append(TorrentFileInfo{assignment->fileID, assignment->fileName,
                                  assignment->totalSize});
  }
  if (assignment->fileID > 0) {
    videos.removeIf([assignment](const TorrentFileInfo &file) {
      return file.id != assignment->fileID;
    });
  }

  const QString current = resumeFileNameForAssignment(*assignment);
  const std::optional<double> position = resumePositionForAssignment(*assignment);
  for (const TorrentFileInfo &file : videos) {
    auto *child = new QTreeWidgetItem(item);
    const QString label = TorrentMeta::labelForFile(file.path, target.season);
    child->setData(0, kFileIDRole, file.id);
    child->setData(0, kFilePathRole, file.path);
    const bool isCurrent = sameEpisodeFile(current, file.path);
    double resumePosition = 0;
    if (isCurrent && position.has_value()) {
      resumePosition = *position;
      child->setData(0, kFilePositionRole, resumePosition);
    }
    child->setText(0, isCurrent ? QStringLiteral("▶ %1").arg(label) : label);
    QString tip = QStringLiteral("%1\n%2")
                      .arg(file.path,
                           CommonUi::PathUtils::formatBytes(static_cast<quint64>(file.length)));
    if (resumePosition > 0) {
      tip += QStringLiteral("\nResume at %1").arg(humanPosition(resumePosition));
    }
    child->setToolTip(0, tip);
    if (isCurrent) {
      QFont font = child->font(0);
      font.setBold(true);
      child->setFont(0, font);
    }
  }
}

void StreamDialog::markTargetChild(int fileID) {
  QTreeWidgetItem *targetItem = currentTargetItem();
  const StreamAssignmentTarget *target = currentTarget();
  const StreamAssignment *assignment = currentAssignment();
  if (!targetItem || !target || !assignment || m_hash.isEmpty() ||
      assignment->hash.compare(m_hash, Qt::CaseInsensitive) != 0) {
    return;
  }
  for (int i = 0; i < targetItem->childCount(); ++i) {
    QTreeWidgetItem *child = targetItem->child(i);
    const bool current = child->data(0, kFileIDRole).toInt() == fileID;
    const QString label = TorrentMeta::labelForFile(
        child->data(0, kFilePathRole).toString(), target->season);
    child->setText(0, current ? QStringLiteral("▶ %1").arg(label) : label);
    QFont font = child->font(0);
    font.setBold(current);
    child->setFont(0, font);
  }
}

void StreamDialog::selectTarget(const QString &targetKey, bool loadCached) {
  if (!m_targetTree || targetKey.isEmpty()) {
    return;
  }
  for (int i = 0; i < m_targetTree->topLevelItemCount(); ++i) {
    QTreeWidgetItem *item = m_targetTree->topLevelItem(i);
    if (item->data(0, kTargetKeyRole).toString() != targetKey) {
      continue;
    }
    m_selectedTargetKey = targetKey;
    m_selectingTarget = true;
    m_targetTree->setCurrentItem(item);
    m_selectingTarget = false;
    item->setExpanded(true);
    if (!loadCached) {
      refreshAssignmentEditor();
      return;
    }
    onTargetSelectionChanged();
    return;
  }
}

void StreamDialog::selectTargetForFile(const QString &fileName, int fileID) {
  if (fileName.isEmpty() && fileID <= 0) {
    return;
  }
  const int season = TorrentMeta::episodeFromPath(fileName).season;
  QString fallbackKey;
  for (int i = 0; i < m_targetTree->topLevelItemCount(); ++i) {
    QTreeWidgetItem *item = m_targetTree->topLevelItem(i);
    const QString key = item->data(0, kTargetKeyRole).toString();
    const StreamAssignment *assignment = m_controller->findAssignment(m_itemID, key);
    if (assignment && !assignment->folder.isEmpty() && !fileName.isEmpty() &&
        streamAssignmentFolderContains(assignment->folder, fileName)) {
      selectTarget(key, true);
      return;
    }
    if (fallbackKey.isEmpty() && season > 0) {
      const StreamAssignmentTarget *target = targetForKey(key);
      if (target && target->season == season) {
        fallbackKey = key;
      }
    }
    for (int child = 0; child < item->childCount(); ++child) {
      if (fileID > 0 && item->child(child)->data(0, kFileIDRole).toInt() == fileID) {
        selectTarget(key, true);
        return;
      }
    }
  }
  if (!fallbackKey.isEmpty()) {
    selectTarget(fallbackKey, true);
  }
}

void StreamDialog::onTargetSelectionChanged() {
  if (m_selectingTarget || !m_targetTree) {
    return;
  }
  QTreeWidgetItem *item = currentTargetItem();
  if (!item) {
    m_selectedTargetKey.clear();
    refreshAssignmentEditor();
    return;
  }
  m_selectedTargetKey = item->data(0, kTargetKeyRole).toString();
  const StreamAssignmentTarget *target = currentTarget();
  const StreamAssignment *assignment = currentAssignment();
  if (target) {
    m_assignmentHint->setText(
        assignment ? QStringLiteral("Assign “%1”").arg(target->label)
                   : QStringLiteral("“%1” — no release assigned").arg(target->label));
  }

  if (assignment) {
    const bool sameLoaded = m_torrentLoadedInServer && !m_hash.isEmpty() &&
                            assignment->hash.compare(m_hash, Qt::CaseInsensitive) == 0;
    if (!sameLoaded) {
      loadCachedAssignment(*assignment);
    } else {
      m_fileFolderBoundary = assignment->folder;
      applyFileFilter(m_filterEdit->text());
    }
    if (!assignment->source.isEmpty()) {
      m_linkEdit->setText(assignment->source);
    }
  } else {
    m_fileFolderBoundary.clear();
    applyFileFilter(m_filterEdit->text());
  }
  refreshAssignmentEditor();
  refreshRecentSources();
}
