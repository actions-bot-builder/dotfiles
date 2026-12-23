#include "mainwindow.h"
using CommonUi::PlaybackState;
using CommonUi::StartMode;


#include "mainwindow_helpers.h"
#include "spotify_link_launcher.h"

#include "../audio/audio_edit_manager.h"
#include "../metadata/tag_reader.h"
#include "artist_alias_dialog.h"
#include "cover_search_dialog.h"
#include "tageditor_dialog.h"

#include <common-qt/prelude.h>
#include <common-qt/widgets.h>
#include <common-qt/ui.h>

#include <QDateEdit>
#include <QDoubleSpinBox>
#include <QSet>

void MainWindow::showArtistContextMenu(const TrackTable::ArtistCircleTarget &target,
                                       const QString &trackTitle, const QPoint &globalPos) {
  CommonUi::ContextMenu::ContextMenuBuilder artistMenu(this);
  artistMenu.addAction(
      QStringLiteral("Change %1 spotify artist URL").arg(target.authorName),
      [this, author = target.authorName, trackTitle]() {
        linkSpotifyArtist(author, trackTitle);
      });
  artistMenu.addAction(
      QStringLiteral("Reindex %1 from Spotify").arg(target.authorName),
      [this, author = target.authorName, trackTitle]() {
        reindexSpotifyArtist(author, {trackTitle});
      });
  if (!target.spotifyUrl.isEmpty()) {
    artistMenu.addAction(
        QStringLiteral("Open %1 on Spotify").arg(target.authorName),
        [url = target.spotifyUrl]() { SpotifyLinkLauncher::openArtistUrl(url); });
    if (target.isFollowing.has_value() && !*target.isFollowing) {
      artistMenu.addAction(
          QStringLiteral("Follow %1 on Spotify").arg(target.authorName),
          [this, author = target.authorName, url = target.spotifyUrl]() {
            followSpotifyArtist(author, url);
          });
    }
  }
  artistMenu.addAction(QStringLiteral("Alias for..."),
                       [this, author = target.authorName]() { onAliasArtistSelected(author); });
  if (!target.spotifyUrl.isEmpty()) {
    artistMenu.addSeparator();
    artistMenu.addAction(
        QStringLiteral("Remove %1 Spotify link").arg(target.authorName),
        [this, author = target.authorName]() { removeSpotifyArtistLink(author); });
  }
  artistMenu.exec(globalPos);
}

void MainWindow::onTrackContextMenu(const QPoint &pos) {
  const QModelIndex clicked = m_trackTable->indexAt(pos);
  if (!clicked.isValid()) {
    return;
  }

  const QPoint globalPos = m_trackTable->viewport()->mapToGlobal(pos);
  const QString trackTitle =
      clicked.siblingAtColumn(TrackModel::ColTitle).data(Qt::DisplayRole).toString();
  if (clicked.column() == TrackModel::ColArtistCircles) {
    if (const std::optional<TrackTable::ArtistCircleTarget> target =
            m_trackTable->artistTargetAt(pos)) {
      if (target->isAddButton) {
        showAddArtistPopover(target->missingAuthors, trackTitle, globalPos);
        return;
      }
      showArtistContextMenu(*target, trackTitle, globalPos);
      return;
    }
  }
  if (clicked.column() == TrackModel::ColArtist) {
    const QStringList artists =
        spotifyArtistNames(clicked.data(Qt::DisplayRole).toString());
    if (artists.size() == 1) {
      const QString &author = artists.first();
      const TrackTable::ArtistLinkInfo info = artistLinkInfoFor(author);
      TrackTable::ArtistCircleTarget target;
      target.authorName = author;
      target.spotifyUrl = info.url;
      target.avatarKey = spotifyArtistKey(author);
      target.isFollowing = info.isFollowing;
      showArtistContextMenu(target, trackTitle, globalPos);
      return;
    }
  }

  showTrackContextMenuForItems(selectedTracks(clicked), globalPos, true);
}

TrackItem MainWindow::nowPlayingTrack() const {
  const QString curFile = m_audio->currentFilePath();
  if (curFile.isEmpty()) {
    return {};
  }

  for (const auto &t : m_cachedLibraryTracks) {
    if (t.filePath == curFile || t.canonicalPath == curFile) {
      return t;
    }
  }
  for (const auto &t : m_libraryModel->tracks()) {
    if (t.filePath == curFile || t.canonicalPath == curFile) {
      return t;
    }
  }

  TrackItem item;
  TagReader::readMetadata(curFile, item);
  return item;
}

void MainWindow::onNowPlayingContextMenu(const QPoint &pos) {
  const TrackItem item = nowPlayingTrack();
  if (item.filePath.isEmpty()) {
    return;
  }

  showTrackContextMenuForItems({item}, mapToGlobal(pos), true);
}

void MainWindow::onWaveformContextMenu(const QPoint &globalPos) {
  const TrackItem item = nowPlayingTrack();
  if (item.filePath.isEmpty()) {
    return;
  }

  showTrackContextMenuForItems({item}, globalPos, true);
}

void MainWindow::onAddCoverArtClicked() {
  const TrackItem item = nowPlayingTrack();
  if (item.filePath.isEmpty()) {
    return;
  }
  onFindAlbumArtOnline({item});
}

void MainWindow::onFindAlbumArtOnline(const QList<TrackItem> &items) {
  if (items.isEmpty()) {
    return;
  }
  const TrackItem &first = items.first();

  bool canRemoveAlbumArt = false;
  for (const TrackItem &item : items) {
    if (!TagReader::extractAlbumArtData(item.filePath).isEmpty()) {
      canRemoveAlbumArt = true;
      break;
    }
  }

  CoverSearchDialog dlg(first.artist, first.album.isEmpty() ? first.title : first.album,
                        canRemoveAlbumArt, this);
  if (dlg.exec() != QDialog::Accepted) {
    return;
  }

  const QByteArray newCoverData = dlg.selectedCoverData();
  if (newCoverData.isEmpty() && !dlg.removingAlbumArt()) {
    return;
  }
  QList<AlbumArtChange> changes;

  for (const auto &item : items) {
    const QString suffix = QFileInfo(item.filePath).suffix().toLower();
    if (suffix != QLatin1String("mp3") && suffix != QLatin1String("flac") &&
        suffix != QLatin1String("m4a") && suffix != QLatin1String("mp4") &&
        suffix != QLatin1String("aac")) {
      continue;
    }

    bool readOk = false;
    const CommonUi::AudioMetadata before = TagReader::readAudioMetadata(item.filePath, &readOk);
    if (!readOk) {
      continue;
    }
    CommonUi::AudioMetadata after = before;
    if (dlg.removingAlbumArt()) {
      after.removeFrontCover();
    } else {
      after.replaceFrontCover(CommonUi::EmbeddedPicture::frontCover(newCoverData));
    }
    if (before.pictures == after.pictures) {
      continue;
    }

    AlbumArtChange change;
    change.filePath = item.filePath;
    change.oldPictures = before.pictures;
    change.newPictures = after.pictures;
    changes.append(change);
  }

  if (!changes.isEmpty()) {
    m_playlistMgr->undoStack()->push(
        TagReader::albumArtCommand(
            changes, dlg.removingAlbumArt() ? QStringLiteral("Remove album art")
                                            : QStringLiteral("Set album art"),
            [this](const QString &path) { onAlbumArtChanged(path); }));
  }
}

void MainWindow::onAlbumArtChanged(const QString &filePath) {
  if (m_trackTable) {
    m_trackTable->invalidateCoverThumb(filePath);
  }
  const QString current = m_audio->currentFilePath();
  if (!current.isEmpty()) {
    const QString canonCurrent = QFileInfo(current).canonicalFilePath();
    const QString canonFile = QFileInfo(filePath).canonicalFilePath();
    if (filePath == current || (!canonCurrent.isEmpty() && canonCurrent == canonFile)) {
      updateCoverArt(current);
    }
  }
}

QStringList MainWindow::libraryArtistNames() const {
  QStringList names;
  QSet<QString> seen;
  const auto appendField = [&names, &seen](const QString &field) {
    for (const QString &artist : spotifyArtistNames(field)) {
      const QString key = spotifyArtistKey(artist);
      if (key.isEmpty() || seen.contains(key)) {
        continue;
      }
      seen.insert(key);
      names.append(artist.trimmed());
    }
  };
  // m_cachedLibraryTracks is the full scan: hidden folders are included and
  // ignored folders were already filtered out by scanAudioFolders().
  const QList<TrackItem> &allTracks =
      m_cachedLibraryTracks.isEmpty() ? m_libraryModel->tracks() : m_cachedLibraryTracks;
  for (const TrackItem &track : allTracks) {
    appendField(track.artist);
  }
  for (const TrackItem &track : m_libraryModel->tracks()) {
    appendField(track.artist);
  }
  names.sort(Qt::CaseInsensitive);
  return names;
}

void MainWindow::setArtistAlias(const QString &aliasArtist, const QString &targetArtist) {
  const QString sourceKey = spotifyArtistKey(aliasArtist);
  if (sourceKey.isEmpty()) {
    return;
  }

  const QString target = targetArtist.trimmed();
  bool changed = false;
  if (target.isEmpty()) {
    changed = m_config.artistAliases.remove(sourceKey) > 0;
  } else if (spotifyArtistKey(target) != sourceKey &&
             (!m_config.artistAliases.contains(sourceKey) ||
              m_config.artistAliases.value(sourceKey) != target)) {
    m_config.artistAliases.insert(sourceKey, target);
    changed = true;
  }
  if (!changed) {
    return;
  }

  m_config.save();
  if (m_proxyModel) {
    m_proxyModel->setArtistAliases(m_config.artistAliases);
  }
  if (m_plasmoidTracksTimer) {
    m_plasmoidTracksTimer->start();
  }
  exportPlasmoidStatus();
}

void MainWindow::onAliasArtistSelected(const QString &artistName) {
  const QString sourceKey = spotifyArtistKey(artistName);
  if (sourceKey.isEmpty()) {
    return;
  }
  const QString currentAlias = m_config.artistAliases.value(sourceKey);
  ArtistAliasDialog dlg(artistName, libraryArtistNames(), currentAlias, this);
  if (dlg.exec() != QDialog::Accepted) {
    return;
  }
  setArtistAlias(artistName,
                 dlg.removeAliasRequested() ? QString() : dlg.selectedAliasArtist());
}

void MainWindow::onEditTagsSelected(const TrackItem &item) {
  TagEditorDialog dlg(item, libraryArtistNames(), this);
  if (dlg.exec() == QDialog::Accepted) {
    const TrackItem updated = dlg.updatedTrackItem();
    for (int r = 0; r < m_libraryModel->rowCount(); ++r) {
      if (m_libraryModel->trackAt(r)->filePath == item.filePath) {
        m_libraryModel->updateTrack(r, updated);
        break;
      }
    }
    for (TrackItem &t : m_cachedLibraryTracks) {
      if (t.filePath == item.filePath) {
        t = updated;
        break;
      }
    }
    refreshPlaylistLibraryIndex();
  }
}

void MainWindow::onAdjustVolumeSelected(const QList<TrackItem> &items) {
  if (items.isEmpty()) {
    return;
  }

  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("Adjust Volume (dB)"));
  auto *layout = new QVBoxLayout(&dlg);
  layout->setContentsMargins(16, 16, 16, 16);
  layout->setSpacing(12);

  auto *label = new QLabel(&dlg);
  if (items.size() == 1) {
    label->setText(QStringLiteral("Adjust volume for \"%1\":\n(Modifies the audio file directly)")
                       .arg(items.first().displayTitle()));
  } else {
    label->setText(
        QStringLiteral("Adjust volume for %1 selected songs:\n(Modifies the audio files directly)")
            .arg(items.size()));
  }
  label->setWordWrap(true);
  layout->addWidget(label);

  auto *spinBox = new QDoubleSpinBox(&dlg);
  spinBox->setRange(-30.0, 30.0);
  spinBox->setSingleStep(0.5);
  spinBox->setDecimals(1);
  spinBox->setValue(3.0);
  spinBox->setSuffix(QStringLiteral(" dB"));
  layout->addWidget(spinBox);

  auto *presetLayout = new QHBoxLayout();
  presetLayout->setSpacing(4);
  const double presets[] = {-6.0, -3.0, -1.0, 1.0, 2.0, 3.0, 6.0};
  for (double p : presets) {
    auto *btn = new CommonUi::SmallButton(
        QStringLiteral("%1%2 dB").arg(p > 0 ? QStringLiteral("+") : QString()).arg(p, 0, 'f', 0),
        &dlg);
    connect(btn, &QPushButton::clicked, spinBox, [spinBox, p]() { spinBox->setValue(p); });
    presetLayout->addWidget(btn);
  }
  layout->addLayout(presetLayout);

  auto *btnBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
  btnBox->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Apply"));
  CommonUi::setStyleVariant(btnBox->button(QDialogButtonBox::Ok), CommonUi::StyleVariant::Success);
  connect(btnBox, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(btnBox, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  layout->addWidget(btnBox);

  if (dlg.exec() != QDialog::Accepted) {
    return;
  }

  const double dbGain = spinBox->value();
  if (qFuzzyIsNull(dbGain)) {
    return;
  }

  const int total = static_cast<int>(items.size());
  if (total == 0) {
    return;
  }

  // The render runs on workers; the dialog is only closed once every file has
  // reported back, so the window stays responsive throughout.
  QApplication::setOverrideCursor(Qt::WaitCursor);
  const QString currentPlaying = m_audio->currentFilePath();

  struct BatchState {
    int remaining = 0;
    int succeeded = 0;
    bool currentPlayingTouched = false;
  };
  const auto state = std::make_shared<BatchState>();
  state->remaining = total;

  const auto connection = std::make_shared<QMetaObject::Connection>();
  *connection = connect(
      AudioEditManager::instance(), &AudioEditManager::gainApplied, this,
      [this, state, connection, currentPlaying, total](const QString &path, bool ok) {
        if (ok) {
          ++state->succeeded;
          if (!currentPlaying.isEmpty() &&
              (path == currentPlaying ||
               QFileInfo(path).canonicalFilePath() == currentPlaying)) {
            state->currentPlayingTouched = true;
          }
        }
        if (--state->remaining > 0) {
          return;
        }
        disconnect(*connection);
        QApplication::restoreOverrideCursor();
        if (state->currentPlayingTouched) {
          clearRenderedEffectsTemp();
          qint64 pos = m_audio->positionMs();
          m_audio->loadFileWithTemp(currentPlaying, currentPlaying,
                                    m_audio->state() == PlaybackState::Playing ? StartMode::Play
                                                                               : StartMode::Paused,
                                    m_audio->durationMs());
          m_audio->seek(pos);
          m_waveSeekBar->setAudioFile(QString());
          m_waveSeekBar->setAudioFile(currentPlaying);
          onTrackLoadedForEffects(currentPlaying);
        }
        if (state->succeeded < total) {
          CommonUi::showWarning(
              this, QStringLiteral("Volume Adjustment"),
              QStringLiteral("Adjusted volume for %1 of %2 files. Some files failed to process.")
                  .arg(state->succeeded)
                  .arg(total));
        }
      });

  for (const auto &item : items) {
    AudioEditManager::instance()->applyGainAsync(item.filePath, dbGain);
  }
}

void MainWindow::onSetModificationDateSelected(const QList<TrackItem> &items) {
  if (items.isEmpty()) {
    return;
  }

  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("Set Modification Date"));
  auto *layout = new QVBoxLayout(&dlg);
  layout->setContentsMargins(16, 16, 16, 16);
  layout->setSpacing(12);

  auto *label = new QLabel(&dlg);
  if (items.size() == 1) {
    label->setText(QStringLiteral("Set the file modification date of \"%1\":")
                       .arg(items.first().displayTitle()));
  } else {
    label->setText(
        QStringLiteral("Set the file modification date of %1 selected songs:").arg(items.size()));
  }
  label->setWordWrap(true);
  layout->addWidget(label);

  auto *dateEdit = new QDateEdit(&dlg);
  const QDate currentDate = QDateTime::fromMSecsSinceEpoch(items.first().lastModifiedTime).date();
  dateEdit->setDate(currentDate.isValid() ? currentDate : QDate::currentDate());
  dateEdit->setCalendarPopup(true);
  dateEdit->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
  layout->addWidget(dateEdit);

  auto *btnBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
  btnBox->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Apply"));
  CommonUi::setStyleVariant(btnBox->button(QDialogButtonBox::Ok), CommonUi::StyleVariant::Success);
  connect(btnBox, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(btnBox, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  layout->addWidget(btnBox);

  if (dlg.exec() != QDialog::Accepted) {
    return;
  }

  const QDate date = dateEdit->date();
  int changedCount = 0;
  for (const auto &item : items) {
    // One date for the whole selection, but each file keeps its own time of day
    // so a batch does not collapse onto a single second.
    if (!TagReader::setFileDate(item.filePath, date)) {
      continue;
    }
    ++changedCount;

    QFileInfo changedFile(item.filePath);
    changedFile.refresh();
    const qint64 stamp = changedFile.lastModified().toMSecsSinceEpoch();
    // Match by path and stop at the first row: changing the date can re-sort the
    // filtered view under the row that was just updated.
    for (int r = 0; r < m_libraryModel->rowCount(); ++r) {
      TrackItem *track = m_libraryModel->trackAt(r);
      if (!track) {
        continue;
      }
      if (track->filePath == item.filePath ||
          (!item.canonicalPath.isEmpty() && track->canonicalPath == item.canonicalPath)) {
        track->lastModifiedTime = stamp;
        m_libraryModel->updateTrack(r, *track);
        break;
      }
    }
    for (TrackItem &track : m_cachedLibraryTracks) {
      if (track.filePath == item.filePath ||
          (!item.canonicalPath.isEmpty() && track.canonicalPath == item.canonicalPath)) {
        track.lastModifiedTime = stamp;
      }
    }
    for (TrackItem &track : m_activePlayQueue) {
      if (track.filePath == item.filePath ||
          (!item.canonicalPath.isEmpty() && track.canonicalPath == item.canonicalPath)) {
        track.lastModifiedTime = stamp;
      }
    }
  }
  refreshPlaylistLibraryIndex();

  if (changedCount < items.size()) {
    CommonUi::showWarning(this, QStringLiteral("Set Modification Date"),
                         QStringLiteral("Updated %1 of %2 files. Some files could not be changed.")
                             .arg(changedCount)
                             .arg(items.size()));
  }
}
