#include "mainwindow.h"

#include <common-qt/core.h>
#include <common-qt/ui.h>

#include "config.h"
#include "mainwindow_helpers.h"
#include "track_icons.h"

void MainWindow::showTrackContextMenuForItems(const QList<TrackItem> &items,
                                              const QPoint &globalPos, bool includeFocusPlaying) {
  if (items.isEmpty()) {
    return;
  }

  QList<TrackItem> trashedItems;
  for (const TrackItem &item : items) {
    if (item.isTrashed) {
      trashedItems.append(item);
    }
  }
  if (!trashedItems.isEmpty()) {
    CommonUi::ContextMenu::ContextMenuBuilder menu(this);
    menu.addAction(QStringLiteral("Restore"), [this, trashedItems]() {
      restoreTracks(trashedItems);
    });
    menu.exec(globalPos);
    return;
  }

  const TrackItem &first = items.first();

  CommonUi::ContextMenu::ContextMenuBuilder menu(this);
  menu.addAction(CommonUi::Icons::play(), QStringLiteral("Play"), [this, first]() {
    const int row = currentViewRowForFile(first.filePath);
    if (row >= 0) {
      onPlayTrack(m_proxyModel->index(row, 0));
    } else {
      playTrackItem(first);
    }
  });
  if (includeFocusPlaying) {
    menu.addAction(
        QStringLiteral("Focus song in list"), [this]() { focusCurrentTrackInList(); },
        QKeySequence(), !m_audio->currentFilePath().isEmpty());
  }
  menu.addSeparator();

  // Tags belong to one file at a time, so the editor only appears for a single row.
  if (items.size() == 1) {
    menu.addAction(QStringLiteral("Edit Tags..."),
                   [this, items]() { onEditTagsSelected(items.first()); });
  }
  menu.addAction(QStringLiteral("Edit album art..."),
                 [this, items]() { onFindAlbumArtOnline(items); });
  menu.addAction(QStringLiteral("Adjust Volume (dB)..."),
                 [this, items]() { onAdjustVolumeSelected(items); });
  menu.addAction(QStringLiteral("Set Modification Date..."),
                 [this, items]() { onSetModificationDateSelected(items); });

  QStringList authors;
  QSet<QString> seenAuthors;
  for (const TrackItem &item : items) {
    for (const QString &author : spotifyArtistNames(item.artist)) {
      const QString key = spotifyArtistKey(author);
      if (!seenAuthors.contains(key)) {
        seenAuthors.insert(key);
        authors.append(author);
      }
    }
  }
  if (!authors.isEmpty()) {
    QMenu *spotifyMenu = menu.addMenu(QStringLiteral("Spotify"));
    spotifyMenu->menuAction()->setIcon(TrackIcons::spotifyIcon());
    for (const QString &author : authors) {
      const QString key = spotifyArtistKey(author);
      const QString url = m_artistLinks.urls.value(key);
      if (url.isEmpty()) {
        const QString songTitle = items.isEmpty() ? QString() : items.first().title;
        spotifyMenu->addAction(
            QStringLiteral("Link %1 to Spotify...").arg(author),
            [this, author, songTitle]() { linkSpotifyArtist(author, songTitle); });
        continue;
      }

      const QString imageUrl = m_artistLinks.images.value(key);
      const QString imageKey = spotifyArtistImageCacheKey(imageUrl);
      const QPixmap avatar = m_spotifyArtistImageCache->cached(imageKey);
      QAction *artistAction = spotifyMenu->addAction(
          avatar.isNull() ? QIcon() : artistIcon(avatar.toImage()), author,
          [this, url]() { openSpotifyArtist(url); });
      if (!imageUrl.isEmpty() && avatar.isNull()) {
        m_spotifyArtistImageActions[imageKey].append(QPointer<QAction>(artistAction));
        m_spotifyArtistImageCache->request(QUrl(imageUrl), imageKey);
      }
    }
    spotifyMenu->addSeparator();
    spotifyMenu->addAction(QStringLiteral("Reindex Spotify artists for selection"),
                           [this, items]() {
                             QSet<QString> seen;
                             for (const TrackItem &item : items) {
                               for (const QString &author : spotifyArtistNames(item.artist)) {
                                 const QString key = spotifyArtistKey(author);
                                 if (!seen.contains(key)) {
                                   seen.insert(key);
                                   reindexSpotifyArtist(author, {item.title});
                                 }
                               }
                             }
                           });
    QMenu *aliasMenu = menu.addMenu(QStringLiteral("Alias for..."));
    for (const QString &author : authors) {
      aliasMenu->addAction(author,
                           [this, author]() { onAliasArtistSelected(author); });
    }
  }

  // The checkbox describes the whole selection: checked means the playlist holds at
  // least one, and the count says when that is not all of them. A click adds every
  // missing track or, on a checked entry, removes the whole selection.
  // Use PersistentMenu so the menu stays open when toggling checkable actions,
  // allowing multiple playlist selections without reopening.
  CommonUi::PersistentMenu *plMenu = menu.addPersistentMenu(QStringLiteral("Playlists"));
  plMenu->menuAction()->setIcon(TrackIcons::playlistIcon());
  for (const auto &pl : m_playlistMgr->playlists()) {
    const int present = m_playlistMgr->countTracksInPlaylist(pl.name, items);
    auto *act = plMenu->addCheckableAction(pl.name, present > 0);
    if (present > 0 && present < items.size()) {
      act->setText(QStringLiteral("%1  (%2 of %3)").arg(pl.name).arg(present).arg(items.size()));
    }

    connect(act, &QAction::triggered, this, [this, plName = pl.name, items, act](bool add) {
      m_playlistMgr->setPlaylistMembership(plName, items, add);
      // The menu stays open now, so keep this entry truthful after the click:
      // a failed store must not leave the checkbox ahead of the playlist.
      const int present = m_playlistMgr->countTracksInPlaylist(plName, items);
      act->setChecked(present > 0);
      act->setText(present > 0 && present < items.size()
                       ? QStringLiteral("%1  (%2 of %3)").arg(plName).arg(present).arg(items.size())
                       : plName);
    });
  }

  menu.addSeparator();
  CommonUi::ContextMenu::populateStandardFileActions(menu.menu(), first.filePath);

  menu.exec(globalPos);
}
