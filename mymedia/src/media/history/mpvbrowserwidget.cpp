#include "media/history/mpvbrowserwidget.h"

#include <utility>
#include "api/watchlistclient.h"
#include <common-qt/ui.h>
#include "media/media_prelude.h"
#include "media/history/historydelegate.h"
#include "app/styles.h"
#include "media/history/historyloader.h"
#include "media/history/historymodel.h"
#include "streaming/core/streamassignments.h"
#include "streaming/core/streamassignmentservice.h"
#include "watchorder/watchordermodels.h"
#include <common-qt/async_task.h>
#include <common-qt/thumbnail_manager.h>

#include <common-qt/widgets.h>

#include <algorithm>


MpvBrowserWidget::MpvBrowserWidget(FolderManager *folderMgr, SettingsManager *settingsMgr,
                                   ThumbnailManager *thumbMgr,
                                   WatchlistClient *workspace, QWidget *parent,
                                   std::function<QList<MediaItem>()> watchlistSnapshotLoader,
                                   StreamAssignmentService *streamAssignments)
    : QWidget(parent), m_folderMgr(folderMgr), m_settingsMgr(settingsMgr), m_thumbMgr(thumbMgr),
      m_client(workspace), m_watchlistSnapshotLoader(std::move(watchlistSnapshotLoader)),
      m_streamAssignments(streamAssignments), m_fileWatcher(new QFileSystemWatcher(this)) {
  setupUi();
}

MpvBrowserWidget::~MpvBrowserWidget() = default;

void MpvBrowserWidget::initialize() {
  if (m_initialized) {
    return;
  }
  m_initialized = true;

  m_historyPath = QDir::homePath() + "/.config/mpv/mpvHistory.log";
  startHistoryLoad();

  connect(m_thumbMgr, &ThumbnailManager::thumbnailLoaded, this,
          [this](const QString &) { m_historyView->viewport()->update(); });

  connect(m_folderMgr, &FolderManager::foldersChanged, this, [this]() {
    m_mediaTree->setRootFolders(m_folderMgr->existingFolders());
    updateIncompleteWatches();
    emit foldersUpdated(m_folderMgr->existingFolders());
  });

  connect(m_settingsMgr, &SettingsManager::settingsChanged, this, [this]() {
    m_historyModel->setIgnoredFolders(m_settingsMgr->ignoredFolders());
    m_header->setStatusText(QString("Showing %1 of %2 history entries")
                                .arg(m_historyModel->matchedCount())
                                .arg(m_historyModel->totalCount()));
  });

  connect(m_fileWatcher, &QFileSystemWatcher::directoryChanged, this,
          &MpvBrowserWidget::checkIncompleteFiles);

  m_mediaTree->setRootFolders(m_folderMgr->existingFolders());

  m_incompleteTimer = new QTimer(this);
  m_incompleteTimer->setInterval(5000);
  connect(m_incompleteTimer, &QTimer::timeout, this, &MpvBrowserWidget::checkIncompleteFiles);
  m_incompleteTimer->start();
}

void MpvBrowserWidget::focusSearch() {
  m_header->searchEdit()->setFocus();
  m_header->searchEdit()->selectAll();
}

void MpvBrowserWidget::refreshAll() {
  m_folderMgr->load();
  m_settingsMgr->load();
  m_historyModel->setIgnoredFolders(m_settingsMgr->ignoredFolders());
  if (!m_initialized) {
    return;
  }
  m_mediaTree->setRootFolders(m_folderMgr->existingFolders());
  checkIncompleteFiles();
  updateIncompleteWatches();

  startHistoryLoad();
}

void MpvBrowserWidget::selectAndExpandFolder(const QString &folderPath) {
  if (folderPath.isEmpty())
    return;
  initialize();

  if (!m_mediaTree->focusPath(folderPath)) {
    m_mediaTree->treeView()->setFocus();
  }
}

bool MpvBrowserWidget::isExcludeMissing() const {
  return m_excludeMissingCheck ? m_excludeMissingCheck->isChecked() : false;
}

void MpvBrowserWidget::setExcludeMissing(bool exclude) {
  if (m_excludeMissingCheck) {
    m_excludeMissingCheck->setChecked(exclude);
  }
}

bool MpvBrowserWidget::eventFilter(QObject *obj, QEvent *event) {
  if (!m_mediaTree || !m_historyView) {
    return QWidget::eventFilter(obj, event);
  }
  QTreeView *mediaTree = m_mediaTree->treeView();

  if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
    m_historyView->viewport()->update();
    mediaTree->viewport()->update();
  }

  if (event->type() == QEvent::MouseButtonRelease) {
    auto *mouseEvent = static_cast<QMouseEvent *>(event);
    if (mouseEvent->button() == Qt::MiddleButton &&
        (obj == m_historyView || obj == m_historyView->viewport())) {
      const HistoryEntry *entry =
          m_historyModel->entryForIndex(m_historyView->indexAt(mouseEvent->pos()));
      if (entry && !entry->isTorrent) {
        revealHistoryPath(entry->rawPath);
        return true;
      }
    }
  }

  const auto selectHistory = [this]() {
    if (!m_historyView->currentIndex().isValid()) {
      selectFirstHistory();
    } else if (m_historyView->selectionModel()) {
      m_historyView->selectionModel()->select(m_historyView->currentIndex(),
                                              QItemSelectionModel::ClearAndSelect |
                                                  QItemSelectionModel::Rows);
    }
  };
  const auto selectMedia = [this]() {
    QTreeView *tree = m_mediaTree->treeView();
    if (!tree->currentIndex().isValid()) {
      selectFirstMedia();
    } else if (tree->selectionModel()) {
      tree->selectionModel()->select(tree->currentIndex(), QItemSelectionModel::ClearAndSelect |
                                                               QItemSelectionModel::Rows);
    }
  };

  if (event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);

    if (keyEvent->key() == Qt::Key_Space &&
        (obj == m_historyView || obj == m_historyView->viewport())) {
      const HistoryEntry *entry = m_historyModel->entryForIndex(m_historyView->currentIndex());
      if (entry && !entry->isTorrent) {
        revealHistoryPath(entry->rawPath);
        return true;
      }
      if (entry && entry->isTorrent) {
        return true;
      }
    }

    if (obj == m_historyView || obj == m_historyView->viewport()) {
      if (keyEvent->key() == Qt::Key_Right) {
        mediaTree->setFocus();
        selectMedia();
        m_historyView->viewport()->update();
        mediaTree->viewport()->update();
        return true;
      }
    } else if (obj == mediaTree || obj == mediaTree->viewport()) {
      if (keyEvent->key() == Qt::Key_Left) {
        const QModelIndex cur = mediaTree->currentIndex();
        const bool isTopLevel = !cur.isValid() || !cur.parent().isValid();

        if (isTopLevel) {
          if (cur.isValid() && mediaTree->isExpanded(cur)) {
            mediaTree->collapse(cur);
            return true;
          }
          m_historyView->setFocus();
          selectHistory();
          m_historyView->viewport()->update();
          mediaTree->viewport()->update();
          return true;
        }
      }
    }
  }
  return QWidget::eventFilter(obj, event);
}
