#include "watchlist/view/itemdetailswidget.h"
#include "watchlist/view/itemdetailswidgetinternal.h"
#include "watchlist/controller/itemdetailspresenter.h"
#include "api/watchlistclient.h"

#include <common-qt/dialog_helpers.h>
#include <common-qt/tag_popup.h>
#include <common-qt/ui.h>

#include <common-qt/widgets.h>

#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QVBoxLayout>

using namespace ItemDetails;

void ItemDetailsWidget::setupPlaylistsPanel(QBoxLayout *container) {
  m_playlistsBtn = new CommonUi::SmallButton(QStringLiteral("Playlists"), this);
  m_playlistsBtn->setObjectName(QStringLiteral("watchlistPlaylists"));
  // Match TagChipEditor's first chip row height when tags wrap onto extra rows.
  m_playlistsBtn->setFixedHeight(CommonUi::smallControlHeight());
  m_playlistsBtn->setToolTip(
      QStringLiteral("Assign this title to playlists (right-click to add or delete playlists)"));
  CommonUi::setStyleVariant(m_playlistsBtn, CommonUi::StyleVariant::Muted);
  m_playlistsBtn->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_playlistsBtn, &QPushButton::clicked, this, &ItemDetailsWidget::openPlaylistsPopup);
  connect(m_playlistsBtn, &QPushButton::customContextMenuRequested, this,
          &ItemDetailsWidget::showPlaylistContextMenu);
  container->addWidget(m_playlistsBtn, 0, Qt::AlignRight | Qt::AlignTop);

  if (m_presenter->hasClient()) {
    connect(m_presenter, &ItemDetailsPresenter::playlistsUpdated, this,
            &ItemDetailsWidget::refreshPlaylistPanel);
    m_presenter->fetchPlaylists();
  }
  refreshPlaylistPanel();
}

void ItemDetailsWidget::refreshPlaylistPanel() {
  if (!m_playlistsBtn) {
    return;
  }
  const QString itemId = m_activeImdbId;
  int memberCount = 0;
  if (!itemId.isEmpty()) {
    for (const PlaylistEntry &playlist : m_presenter->cachedPlaylists()) {
      if (playlist.contains(itemId)) {
        ++memberCount;
      }
    }
  }
  m_playlistsBtn->setText(memberCount > 0 ? QStringLiteral("Playlists (%1)").arg(memberCount)
                                          : QStringLiteral("Playlists"));
  m_playlistsBtn->setEnabled(!itemId.isEmpty());
}

void ItemDetailsWidget::openPlaylistsPopup() {
  if (!m_playlistsBtn || !m_presenter->hasClient() || m_activeImdbId.isEmpty()) {
    return;
  }
  const QString itemId = m_activeImdbId;
  QStringList availablePlaylists;
  QStringList selectedPlaylists;
  for (const PlaylistEntry &playlist : m_presenter->cachedPlaylists()) {
    if (playlist.name.trimmed().isEmpty()) {
      continue;
    }
    availablePlaylists.append(playlist.name);
    if (playlist.contains(itemId)) {
      selectedPlaylists.append(playlist.name);
    }
  }
  auto *popup = new CommonUi::SelectionPopupBox(
      availablePlaylists, selectedPlaylists, this, false,
      QStringLiteral("Playlists"), QStringLiteral("Filter playlists..."));
  connect(popup, &CommonUi::SelectionPopupBox::selectionChanged, this,
          [this, itemId](const QStringList &selected) {
            if (!m_presenter->hasClient() || itemId.isEmpty() || itemId != m_activeImdbId) {
              return;
            }
            for (const PlaylistEntry &playlist : m_presenter->cachedPlaylists()) {
              const QString name = playlist.name;
              if (name.trimmed().isEmpty()) {
                continue;
              }
              const bool wasPresent = playlist.contains(itemId);
              const bool isPresent = selected.contains(name);
              if (wasPresent == isPresent) {
                continue;
              }
              m_presenter->setPlaylistMembership(
                  name, {itemId}, isPresent,
                  [this](bool success, const QString &error) {
                    if (success) {
                      return;
                    }
                    refreshPlaylistPanel();
                    CommonUi::showWarning(this, QStringLiteral("Playlists"), error);
                  });
            }
          });
  const QPoint globalPos =
      m_playlistsBtn->mapToGlobal(QPoint(0, m_playlistsBtn->height() + 2));
  popup->move(globalPos);
  popup->show();
  popup->focusSearch();
}

void ItemDetailsWidget::showPlaylistContextMenu(const QPoint &pos) {
  if (!m_playlistsBtn || !m_presenter->hasClient()) {
    return;
  }
  QMenu menu(this);
  QAction *addAction = menu.addAction(QStringLiteral("Add new playlist"));
  connect(addAction, &QAction::triggered, this, &ItemDetailsWidget::addPlaylistInteractively);

  const QList<PlaylistEntry> playlists = m_presenter->cachedPlaylists();
  if (!playlists.isEmpty()) {
    QMenu *deleteMenu = menu.addMenu(QStringLiteral("Delete playlist"));
    for (const PlaylistEntry &playlist : playlists) {
      const QString name = playlist.name;
      if (name.trimmed().isEmpty()) {
        continue;
      }
      QAction *deleteAction = deleteMenu->addAction(name);
      connect(deleteAction, &QAction::triggered, this,
              [this, name]() { deletePlaylistInteractively(name); });
    }
  }
  menu.exec(m_playlistsBtn->mapToGlobal(pos));
}

void ItemDetailsWidget::addPlaylistInteractively() {
  if (!m_presenter->hasClient()) {
    return;
  }
  bool accepted = false;
  const QString name =
      QInputDialog::getText(this, QStringLiteral("Add new playlist"),
                            QStringLiteral("Playlist name:"), QLineEdit::Normal, QString(),
                            &accepted)
          .trimmed();
  if (!accepted || name.isEmpty()) {
    return;
  }
  m_presenter->createPlaylist(name, [this, name](bool success, const QString &error) {
    if (success) {
      return;
    }
    CommonUi::showWarning(this, QStringLiteral("Playlists"),
                          error.isEmpty()
                              ? QStringLiteral("Could not create '%1'").arg(name)
                              : error);
  });
}

void ItemDetailsWidget::deletePlaylistInteractively(const QString &name) {
  if (!m_presenter->hasClient() || name.isEmpty()) {
    return;
  }
  if (!CommonUi::askConfirmation(
          this, QStringLiteral("Delete playlist"),
          QStringLiteral("Delete the playlist '%1'? The titles stay in the watchlist.").arg(name),
          QStringLiteral("Delete"), true)) {
    return;
  }
  m_presenter->deletePlaylist(name, [this, name](bool success, const QString &error) {
    if (success) {
      return;
    }
    CommonUi::showWarning(this, QStringLiteral("Playlists"),
                          error.isEmpty()
                              ? QStringLiteral("Could not delete '%1'").arg(name)
                              : error);
  });
}
