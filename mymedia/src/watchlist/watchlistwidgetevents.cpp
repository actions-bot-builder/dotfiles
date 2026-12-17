#include "watchlist/watchlistwidget.h"
#include "watchlist/watchlistrowmenu.h"

#include <common-qt/widgets.h>
#include <common-qt/ui.h>
#include <common-qt/text_popover.h>

#include <QCursor>
#include <QPointer>
#include <QTimer>


void WatchlistWidget::showContextMenu(QListView *view, const QPoint &pos, bool allowReorder) {
  m_contextMenuOriginWidget = view;
  rowMenu()->show(view, pos, allowReorder);
  m_contextMenuOriginWidget = nullptr;
}

WatchlistRowMenu *WatchlistWidget::rowMenu() {
  if (m_rowMenu) {
    return m_rowMenu;
  }
  WatchlistRowMenu::Actions actions;
  actions.copySelection = [this]() { copySelectedTitles(); };
  actions.searchAnnasArchive = [this](const QString &imdbId) { openInAnnasArchive(imdbId); };
  actions.setPoster = [this](const QString &imdbId) { setPosterForItem(imdbId); };
  actions.setKindleIgnored = [this](const QString &imdbId, bool ignored) {
    m_client->setItemKindleIgnored(imdbId, ignored);
  };
  actions.kindleImportRestored = [this](const QString &) {
    refreshReviewPostersButton();
    if (m_statusController) {
      m_statusController->showSuccess(
          QStringLiteral("This book will be imported from the Kindle again."));
    }
  };
  actions.promptCollectionName = [this]() -> QString {
    if (m_collectionNamePrompt) {
      return m_collectionNamePrompt().trimmed();
    }
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, QStringLiteral("Create collection"),
                              QStringLiteral("Collection name:"), QLineEdit::Normal, QString(), &ok)
            .trimmed();
    return ok ? name : QString();
  };
  actions.assignCollection = [this](const QStringList &ids, const QString &name) {
    assignCollection(ids, name);
  };
  actions.playlists = [this]() {
    return m_client ? m_client->cachedPlaylists() : QList<PlaylistEntry>();
  };
  actions.setPlaylistMembership = [this](const QString &name, const QStringList &ids,
                                         bool present, const std::function<void(bool)> &finished) {
    if (!m_client) {
      if (finished) {
        finished(false);
      }
      return;
    }
    const QPointer<WatchlistWidget> self(this);
    m_client->setPlaylistMembership(name, ids, present,
                                    [self, name, finished](bool success, const QString &error) {
                                      if (!self || success) {
                                        if (finished) {
                                          finished(success);
                                        }
                                        return;
                                      }
                                      if (self->m_statusController) {
                                        self->m_statusController->showError(
                                            QStringLiteral("Could not update '%1': %2")
                                                .arg(name, error));
                                      }
                                      if (finished) {
                                        finished(false);
                                      }
                                    });
  };
  actions.showLocalMedia = [this](const QString &imdbId) {
    const MediaItem *item = m_model->showById(imdbId);
    if (!item) {
      return;
    }
    if (!item->localPath.isEmpty()) {
      openMediaTreeAt(item->localPath, m_model->lastWatchedPath(imdbId), m_contextMenuOriginWidget);
      return;
    }
    // Nothing local to walk: show the tree the peer serves over WebDAV.
    withRemoteSource(imdbId, [this](const MediaItem &current, const RemoteMediaSource &source) {
      if (source.isValid()) {
        openRemoteFolder(source);
      } else {
        showNoServerTooltip(current.remoteHosts);
      }
    });
  };
  actions.streamTorrent = [this](const QString &imdbId) {
    const MediaItem *item = m_model ? m_model->showById(imdbId) : nullptr;
    if (!item) {
      return;
    }
    emit streamTorrentRequested(item->title, item->id);
  };
  actions.setBacklog = [this](const QString &imdbId) { setBacklogFor(imdbId); };
  actions.setIgnored = [this](const QString &imdbId) { setIgnoredFor(imdbId); };
  actions.fullyIgnore = [this](const QString &imdbId) { fullyIgnoreShowFor(imdbId); };
  actions.reorderToFirst = [this](const QString &imdbId) { reorderToFirstInCategory(imdbId); };
  actions.trash = [this](const QString &imdbId) { deleteSelected(imdbId); };
  actions.restore = [this](const QString &imdbId) { requestRestore(imdbId); };
  actions.isAnilistIssuesIgnored = [this](const QString &id) { return isAnilistIssueIgnored(id); };
  actions.toggleIgnoreAnilistIssues = [this](const QString &id, bool ignored) {
    setAnilistIssueIgnored(id, ignored);
  };
  m_rowMenu = new WatchlistRowMenu(m_model, this, std::move(actions), this);
  return m_rowMenu;
}

QMenu *WatchlistWidget::buildRowMenu(QListView *view, const QModelIndex &index, bool allowReorder) {
  return rowMenu()->build(view, index, allowReorder);
}

void WatchlistWidget::reorderToFirstInCategory(const QString &imdbId) {
  if (!m_model || !m_listView || !m_model->reorderShowToFirst(imdbId)) {
    return;
  }
  for (int row = 0; row < m_model->rowCount(); ++row) {
    if (m_model->data(m_model->index(row, 0), WatchlistModel::ImdbIdRole)
            .toString()
            .compare(imdbId, Qt::CaseInsensitive) == 0) {
      const QModelIndex reorderedIndex = m_model->index(row, 0);
      m_listView->setCurrentIndex(reorderedIndex);
      m_listView->scrollTo(reorderedIndex, QAbstractItemView::PositionAtTop);
      break;
    }
  }
}

void WatchlistWidget::copySelectedTitles() {
  if (!m_listView || !m_listView->selectionModel()) {
    return;
  }

  CommonUi::ModelUtils::copySelectedRowsText(m_listView, WatchlistModel::TitleRole);
}

void WatchlistWidget::exportFilteredTitles() {
  CommonUi::Clipboard::copyText(m_model->matchedTitles().join('\n'));
}

bool WatchlistWidget::eventFilter(QObject *obj, QEvent *event) {
  if (obj == m_lanPanel || obj == m_lanDotLabel || obj == m_lanCountLabel ||
      obj == m_lanConnectDivider || obj == m_lanConnectButton) {
    if (event->type() == QEvent::Enter && m_lanPanel) {
      if (m_lanPopover) {
        QStringList lines;
        if (m_cachedLanPeers.isEmpty()) {
          lines.append(QStringLiteral("No peers discovered on the local network."));
        } else {
          lines.append(QStringLiteral("Discovered LAN peers:"));
          for (const auto &p : m_cachedLanPeers) {
            if (p.serving && p.port > 0) {
              lines.append(QStringLiteral("• %1 (serving on port %2)").arg(p.hostname).arg(p.port));
            } else if (p.serving) {
              lines.append(QStringLiteral("• %1 (serving)").arg(p.hostname));
            } else {
              lines.append(QStringLiteral("• %1 (not serving)").arg(p.hostname));
            }
          }
        }
        m_lanPopover->showText(lines.join(QLatin1Char('\n')), QCursor::pos());
      }
    } else if (event->type() == QEvent::Leave && m_lanPanel) {
      QTimer::singleShot(0, this, [this]() {
        const QPoint localPos = m_lanPanel->mapFromGlobal(QCursor::pos());
        if (!m_lanPanel->rect().contains(localPos) && m_lanPopover) {
          m_lanPopover->hide();
        }
      });
    }
  }

  if (m_listView &&
      (obj == m_listView || (m_listView->viewport() && obj == m_listView->viewport()))) {
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
      m_listView->viewport()->update();
    }
    if (event->type() == QEvent::Leave) {
      if (m_delegate) {
        m_delegate->hideNotesPopover();
      }
    }
    if (event->type() == QEvent::Resize) {
      if (m_lazyReloader) {
        m_lazyReloader->trigger();
      }
    }
  }

  if (m_latestWatchedView &&
      (obj == m_latestWatchedView || obj == m_latestWatchedView->viewport()) &&
      (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
    m_latestWatchedView->viewport()->update();
  }

  if (m_relatedItemsView &&
      (obj == m_relatedItemsView || obj == m_relatedItemsView->viewport())) {
    if (event->type() == QEvent::Resize) {
      updatePinnedThumbnails();
    }
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
      m_relatedItemsView->viewport()->update();
    }
  }

  const bool isWatchlistViewport =
      (m_latestWatchedView && obj == m_latestWatchedView->viewport()) ||
      (m_relatedItemsView && obj == m_relatedItemsView->viewport()) ||
      (m_listView && obj == m_listView->viewport());
  if (isWatchlistViewport && event->type() == QEvent::Resize) {
    updatePinnedThumbnails();
  }

  if (m_latestWatchedView && m_latestWatchedView->viewport() &&
      obj == m_latestWatchedView->viewport() && event->type() == QEvent::MouseButtonDblClick) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::LeftButton) {
      const QModelIndex index = m_latestWatchedView->indexAt(mouse->position().toPoint());
      if (index.isValid()) {
        playLatestWatchedItem(index);
        return true;
      }
    }
  }

  if (m_latestWatchedView && m_latestWatchedView->viewport() &&
      obj == m_latestWatchedView->viewport() && event->type() == QEvent::MouseButtonRelease) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::MiddleButton) {
      const QModelIndex index = m_latestWatchedView->indexAt(mouse->position().toPoint());
      const QString imdbId = index.data(WatchlistModel::ImdbIdRole).toString();
      const QString localPath = index.data(WatchlistModel::LocalFolderRole).toString();
      if (!imdbId.isEmpty() && !localPath.isEmpty()) {
        m_latestWatchedView->setFocus(Qt::MouseFocusReason);
        openMediaTreeAt(localPath, m_model->lastWatchedPath(imdbId), m_latestWatchedView);
        return true;
      }
    }
  }

  // The delegate can miss a pointer move when the hovered row did not change
  // (e.g. after visiting the other list), which left the previous cursor behind.
  // Set the playable-card cursor on entry and on every raw move as a fallback.
  if (m_listView && m_listView->viewport()) {
    const bool isMain = obj == m_listView->viewport();
    const bool isLatest = m_latestWatchedView && m_latestWatchedView->viewport() &&
                          obj == m_latestWatchedView->viewport();
    if (isMain || isLatest) {
      QListView *view = isMain ? m_listView : m_latestWatchedView;
      if (event->type() == QEvent::Leave) {
        view->viewport()->setCursor(Qt::ArrowCursor);
      } else if (event->type() == QEvent::Enter || event->type() == QEvent::MouseMove) {
        const QPoint pos = event->type() == QEvent::MouseMove
                               ? static_cast<QMouseEvent *>(event)->position().toPoint()
                               : view->viewport()->mapFromGlobal(QCursor::pos());
        const QModelIndex index = view->indexAt(pos);
        const bool playable =
            index.isValid() &&
            (!index.data(WatchlistModel::LocalFolderRole).toString().isEmpty() ||
             !index.data(WatchlistModel::RemoteAvailabilityRole).toString().isEmpty());
        view->viewport()->setCursor(playable ? Qt::PointingHandCursor : Qt::ArrowCursor);
      }
    }
  }

  if (m_relatedItemsView && m_relatedItemsView->viewport() &&
      obj == m_relatedItemsView->viewport()) {
    if (event->type() == QEvent::Leave) {
      m_relatedItemsView->viewport()->setCursor(Qt::ArrowCursor);
    } else if (event->type() == QEvent::Enter || event->type() == QEvent::MouseMove) {
      const QPoint pos = event->type() == QEvent::MouseMove
                             ? static_cast<QMouseEvent *>(event)->position().toPoint()
                             : m_relatedItemsView->viewport()->mapFromGlobal(QCursor::pos());
      m_relatedItemsView->viewport()->setCursor(
          m_relatedItemsView->indexAt(pos).isValid() ? Qt::PointingHandCursor
                                                     : Qt::ArrowCursor);
    }
  }

  if (event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);

    if (obj == m_search && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
      if (m_search->flushFilter()) {
        applyFilter();
      }
      playSelectedMedia();
      return true;
    }
    if (m_listView &&
        (obj == m_listView || (m_listView->viewport() && obj == m_listView->viewport()))) {
      if (key->key() == Qt::Key_Up && m_listView->currentIndex().row() == 0 && m_focusNavigator &&
          m_focusNavigator->lastFocusSource()) {
        if (m_delegate && m_delegate->isButtonFocused()) {
          m_delegate->setButtonFocused(false);
          m_listView->viewport()->update();
        }
        m_focusNavigator->lastFocusSource()->setFocus();
        return true;
      }
      if (key->key() == Qt::Key_Tab) {
        if (m_delegate && m_delegate->isButtonFocused()) {
          m_delegate->setButtonFocused(false);
          m_listView->viewport()->update();
          return false;
        }
        const QModelIndex cur = m_listView->currentIndex();
        const QString localPath = cur.data(WatchlistModel::LocalFolderRole).toString();
        if (!localPath.isEmpty()) {
          m_delegate->setButtonFocused(true, cur);
          m_listView->viewport()->update();
          return true;
        }
      } else if (key->key() == Qt::Key_Backtab) {
        if (m_delegate && m_delegate->isButtonFocused()) {
          m_delegate->setButtonFocused(false);
          m_listView->viewport()->update();
          return true;
        }
      } else if (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down ||
                 key->key() == Qt::Key_PageUp || key->key() == Qt::Key_PageDown) {
        if (m_delegate && m_delegate->isButtonFocused()) {
          m_delegate->setButtonFocused(false);
          m_listView->viewport()->update();
        }
      } else if (key->key() == Qt::Key_Home) {
        if (m_delegate && m_delegate->isButtonFocused()) {
          m_delegate->setButtonFocused(false);
          m_listView->viewport()->update();
        }
        if (m_model && m_model->rowCount() > 0) {
          selectListIndex(m_model->index(0, 0));
        }
        return true;
      } else if (key->key() == Qt::Key_End) {
        if (m_delegate && m_delegate->isButtonFocused()) {
          m_delegate->setButtonFocused(false);
          m_listView->viewport()->update();
        }
        if (m_model && m_model->rowCount() > 0) {
          selectListIndex(m_model->index(m_model->rowCount() - 1, 0));
        }
        return true;
      } else if (key->key() == Qt::Key_Escape) {
        if (m_delegate && m_delegate->isButtonFocused()) {
          m_delegate->setButtonFocused(false);
          m_listView->viewport()->update();
          return true;
        }
      } else if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
        if (!openFocusedMediaTree()) {
          playSelectedMedia();
        }
        return true;
      } else if (key->key() == Qt::Key_Space && openFocusedMediaTree()) {
        return true;
      } else if (key->key() == Qt::Key_Delete) {
        if (isMediaTreePopupVisible()) {
          return false;
        }
        const MediaItem *s = currentItem();
        if (s && !s->isDeleted && !m_model->isSessionDeleted(s->id)) {
          deleteSelected();
        }
        return true;
      }
    }
  }
  return QWidget::eventFilter(obj, event);
}
