#include "watchlist/view/watchlistrowmenu.h"
#include <common-qt/ui.h>

#include <common-qt/browser_launcher.h>
#include <common-qt/code_view_dialog.h>
#include <common-qt/persistent_menu.h>

#include <common-qt/widgets.h>

#include <QItemSelectionModel>
#include <QPointer>

namespace {

/// The collections in use, from the rows the model holds; a collection exists
/// only as long as some title names it.
QStringList collectionNames(const WatchlistModel *model) {
  QStringList names;
  if (!model) {
    return names;
  }
  for (const MediaItem &item : model->allShowsRef()) {
    if (!item.collection.isEmpty() && !names.contains(item.collection, Qt::CaseInsensitive)) {
      names.append(item.collection);
    }
  }
  names.sort(Qt::CaseInsensitive);
  return names;
}

}

WatchlistRowMenu::WatchlistRowMenu(WatchlistModel *model, QWidget *host, Actions actions,
                                   QObject *parent)
    : QObject(parent), m_model(model), m_host(host), m_actions(std::move(actions)) {}

QStringList WatchlistRowMenu::collectionTargets(QListView *view, const QModelIndex &index,
                                                bool allowReorder) const {
  const QString imdbId = index.data(WatchlistModel::ImdbIdRole).toString();
  if (!allowReorder || !view || !view->selectionModel()) {
    return {imdbId};
  }
  const QModelIndexList selected = view->selectionModel()->selectedRows();
  if (selected.size() <= 1) {
    return {imdbId};
  }
  QStringList ids;
  for (const QModelIndex &row : selected) {
    ids.append(row.data(WatchlistModel::ImdbIdRole).toString());
  }
  return ids.contains(imdbId) ? ids : QStringList{imdbId};
}

void WatchlistRowMenu::show(QListView *view, const QPoint &pos, bool allowReorder) {
  if (!view) {
    return;
  }
  const QModelIndex index = view->indexAt(pos);
  if (!index.isValid()) {
    return;
  }
  // The latest-watched panel is a selection-free proxy view: there is no row to
  // select, and the actions target only the card under the cursor.
  if (allowReorder) {
    QItemSelectionModel *selectionModel = view->selectionModel();
    if (selectionModel && !selectionModel->isSelected(index)) {
      view->setCurrentIndex(index);
      selectionModel->select(index,
                             QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
  }
  QMenu *menu = build(view, index, allowReorder);
  menu->exec(view->viewport()->mapToGlobal(pos));
  menu->deleteLater();
}

void WatchlistRowMenu::showForItem(const QString &imdbId, const QPoint &globalPos) {
  QMenu *menu = buildForItem(imdbId, true);
  if (!menu->isEmpty()) {
    menu->exec(globalPos);
  }
  menu->deleteLater();
}

QMenu *WatchlistRowMenu::build(QListView *view, const QModelIndex &index, bool allowReorder) {
  if (!view || !index.isValid()) {
    return new QMenu(m_host);
  }
  const QString imdbId = index.data(WatchlistModel::ImdbIdRole).toString();
  const QString localPath = index.data(WatchlistModel::LocalFolderRole).toString();
  const bool isItemDeleted = index.data(WatchlistModel::IsDeletedRole).toBool();
  const QStringList targetIds = collectionTargets(view, index, allowReorder);
  return buildMenu(imdbId, localPath, isItemDeleted, targetIds, allowReorder, true);
}

QMenu *WatchlistRowMenu::buildForItem(const QString &imdbId, bool allowReorder) {
  const MediaItem *found = m_model ? m_model->showById(imdbId) : nullptr;
  if (!found) {
    return new QMenu(m_host);
  }
  const bool isItemDeleted = found->isDeleted || m_model->isSessionDeleted(found->id);
  return buildMenu(found->id, m_model->localFolderFor(*found), isItemDeleted,
                   QStringList{found->id}, allowReorder, false);
}

QMenu *WatchlistRowMenu::buildMenu(const QString &imdbId, const QString &localPath,
                                   bool isItemDeleted, const QStringList &targetIds,
                                   bool allowReorder, bool useViewSelection) {
  auto *menu = new QMenu(m_host);
  // The fixed panel's proxy maps to a different source row, so resolve by id.
  const MediaItem *found = m_model ? m_model->showById(imdbId) : nullptr;
  const bool hasItem = found != nullptr;
  const MediaItem item = hasItem ? *found : MediaItem();
  const bool collectionTargetsReading = [this, &targetIds]() {
    for (const QString &id : targetIds) {
      const MediaItem *candidate = m_model ? m_model->showById(id) : nullptr;
      if (!candidate || !candidate->isReading()) {
        return false;
      }
    }
    return true;
  }();

  const QString provider = hasItem ? item.providerDisplayName() : QStringLiteral("IMDb");
  QAction *copyTitlesAction = menu->addAction(CommonUi::Icons::themeIcon({QStringLiteral("edit-copy")}), "Copy titles");
  connect(copyTitlesAction, &QAction::triggered, menu, [this, useViewSelection, hasItem, item]() {
    if (useViewSelection && m_actions.copySelection) {
      m_actions.copySelection();
    } else if (hasItem) {
      CommonUi::Clipboard::copyText(item.title);
    }
  });
  QAction *copyUrlAction =
      menu->addAction(CommonUi::Icons::themeIcon({QStringLiteral("edit-copy")}), QStringLiteral("Copy %1 URL").arg(provider));
  connect(copyUrlAction, &QAction::triggered, menu, [hasItem, item]() {
    if (hasItem) {
      CommonUi::Clipboard::copyText(item.providerUrl());
    }
  });
  QAction *openImdbAction = menu->addAction(CommonUi::Icons::web(),
                                            QStringLiteral("Open in %1").arg(provider));
  connect(openImdbAction, &QAction::triggered, menu, [hasItem, item]() {
    if (hasItem) {
      CommonUi::openUrlInBrowser(item.providerUrl());
    }
  });

  if (hasItem) {
    QAction *rawDataAction =
        menu->addAction(CommonUi::Icons::themeIcon({QStringLiteral("text-x-generic")}, QStyle::SP_FileIcon), QStringLiteral("Show raw data"));
    connect(rawDataAction, &QAction::triggered, menu, [this, item]() {
      QJsonObject rawData = item.toJsonObject();
      if (!item.localPath.isEmpty()) {
        rawData.insert(QStringLiteral("local_path"), item.localPath);
      }
      CommonUi::CodeViewDialog::showJson(rawData, QStringLiteral("Raw data — %1").arg(item.title),
                                         m_host);
    });
  }

  if (hasItem && item.isReading() && !isItemDeleted) {
    if (m_actions.setPoster) {
      QAction *posterAction =
          menu->addAction(CommonUi::Icons::themeIcon({QStringLiteral("image-x-generic")}, QStyle::SP_FileIcon), QStringLiteral("Set poster…"));
      connect(posterAction, &QAction::triggered, menu,
              [this, imdbId]() { m_actions.setPoster(imdbId); });
    }
  }

  // An imported book the user ignored from the review dialog can be brought
  // back here; otherwise the Kindle dialog's own list is the only place. It
  // sits outside the "reading" block: an ignored book may be unread, finished
  // or not a reading item at all.
  if (hasItem && !isItemDeleted && item.kindleIgnored && m_actions.setKindleIgnored) {
    QAction *unignoreImport =
        menu->addAction(CommonUi::Icons::themeIcon({QStringLiteral("edit-undo")}), QStringLiteral("Unignore Kindle import"));
    connect(unignoreImport, &QAction::triggered, menu, [this, imdbId]() {
      m_actions.setKindleIgnored(imdbId, false);
      if (m_actions.kindleImportRestored) {
        m_actions.kindleImportRestored(imdbId);
      }
    });
  }

  if (collectionTargetsReading && !isItemDeleted && m_actions.assignCollection) {
    QMenu *collectionMenu =
        menu->addMenu(CommonUi::Icons::themeIcon({QStringLiteral("folder-new")}, QStyle::SP_FileDialogNewFolder), QStringLiteral("Collection"));
    QAction *createCollectionAction =
        collectionMenu->addAction(QStringLiteral("Create collection…"));
    connect(createCollectionAction, &QAction::triggered, menu, [this, targetIds]() {
      QString name;
      if (m_actions.promptCollectionName) {
        name = m_actions.promptCollectionName().trimmed();
      } else {
        bool ok = false;
        name = QInputDialog::getText(m_host, QStringLiteral("Create collection"),
                                     QStringLiteral("Collection name:"), QLineEdit::Normal,
                                     QString(), &ok)
                   .trimmed();
        if (!ok) {
          name.clear();
        }
      }
      if (!name.isEmpty()) {
        m_actions.assignCollection(targetIds, name);
      }
    });

    QMenu *addToMenu = collectionMenu->addMenu(QStringLiteral("Add to collection"));
    const QStringList names = collectionNames(m_model);
    for (const QString &name : names) {
      QAction *action = addToMenu->addAction(name);
      connect(action, &QAction::triggered, menu,
              [this, targetIds, name]() { m_actions.assignCollection(targetIds, name); });
    }
    if (names.isEmpty()) {
      QAction *empty = addToMenu->addAction(QStringLiteral("No collections yet"));
      empty->setEnabled(false);
    }

    const bool anyCollected = [this, &targetIds]() {
      for (const QString &id : targetIds) {
        const MediaItem *candidate = m_model ? m_model->showById(id) : nullptr;
        if (candidate && !candidate->collection.isEmpty()) {
          return true;
        }
      }
      return false;
    }();
    QAction *removeCollectionAction =
        collectionMenu->addAction(QStringLiteral("Remove from collection"));
    removeCollectionAction->setEnabled(anyCollected);
    connect(removeCollectionAction, &QAction::triggered, menu,
            [this, targetIds]() { m_actions.assignCollection(targetIds, QString()); });
  }

  // Playlists hold any title, including books, so the submenu is not limited to
  // the reading or the film entries. A persistent submenu stays open while its
  // checkable entries toggle, so several playlists can be picked in one pass.
  if (hasItem && !isItemDeleted && m_actions.setPlaylistMembership) {
    auto *playlistMenu =
        new CommonUi::PersistentMenu(QStringLiteral("Playlists"), m_host);
    playlistMenu->setIcon(CommonUi::Icons::themeIcon({QStringLiteral("list-add")}));
    menu->addMenu(playlistMenu);

    const QList<PlaylistEntry> playlists =
        m_actions.playlists ? m_actions.playlists() : QList<PlaylistEntry>();
    for (const PlaylistEntry &playlist : playlists) {
      int present = 0;
      for (const QString &id : targetIds) {
        if (playlist.contains(id)) {
          ++present;
        }
      }
      // The checkbox describes the whole selection: a partial match names how
      // many of the targets are already in it.
      QAction *action = playlistMenu->addCheckableAction(playlist.name, present > 0);
      if (present > 0 && present < targetIds.size()) {
        action->setText(QStringLiteral("%1  (%2 of %3)")
                            .arg(playlist.name)
                            .arg(present)
                            .arg(targetIds.size()));
      }
      const QString name = playlist.name;
      const QStringList ids = targetIds;
      const bool initiallyChecked = present > 0;
      const QString initialText = action->text();
      const QPointer<QAction> guardedAction(action);
      connect(action, &QAction::triggered, this, [this, name, ids, initiallyChecked,
                                                   initialText, guardedAction](bool add) {
        if (m_actions.setPlaylistMembership) {
          guardedAction->setEnabled(false);
          m_actions.setPlaylistMembership(
              name, ids, add,
              [guardedAction, add, name, initiallyChecked, initialText](bool success) {
                if (!guardedAction) {
                  return;
                }
                guardedAction->setEnabled(true);
                guardedAction->setChecked(success ? add : initiallyChecked);
                guardedAction->setText(success ? name : initialText);
              });
        }
      });
    }
    if (playlists.isEmpty()) {
      QAction *empty = playlistMenu->addAction(QStringLiteral("No playlists yet"));
      empty->setEnabled(false);
    }
  }

  if (hasItem && !isItemDeleted && (item.isTV() || item.isMovie()) && m_actions.streamTorrent) {
    QAction *streamAction = menu->addAction(CommonUi::Icons::play(),
                                            QStringLiteral("Stream from torrent…"));
    connect(streamAction, &QAction::triggered, menu,
            [this, imdbId]() { m_actions.streamTorrent(imdbId); });
  }

  if (hasItem && !isItemDeleted && (item.isTV() || item.isMovie()) && m_actions.setMovie) {
    QAction *movieAction = menu->addAction(QStringLiteral("Is movie"));
    if (item.isMovie()) {
      movieAction->setIcon(CommonUi::checkmarkIcon());
    }
    connect(movieAction, &QAction::triggered, menu,
            [this, imdbId, movie = item.isMovie()]() { m_actions.setMovie(imdbId, !movie); });
  }

  if (hasItem && !isItemDeleted && item.isTV() && m_actions.setSeriesGraphDisabled) {
    const bool disabled =
        m_actions.isSeriesGraphDisabled && m_actions.isSeriesGraphDisabled(item.id);
    QAction *graphAction = menu->addAction(disabled ? QStringLiteral("Enable SeriesGraph")
                                                    : QStringLiteral("Disable SeriesGraph"));
    graphAction->setToolTip(QStringLiteral("Skip fetching SeriesGraph episode ratings for this title"));
    connect(graphAction, &QAction::triggered, menu,
            [this, imdbId, disabled]() { m_actions.setSeriesGraphDisabled(imdbId, !disabled); });
  }

  // A title kept only on a peer has no folder here; its recorded path is the
  // only tree there is. The model's copy also carries the current session's play.
  const QString recordedPath = hasItem && m_model ? m_model->lastWatchedPath(imdbId) : QString();
  if ((!localPath.isEmpty() || !recordedPath.isEmpty()) && m_actions.showLocalMedia) {
    QAction *openLocalAction =
        menu->addAction(CommonUi::Icons::themeIcon({QStringLiteral("folder")}, QStyle::SP_DirIcon),
                        QFileInfo(localPath).isFile() ? "Open file" : "Show media tree");
    connect(openLocalAction, &QAction::triggered, menu,
            [this, imdbId]() { m_actions.showLocalMedia(imdbId); });
  }

  if (hasItem && !isItemDeleted && item.tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive)) {
    if (m_actions.toggleIgnoreAnilistIssues) {
      const bool isIgnored = m_actions.isAnilistIssuesIgnored && m_actions.isAnilistIssuesIgnored(item.id);
      QAction *ignoreAnilistAction = menu->addAction(
          isIgnored ? QStringLiteral("Unignore AniList issues") : QStringLiteral("Ignore AniList issues"));
      connect(ignoreAnilistAction, &QAction::triggered, menu,
              [this, imdbId, isIgnored]() { m_actions.toggleIgnoreAnilistIssues(imdbId, !isIgnored); });
    }
  }

  if (hasItem && !isItemDeleted && !item.isWatched() && m_actions.setBacklog) {
    QAction *backlogAction =
        menu->addAction(item.isBacklog ? "Remove from Backlog" : "Move to Backlog");
    connect(backlogAction, &QAction::triggered, menu,
            [this, imdbId]() { m_actions.setBacklog(imdbId); });
  }

  if (hasItem && !isItemDeleted && m_actions.setIgnored) {
    QAction *ignoreAction = menu->addAction(item.isIgnored ? "Unignore" : "Ignore");
    connect(ignoreAction, &QAction::triggered, menu,
            [this, imdbId]() { m_actions.setIgnored(imdbId); });
    if (item.isIgnored && m_actions.fullyIgnore) {
      QAction *fullyIgnoreAction = menu->addAction("Fully ignore");
      connect(fullyIgnoreAction, &QAction::triggered, menu,
              [this, imdbId]() { m_actions.fullyIgnore(imdbId); });
    }
  }

  if (hasItem && !isItemDeleted && m_actions.reorderToFirst) {
    if (!allowReorder) {
      // Shown but disabled: the latest-watched panel's order comes from playback
      // history and cannot be reordered.
      QAction *reorderToFirstAction = menu->addAction("Reorder to first in category");
      reorderToFirstAction->setEnabled(false);
      reorderToFirstAction->setToolTip("The latest watched panel has a fixed order");
    } else if (m_model && m_model->isCustomOrderEditable()) {
      QAction *reorderToFirstAction = menu->addAction("Reorder to first in category");
      connect(reorderToFirstAction, &QAction::triggered, menu,
              [this, imdbId]() { m_actions.reorderToFirst(imdbId); });
    }
  }

  menu->addSeparator();
  const bool canToggleTrash = isItemDeleted ? bool(m_actions.restore) : bool(m_actions.trash);
  QAction *actionToggleTrash =
      isItemDeleted ? menu->addAction(CommonUi::Icons::themeIcon({QStringLiteral("edit-undo")}), "Restore from Trash")
                    : menu->addAction(CommonUi::Icons::trash(), "Remove to Trash");
  actionToggleTrash->setEnabled(canToggleTrash);
  connect(actionToggleTrash, &QAction::triggered, menu, [this, imdbId, isItemDeleted]() {
    if (isItemDeleted) {
      if (m_actions.restore) {
        m_actions.restore(imdbId);
      }
    } else if (m_actions.trash) {
      m_actions.trash(imdbId);
    }
  });

  return menu;
}
