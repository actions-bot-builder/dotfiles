#include "mainwindow.h"

#include <common-qt/unsaved_changes.h>
#include <common-qt/ui.h>

#include "mainwindow_helpers.h"

#include "../audio/audio_edit_manager.h"

void MainWindow::prepareForSignalExit() {
  m_exitingOnSignal = true;
  if (m_saveSessionTimer) {
    m_saveSessionTimer->stop();
  }
  if (m_positionCheckpointTimer) {
    m_positionCheckpointTimer->stop();
  }
  saveColumnConfiguration();
}

void MainWindow::closeEvent(QCloseEvent *event) {
  if (AudioEditManager::instance()->hasAnyUnsavedChanges()) {
    QStringList modified = AudioEditManager::instance()->getModifiedFiles();
    QString msg = "The following songs have been modified but changes are not saved:\n";
    for (const QString &file : modified) {
      QStringList actions = AudioEditManager::instance()->getActionsForFile(file);
      msg += QString("- %1 (%2)\n").arg(QFileInfo(file).fileName()).arg(actions.join(", "));
    }
    const CommonUi::UnsavedChangesChoice choice =
        CommonUi::promptUnsavedChanges(this, msg, QStringLiteral("Save"));
    if (choice == CommonUi::UnsavedChangesChoice::Save) {
      for (const QString &file : modified) {
        if (!AudioEditManager::instance()->saveChanges(file)) {
          CommonUi::showWarning(this, QStringLiteral("Save failed"),
                                QStringLiteral("Could not save %1. Your changes are still available to retry.")
                                    .arg(QFileInfo(file).fileName()));
          event->ignore();
          return;
        }
      }
    } else if (choice == CommonUi::UnsavedChangesChoice::Cancel) {
      event->ignore();
      return;
    }
  }

  if (m_coverPreviewHelper) {
    m_coverPreviewHelper->cancelHover();
  }
  m_closingCleanly = !m_exitingOnSignal;
  saveColumnConfiguration();
  QWidget::closeEvent(event);
}

void MainWindow::moveEvent(QMoveEvent *event) {
  QWidget::moveEvent(event);
  if (m_saveSessionTimer && isVisible() && !m_restoringSession) {
    m_saveSessionTimer->start();
  }
}

void MainWindow::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  if (m_saveSessionTimer && isVisible() && !m_restoringSession) {
    m_saveSessionTimer->start();
  }
  if (m_playbackControlsWidget && m_coverArtLabel) {
    const int targetSize = m_playbackControlsWidget->height();
    if (targetSize > 30 && m_coverArtLabel->height() != targetSize) {
      m_coverArtLabel->setFixedSize(targetSize, targetSize);
      updateCoverArt(m_audio->currentFilePath());
    }
  }
  updateNowPlayingLabel();
  if (m_columnPersistence) {
    m_columnPersistence->refreshFlexColumn();
  }
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
  const auto playlistPosition = [this, watched](const QPoint &position) {
    if (watched == m_playlistView->viewport()) {
      return position;
    }
    return m_playlistView->viewport()->mapFrom(m_playlistView, position);
  };
  if (watched == m_waveSeekBar &&
      (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease)) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::MiddleButton) {
      return true;
    }
  }
  if (m_trackTable && watched == m_trackTable->viewport() && event->type() == QEvent::Resize &&
      m_columnPersistence) {
    m_columnPersistence->refreshFlexColumn();
  }

  if (m_trackTable && (watched == m_trackTable || watched == m_trackTable->viewport()) &&
      event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Up && key->modifiers() == Qt::NoModifier && m_searchEdit &&
        m_trackTable->currentIndex().row() == 0) {
      m_searchEdit->setFocus(Qt::ShortcutFocusReason);
      return true;
    }
  }

  if (m_playlistView && (watched == m_playlistView || watched == m_playlistView->viewport())) {
    if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
      const QMimeData *mime = event->type() == QEvent::DragEnter
                                  ? static_cast<QDragEnterEvent *>(event)->mimeData()
                                  : static_cast<QDragMoveEvent *>(event)->mimeData();
      const QPoint position = event->type() == QEvent::DragEnter
                                  ? playlistPosition(
                                        static_cast<QDragEnterEvent *>(event)->position().toPoint())
                                  : playlistPosition(
                                        static_cast<QDragMoveEvent *>(event)->position().toPoint());
      if (!localFilePaths(mime).isEmpty()) {
        auto *drag = static_cast<QDropEvent *>(event);
        setPlaylistDropTarget(m_playlistView->indexAt(position));
        drag->acceptProposedAction();
        return true;
      }
    } else if (event->type() == QEvent::DragLeave) {
      setPlaylistDropTarget({});
    } else if (event->type() == QEvent::Drop) {
      auto *drop = static_cast<QDropEvent *>(event);
      const QStringList files = localFilePaths(drop->mimeData());
      if (!files.isEmpty()) {
        const QModelIndex target =
            m_playlistView->indexAt(playlistPosition(drop->position().toPoint()));
        setPlaylistDropTarget({});
        if (target.isValid()) {
          drop->acceptProposedAction();
          addDroppedFilesToPlaylist(files, target.data(Qt::DisplayRole).toString());
        } else {
          drop->ignore();
        }
        return true;
      }
    }
  }

  if (m_nowPlayingLabel && watched == m_nowPlayingLabel &&
      event->type() == QEvent::Resize) {
    updateNowPlayingLabel();
  }

  if (m_nowPlayingLabel && watched == m_nowPlayingLabel &&
      event->type() == QEvent::MouseButtonRelease) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::LeftButton &&
        (m_nowPlayingLabel->rect().isEmpty() || m_nowPlayingLabel->rect().contains(mouse->pos())) &&
        !m_audio->currentFilePath().isEmpty()) {
      focusCurrentTrackInList();
      return true;
    }
  }

  if (m_coverArtLabel && watched == m_coverArtLabel) {
    if (event->type() == QEvent::Enter) {
      const QString cur = m_audio->currentFilePath();
      if (!cur.isEmpty() && m_coverPreviewHelper) {
        m_coverPreviewHelper->startHover(cur);
      }
    } else if (event->type() == QEvent::Leave) {
      if (m_coverPreviewHelper) {
        m_coverPreviewHelper->cancelHover();
      }
    } else if (event->type() == QEvent::MouseButtonPress) {
      if (m_coverPreviewHelper) {
        m_coverPreviewHelper->cancelHover();
      }
    } else if (event->type() == QEvent::MouseButtonRelease) {
      auto *mouse = static_cast<QMouseEvent *>(event);
      if (mouse->button() == Qt::LeftButton && !m_hasCoverArt) {
        onAddCoverArtClicked();
        return true;
      }
    }
  }

  return QWidget::eventFilter(watched, event);
}

void MainWindow::setPlaylistDropTarget(const QModelIndex &index) {
  if (m_playlistDropTarget == index) {
    return;
  }
  if (m_playlistDropTarget.isValid()) {
    m_playlistView->model()->setData(m_playlistDropTarget, false, kPlaylistDropTargetRole);
  }
  m_playlistDropTarget = index;
  if (m_playlistDropTarget.isValid()) {
    m_playlistView->model()->setData(m_playlistDropTarget, true, kPlaylistDropTargetRole);
  }
}
