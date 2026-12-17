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


StreamDialog::StreamDialog(TorrentStreamManager *manager, QWidget *parent)
    : QDialog(parent), m_manager(manager), m_searchHistoryPath(torrentSearchHistoryPath()) {
  setWindowTitle(QStringLiteral("Stream from torrent — MyMedia"));
  setModal(true);
  setMinimumSize(880, 520);

  buildUi();
  reloadHistoryCache();
  refreshTargets(false);
  refreshRecentSources();

  const QWidget *hostWindow = parent ? parent->window() : nullptr;
  const int hostHeight = hostWindow ? hostWindow->height() : 0;
  const int wantedHeight =
      hostHeight > 0 ? qMax(620, qRound(hostHeight * 0.85)) : 760;
  resize(1100, wantedHeight);
}

QList<StreamDialog::PreloadSource> StreamDialog::rememberedPreloadSources(
    const QString &itemID, const QList<StreamAssignment> &itemAssignments,
    const QList<TorrentHistoryEntry> &history, const QString &resumeSource,
    const QString &resumeHash, const QString &title, const QString &preferredTargetKey) {
  QList<PreloadSource> sources;
  QSet<QString> seen;
  const auto add = [&sources, &seen](const QString &source, const QString &hash,
                                     const QString &label) {
    QString cleanHash = TorrentStreamClient::infoHash(hash);
    const QString sourceHash = TorrentStreamClient::infoHash(source);
    if (!sourceHash.isEmpty()) {
      cleanHash = sourceHash;
    } else if (cleanHash.isEmpty()) {
      cleanHash = hash.trimmed().toLower();
    }
    const QString cleanSource = usableTorrentSource(source, cleanHash);
    if (cleanSource.isEmpty()) {
      return false;
    }
    if (cleanHash.isEmpty()) {
      cleanHash = TorrentStreamClient::infoHash(cleanSource);
    }

    // Dedupe a magnet and its bare infohash into a single preload.
    const QString key = cleanHash.isEmpty()
                            ? QStringLiteral("source:") + cleanSource.toCaseFolded()
                            : QStringLiteral("hash:") + cleanHash;
    if (seen.contains(key)) {
      return false;
    }
    seen.insert(key);
    const QString cleanLabel = label.trimmed().isEmpty() ? cleanHash : label.trimmed();
    sources.append(PreloadSource{cleanSource, cleanHash, cleanLabel});
    return true;
  };

  bool showAdded = false;
  bool preferredTargetAdded = false;
  const QString wantedItem = itemID.trimmed();
  if (!preferredTargetKey.isEmpty() && !wantedItem.isEmpty()) {
    for (const StreamAssignment &assignment : itemAssignments) {
      if (assignment.itemID.compare(wantedItem, Qt::CaseInsensitive) == 0 &&
          assignment.targetKey == preferredTargetKey &&
          add(assignment.source, assignment.hash,
              assignment.title.isEmpty() ? assignment.hash : assignment.title)) {
        showAdded = true;
        preferredTargetAdded = true;
        break;
      }
    }
  }
  // Direct assignment playback loads this torrent itself; keep it in `seen`
  // for deduplication against history, but don't submit a redundant add call.
  if (preferredTargetAdded) {
    sources.removeFirst();
  }

  if (!showAdded && preferredTargetKey.isEmpty()) {
    showAdded = add(resumeSource, resumeHash, title);
  }

  if (!wantedItem.isEmpty() && !showAdded) {
    if (preferredTargetKey.isEmpty()) {
      for (const StreamAssignment &assignment : itemAssignments) {
        if (assignment.itemID.compare(wantedItem, Qt::CaseInsensitive) == 0 &&
            add(assignment.source, assignment.hash,
                assignment.title.isEmpty() ? assignment.hash : assignment.title)) {
          showAdded = true;
          break;
        }
      }
    }
    if (!showAdded) {
      for (const TorrentHistoryEntry &entry : history) {
        if (entry.itemID.compare(wantedItem, Qt::CaseInsensitive) == 0 && entry.isPlayable() &&
            add(entry.source, entry.hash, entry.displayTitle())) {
          showAdded = true;
          break;
        }
      }
    }
  }
  for (const TorrentHistoryEntry &entry : history) {
    if (entry.isPlayable()) {
      add(entry.source, entry.hash, entry.displayTitle());
      break;
    }
  }
  return sources;
}

void StreamDialog::preloadRemembered(const QString &preferredTargetKey) {
  const quint64 loadGeneration = ++m_loadGeneration;
  QPointer<TorrentStreamManager> manager(m_manager);
  if (!manager) {
    return;
  }

  if (!manager->isReady()) {
    CommonUi::InAppToast::post(this, QStringLiteral("Connecting to watchlistd…"),
                               m_title.isEmpty() ? QStringLiteral("MyMedia") : m_title);
  }

  QList<PreloadSource> sources = rememberedPreloadSources(
      m_itemID, m_assignments.forItem(m_itemID), m_history.entries(), m_resumeSource,
      m_resumeHash, m_title, preferredTargetKey);
  QString autoLoadHash;
  if (preferredTargetKey.isEmpty() && m_recentCombo->currentIndex() >= 0) {
    autoLoadHash = m_recentCombo->currentData(Qt::UserRole + 1).toString();
    if (autoLoadHash.isEmpty()) {
      autoLoadHash = TorrentStreamClient::infoHash(m_recentCombo->currentData().toString());
    }
  }

  if (!sources.isEmpty()) {
    setStatus(QStringLiteral("Connecting to watchlistd and loading remembered releases…"));
  } else {
    setStatus(QStringLiteral("Connecting to watchlistd…"));
  }
  QPointer<StreamDialog> self(this);
  manager->ensureRunning(
      [self, manager, sources, autoLoadHash, loadGeneration](bool ok, const QString &error) {
    if (!manager || !self || loadGeneration != self->m_loadGeneration) {
      return;
    }
    if (!ok) {
      self->setStatus(error, true);
      return;
    }
    self->setStatus(sources.isEmpty()
                        ? QStringLiteral("watchlistd is ready.")
                        : QStringLiteral("watchlistd is ready; loading remembered releases…"));
    bool autoLoadStarted = false;
    for (const PreloadSource &source : sources) {
      if (!autoLoadStarted && !autoLoadHash.isEmpty() &&
          source.hash.compare(autoLoadHash, Qt::CaseInsensitive) == 0 && self) {
        self->m_linkEdit->setText(source.source);
        self->addTorrentLink(source.source, false, source.title);
        autoLoadStarted = true;
        continue;
      }
      const auto reportFailure = [self, source, loadGeneration](bool loaded, const QJsonObject &,
                                                               const QString &message) {
        if (self && loadGeneration == self->m_loadGeneration && !loaded) {
          self->setStatus(QStringLiteral("Could not preload %1: %2")
                              .arg(source.title, message),
                          true);
        }
      };
      if (QFileInfo(source.source).isFile()) {
        manager->client()->addTorrentFile(source.source, source.title, reportFailure);
      } else {
        manager->client()->addTorrent(source.source, source.title, reportFailure);
      }
    }
  });
}

void StreamDialog::setSuggestion(const QString &title, const QString &itemID,
                                 const QString &episodeHint) {
  m_title = title.trimmed();
  m_itemID = itemID.trimmed();
  m_episodeHint = episodeHint.trimmed();
  if (m_title.isEmpty()) {
    return;
  }
  QString heading = QStringLiteral("Stream “%1”").arg(m_title);
  if (!m_episodeHint.isEmpty()) {
    heading += QStringLiteral(" · %1").arg(m_episodeHint);
  }
  m_heading->setText(heading);
}

void StreamDialog::setAssignmentContext(const QString &title, const QString &itemID,
                                        const QList<StreamAssignmentTarget> &targets) {
  setSuggestion(title, itemID);
  m_itemID = itemID.trimmed();
  m_assignmentTargets = targets;
  m_selectedTargetKey.clear();
  refreshTargets(true);
  refreshRecentSources();
}

void StreamDialog::setAssignmentStorePath(const QString &path) {
  m_assignments = StreamAssignmentStore(path);
  refreshTargets(true);
  refreshRecentSources();
}

void StreamDialog::setSearchHistoryStorePath(const QString &path) {
  m_searchHistoryPath = path.trimmed().isEmpty() ? torrentSearchHistoryPath() : path;
  if (m_searchHistoryCompleter) {
    m_searchHistoryCompleter->setEntries(torrentSearchHistory(m_searchHistoryPath));
  }
}

void StreamDialog::setLoadedTorrent(const QString &source, const QString &hash,
                                    const QString &title, const QJsonObject &status) {
  ++m_loadGeneration;
  m_loadedInput = source;
  m_hash = hash.isEmpty() ? status.value(QStringLiteral("hash")).toString() : hash;
  m_loadedTitle = title;
  m_status = status;
  m_torrentLoadedInServer = true;
  const QList<TorrentFileInfo> files = TorrentStreamClient::parseFileStats(status);
  rebuildFileTree(files);
  m_filterEdit->setVisible(files.size() > 1);
  setFileAreaVisible(!files.isEmpty());
  m_fileFolderBoundary.clear();
  applyFileFilter(m_filterEdit->text());
  const int preferred = TorrentStreamClient::chooseFile(files, m_episodeHint);
  focusFile(preferred);
  rememberCurrentTorrent(preferred);
  refreshTargets(false);
  refreshAssignmentEditor();
}

void StreamDialog::setResumeContext(const QString &source, const QString &hash, qint64 fileID,
                                    const QString &fileName, double positionSeconds) {
  m_resumeSource = source;
  m_resumeHash = hash;
  m_resumeFileName = fileName;
  m_resumeFileID = static_cast<int>(fileID);
  m_resumePosition = positionSeconds;
  const QString usableSource = usableTorrentSource(m_resumeSource, m_resumeHash);
  if (!usableSource.isEmpty()) {
    m_linkEdit->setText(usableSource);
  }
  refreshTargets(true);
  if (!m_assignmentTargets.isEmpty()) {
    selectTargetForFile(fileName, m_resumeFileID);
  }
  const QString code = TorrentMeta::episodeCode(fileName);
  const QString position = humanPosition(positionSeconds);
  QString text = code.isEmpty() ? QStringLiteral("Ready to resume %1").arg(baseName(fileName))
                                : QStringLiteral("Ready to resume %1").arg(code);
  if (!position.isEmpty()) {
    text += QStringLiteral(" at %1").arg(position);
  }
  setStatus(text + QStringLiteral("."));
}
