#include "watchlist/view/itemdetailswidget.h"
#include "watchlist/view/itemdetailswidgetinternal.h"
#include "watchlist/controller/itemdetailspresenter.h"
#include "api/watchlistclient.h"

#include <common-qt/dialog_helpers.h>
#include <common-qt/ui.h>

#include <common-qt/widgets.h>

#include <QHBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QVBoxLayout>

using namespace ItemDetails;

namespace {

/// The playlist a row stands for. The label alone is not an identity: two
/// names can differ only in case.
constexpr int kPlaylistNameRole = Qt::UserRole + 1;

} // namespace

void ItemDetailsWidget::setupPlaylistsPanel(QHBoxLayout *posterRow) {
  m_playlistsPanel = new QWidget(posterRow->parentWidget());
  m_playlistsPanel->setObjectName(QStringLiteral("watchlistPlaylistsPanel"));
  m_playlistsPanel->setFixedWidth(kPlaylistsPanelWidth);
  auto *panelLayout = new QVBoxLayout(m_playlistsPanel);
  panelLayout->setContentsMargins(0, 0, 0, 0);
  panelLayout->setSpacing(4);

  m_playlistsLabel = new QLabel(QStringLiteral("Playlists:"), m_playlistsPanel);
  CommonUi::setStyleVariant(m_playlistsLabel, CommonUi::StyleVariant::Section);
  panelLayout->addWidget(m_playlistsLabel);

  m_playlistsList = new QListWidget(m_playlistsPanel);
  m_playlistsList->setObjectName(QStringLiteral("watchlistPlaylists"));
  // QListWidget's default vertical size hint is much taller than this row's
  // action column. Let the buttons set the row height and let the list use the
  // space that height provides.
  m_playlistsList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
  m_playlistsList->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_playlistsList->setSelectionMode(QAbstractItemView::NoSelection);
  m_playlistsList->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_playlistsList, &QListWidget::customContextMenuRequested, this,
          &ItemDetailsWidget::showPlaylistContextMenu);
  connect(m_playlistsList, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
    if (m_updatingPlaylists || !m_presenter->hasClient() || !item || m_activeImdbId.isEmpty()) {
      return;
    }
    const QString name = item->data(kPlaylistNameRole).toString();
    if (name.isEmpty()) {
      return;
    }
    const bool present = item->checkState() == Qt::Checked;
    m_presenter->setPlaylistMembership(
        name, {m_activeImdbId}, present,
        [this](bool success, const QString &error) {
          if (success) {
            return;
          }
          // The tick would otherwise claim an assignment the daemon refused.
          refreshPlaylistPanel();
          CommonUi::showWarning(this, QStringLiteral("Playlists"), error);
        });
  });
  panelLayout->addWidget(m_playlistsList, 1);

  // The playlist checklist follows the action column at the far right.
  posterRow->addWidget(m_playlistsPanel, 0);

  if (m_presenter->hasClient()) {
    connect(m_presenter, &ItemDetailsPresenter::playlistsUpdated, this,
            &ItemDetailsWidget::refreshPlaylistPanel);
    m_presenter->fetchPlaylists();
  }
  refreshPlaylistPanel();
}

void ItemDetailsWidget::refreshPlaylistPanel() {
  if (!m_playlistsList) {
    return;
  }
  const QSignalBlocker blocker(m_playlistsList);
  m_updatingPlaylists = true;
  m_playlistsList->clear();

  const QString itemId = m_activeImdbId;
  const QList<PlaylistEntry> playlists = m_presenter->cachedPlaylists();
  for (const PlaylistEntry &playlist : playlists) {
    auto *item = new QListWidgetItem(playlist.name, m_playlistsList);
    item->setData(kPlaylistNameRole, playlist.name);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
    item->setCheckState(!itemId.isEmpty() && playlist.contains(itemId) ? Qt::Checked
                                                                     : Qt::Unchecked);
  }
  // Nothing to assign without a selection; the list stays readable.
  m_playlistsList->setEnabled(!itemId.isEmpty());
  m_updatingPlaylists = false;
}

void ItemDetailsWidget::showPlaylistContextMenu(const QPoint &pos) {
  if (!m_playlistsList || !m_presenter->hasClient()) {
    return;
  }
  QMenu menu(this);
  QListWidgetItem *hit = m_playlistsList->itemAt(pos);
  if (hit) {
    const QString name = hit->data(kPlaylistNameRole).toString();
    QAction *deleteAction = menu.addAction(QStringLiteral("Delete playlist"));
    connect(deleteAction, &QAction::triggered, this,
            [this, name]() { deletePlaylistInteractively(name); });
  } else {
    QAction *addAction = menu.addAction(QStringLiteral("Add new playlist"));
    connect(addAction, &QAction::triggered, this, &ItemDetailsWidget::addPlaylistInteractively);
  }
  menu.exec(m_playlistsList->viewport()->mapToGlobal(pos));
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
