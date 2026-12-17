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

void StreamDialog::refreshRecentSources() {
  if (!m_recentCombo) {
    return;
  }
  struct SourceEntry {
    QString label;
    QString source;
    QString hash;
  };
  QList<SourceEntry> sources;
  const auto add = [&sources](const QString &label, const QString &source,
                              const QString &hash) {
    const QString trimmed = source.trimmed();
    if (trimmed.isEmpty()) {
      return;
    }
    for (const SourceEntry &entry : sources) {
      if (entry.source == trimmed) {
        return;
      }
    }
    sources.append(SourceEntry{label, trimmed, hash});
  };

  for (const StreamAssignment &assignment : m_assignments.forItem(m_itemID)) {
    const QString label = QStringLiteral("%1 — %2").arg(assignment.label,
                                                       assignmentTitle(assignment));
    add(label, usableTorrentSource(assignment.source, assignment.hash), assignment.hash);
  }
  for (const TorrentHistoryEntry &entry : m_history.entries()) {
    QString label = entry.displayTitle();
    const QString code = TorrentMeta::episodeCode(entry.lastFileName, entry.lastSeason);
    if (!code.isEmpty()) {
      label += QStringLiteral(" · %1").arg(code);
    }
    const QString resume = humanPosition(entry.lastPosition.value_or(0));
    if (!resume.isEmpty()) {
      label += QStringLiteral(" · at %1").arg(resume);
    }
    add(label, usableTorrentSource(entry.source, entry.hash), entry.hash);
  }
  if (!m_resumeSource.isEmpty()) {
    add(QStringLiteral("Last streamed — %1").arg(baseName(m_resumeFileName)), m_resumeSource,
        m_resumeHash);
  }

  const QString previous = m_recentCombo->currentData().toString();
  const QSignalBlocker blocker(m_recentCombo);
  m_recentCombo->clear();
  for (const SourceEntry &entry : sources) {
    m_recentCombo->addItem(entry.label, entry.source);
    m_recentCombo->setItemData(m_recentCombo->count() - 1, entry.source, Qt::ToolTipRole);
    m_recentCombo->setItemData(m_recentCombo->count() - 1, entry.hash, Qt::UserRole + 1);
  }

  // Keep the combo on the magnet shown in the field, never on an arbitrary row
  // from another show that happened to be first in the history.
  QString wanted = m_linkEdit ? m_linkEdit->text().trimmed() : QString();
  if (wanted.isEmpty()) {
    wanted = m_resumeSource;
  }
  if (wanted.isEmpty() && !m_itemID.isEmpty()) {
    for (const StreamAssignment &assignment : m_assignments.forItem(m_itemID)) {
      wanted = usableTorrentSource(assignment.source, assignment.hash);
      if (!wanted.isEmpty()) {
        break;
      }
    }
    if (wanted.isEmpty()) {
      for (const TorrentHistoryEntry &entry : m_history.entries()) {
        if (entry.itemID.compare(m_itemID, Qt::CaseInsensitive) == 0 && entry.isPlayable()) {
          wanted = usableTorrentSource(entry.source, entry.hash);
          if (!wanted.isEmpty()) {
            break;
          }
        }
      }
    }
  }
  if (wanted.isEmpty() && m_itemID.isEmpty()) {
    wanted = previous;
  }
  m_recentCombo->setCurrentIndex(-1);
  if (!wanted.isEmpty()) {
    const QString wantedHash = TorrentStreamClient::infoHash(wanted);
    for (int i = 0; i < m_recentCombo->count(); ++i) {
      const QString candidate = m_recentCombo->itemData(i).toString();
      const QString candidateHash = TorrentStreamClient::infoHash(candidate);
      if (candidate == wanted ||
          (!wantedHash.isEmpty() && candidateHash.compare(wantedHash, Qt::CaseInsensitive) == 0)) {
        m_recentCombo->setCurrentIndex(i);
        break;
      }
    }
  } else if (m_itemID.isEmpty() && m_recentCombo->count() > 0) {
    m_recentCombo->setCurrentIndex(0);
  }
  if (m_linkEdit && m_linkEdit->text().trimmed().isEmpty() &&
      m_recentCombo->currentIndex() >= 0) {
    m_linkEdit->setText(m_recentCombo->currentData().toString());
  }
  m_forgetButton->setEnabled(m_recentCombo->count() > 0);
}

void StreamDialog::onRecentSourceActivated(int index) {
  if (index < 0 || index >= m_recentCombo->count()) {
    return;
  }
  const QString source = m_recentCombo->itemData(index).toString();
  if (source.isEmpty()) {
    return;
  }
  m_linkEdit->setText(source);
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
      return;
    }
    addTorrentLink(source, false);
  });
}

void StreamDialog::forgetRecentSource() {
  const int index = m_recentCombo->currentIndex();
  if (index < 0) {
    return;
  }
  const QString hash = m_recentCombo->itemData(index, Qt::UserRole + 1).toString();
  if (hash.isEmpty()) {
    return;
  }
  if (!CommonUi::askConfirmation(
          this, QStringLiteral("Forget torrent"),
          QStringLiteral("Remove this magnet and its cached file list from the torrent "
                         "history? Saved assignments are kept."),
          QStringLiteral("Forget"), /*destructive=*/true)) {
    return;
  }
  if (!m_history.remove(hash)) {
    setStatus(QStringLiteral("Could not update the torrent history file."), true);
    return;
  }
  reloadHistoryCache();
  refreshRecentSources();
  setStatus(QStringLiteral("Removed the remembered torrent."));
}

void StreamDialog::runSearch() {
  const QString query = m_searchEdit->text().trimmed();
  if (query.isEmpty()) {
    setStatus(QStringLiteral("Type what to search for."), true);
    return;
  }
  rememberTorrentSearch(m_searchHistoryPath, query);
  m_searchHistoryCompleter->setEntries(torrentSearchHistory(m_searchHistoryPath));
  QPointer<TorrentStreamManager> manager(m_manager);
  if (!manager) {
    return;
  }

  m_searchResults->setSortingEnabled(false);
  m_searchResults->clear();
  m_searchResults->hide();
  m_searchButton->setEnabled(false);
  setBusy(true);
  setStatus(QStringLiteral("Searching Jackett and Rutor for \u201c%1\u201d…").arg(query));

  QPointer<StreamDialog> self(this);
  manager->ensureRunning([self, manager, query](bool ok, const QString &error) {
    if (!self) {
      return;
    }
    if (!ok) {
      self->m_searchButton->setEnabled(true);
      self->setBusy(false);
      self->setStatus(QStringLiteral("watchlistd is not reachable: %1").arg(error), true);
      return;
    }
    TorrentStreamClient *client = manager ? manager->client() : nullptr;
    if (!client) {
      self->m_searchButton->setEnabled(true);
      self->setBusy(false);
      self->setStatus(QStringLiteral("watchlistd's client is not available."), true);
      return;
    }
    client->searchTorrents(
        query, [self](bool searchOk, const QList<TorrentSearchResult> &results,
                      const QStringList &warnings, const QString &searchError) {
          if (!self) {
            return;
          }
          self->m_searchButton->setEnabled(true);
          self->setBusy(false);
          if (!searchOk) {
            self->setStatus(searchError, true);
            return;
          }
          for (const TorrentSearchResult &result : results) {
            auto *item = new SearchResultItem(self->m_searchResults);
            item->setText(0, result.name);
            item->setText(1, result.sizeBytes > 0
                                    ? CommonUi::PathUtils::formatBytes(
                                          static_cast<quint64>(result.sizeBytes))
                                    : QStringLiteral("—"));
            item->setText(2, result.seeders >= 0 ? QString::number(result.seeders)
                                                 : QStringLiteral("—"));
            item->setText(3, result.engine);
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
            item->setData(0, kSearchSourceRole, result.source);
            item->setData(0, kSearchPageRole, result.pageUrl);
            item->setData(1, Qt::UserRole, result.sizeBytes);
            item->setData(2, Qt::UserRole, result.seeders);
            item->setToolTip(0, result.name);
          }
          self->m_searchResults->setSortingEnabled(true);
          self->m_searchResults->sortItems(2, Qt::DescendingOrder);
          self->m_searchResults->header()->setSortIndicator(2, Qt::DescendingOrder);
          const bool hasResults = self->m_searchResults->topLevelItemCount() > 0;
          self->m_searchResults->setVisible(hasResults);
          QString summary = hasResults
                                ? QStringLiteral("%1 releases found. Double-click one to "
                                                 "load its files.")
                                      .arg(self->m_searchResults->topLevelItemCount())
                                : QStringLiteral("No releases found.");
          if (!warnings.isEmpty()) {
            summary += QStringLiteral(" ") + warnings.join(QStringLiteral("; "));
          }
          self->setStatus(summary, !hasResults && !warnings.isEmpty());
        });
  });
}

void StreamDialog::loadSearchResult(QTreeWidgetItem *item) {
  if (!item) {
    return;
  }
  const QString source = item->data(0, kSearchSourceRole).toString();
  if (source.isEmpty()) {
    return;
  }
  m_linkEdit->setText(source);
  setBusy(true);
  setStatus(QStringLiteral("Loading %1…").arg(item->text(0)));
  // Reset the previous torrent first: its file ids would otherwise be sent to
  // the new stream while the new metadata is still loading.
  addTorrentLink(source, false, item->text(0));
}

void StreamDialog::applyFileFilter(const QString &text) {
  if (!m_fileModel || !m_files) {
    return;
  }
  const QString needle = text.trimmed();

  std::function<bool(QStandardItem *)> apply = [&](QStandardItem *item) {
    if (!item) {
      return false;
    }
    const QModelIndex parentIndex = item->parent() ? item->parent()->index() : QModelIndex();
    bool visible = false;
    if (item->data(MediaTreeModel::IsMediaRole).toBool()) {
      const QString path = item->data(MediaTreeModel::FullPathRole).toString();
      visible = (needle.isEmpty() || path.contains(needle, Qt::CaseInsensitive)) &&
                (m_fileFolderBoundary.isEmpty() ||
                 streamAssignmentFolderContains(m_fileFolderBoundary, path));
    } else {
      for (int row = 0; row < item->rowCount(); ++row) {
        visible = apply(item->child(row, 0)) || visible;
      }
    }
    m_files->setRowHidden(item->row(), parentIndex, !visible);
    return visible;
  };

  for (int row = 0; row < m_fileModel->rowCount(); ++row) {
    apply(m_fileModel->item(row, 0));
  }
  if (!needle.isEmpty() || !m_fileFolderBoundary.isEmpty()) {
    m_files->expandAll();
  }
}
