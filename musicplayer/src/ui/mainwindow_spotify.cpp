#include "mainwindow.h"

#include "mainwindow_helpers.h"
#include "spotify_link_launcher.h"

#include "../metadata/tag_reader.h"
#include "spotify_cover_search.h"

#include <common-qt/core.h>
#include <common-qt/file_lock.h>
#include <common-qt/image_utils.h>
#include <common-qt/prelude.h>
#include <common-qt/ui.h>

#include <QListWidget>
#include <QSaveFile>

void MainWindow::linkSpotifyArtist(const QString &artistName, const QString &songTitle) {
  const std::optional<SpotifyArtistLink> selected =
      selectSpotifyArtist(artistName, songTitle, this);
  if (!selected) {
    return;
  }
  applySpotifyArtistLink(artistName, selected->url, selected->imageUrl);
}

void MainWindow::openSpotifyArtist(const QString &url) {
  SpotifyLinkLauncher::openArtistUrl(url);
}

void MainWindow::applySpotifyArtistLink(const QString &artistName, const QString &url,
                                        const QString &imageUrl) {
  const QString key = spotifyArtistKey(artistName);
  if (key.isEmpty() || url.isEmpty()) {
    return;
  }
  m_artistLinks.urls.insert(key, url);
  if (imageUrl.isEmpty()) {
    m_artistLinks.images.remove(key);
  } else {
    m_artistLinks.images.insert(key, imageUrl);
    // Fetching here, on the user's own action, keeps the download off the paint
    // path: nothing on screen ever starts a network read.
    m_spotifyArtistImageCache->request(QUrl(imageUrl), spotifyArtistImageCacheKey(imageUrl));
  }
  m_attemptedAutoIndexKeys.remove(key);
  m_artistLinks.save();
  emit plasmoidArtistLinksChanged();
  if (m_trackTable) {
    m_trackTable->invalidateArtistAvatar(key);
  }
}

void MainWindow::removeSpotifyArtistLink(const QString &artistName) {
  const QString key = spotifyArtistKey(artistName);
  if (key.isEmpty()) {
    return;
  }
  m_artistLinks.urls.remove(key);
  m_artistLinks.images.remove(key);
  m_artistLinks.save();
  emit plasmoidArtistLinksChanged();
  if (m_trackTable) {
    m_trackTable->invalidateArtistAvatar(key);
  }
}

QString MainWindow::spotifyArtistImagePath(const QString &artistName) const {
  const QString key = spotifyArtistKey(artistName);
  const QString imageUrl = m_artistLinks.images.value(key);
  if (imageUrl.isEmpty()) {
    return {};
  }
  return spotifyArtistImagesDir() + QStringLiteral("/") +
         spotifyArtistImageCacheKey(imageUrl) + QStringLiteral(".jpg");
}

QString MainWindow::spotifyArtistThumbnailPath(const QString &artistName) const {
  const QString key = spotifyArtistKey(artistName);
  const QString imageUrl = m_artistLinks.images.value(key);
  if (imageUrl.isEmpty()) {
    return {};
  }
  return spotifyArtistThumbnailsDir() + QStringLiteral("/") +
         spotifyArtistImageCacheKey(imageUrl) + QStringLiteral(".jpg");
}

void MainWindow::updateTimeLabelWidth(qint64 durationMs) {
  if (!m_timeLabel) {
    return;
  }
  // The label shows "position / duration"; in a monospace font the widest text
  // this track can ever produce is its duration written twice, so the width is
  // exact for the song and never changes while it plays.
  const QString widest = QStringLiteral("%1 / %1").arg(TrackItem::formatDuration(durationMs));
  const int width =
      QFontMetrics(m_timeLabel->font()).horizontalAdvance(widest) + CommonUi::scalePx(8);
  if (m_timeLabel->width() == width) {
    return;
  }
  // The title takes whatever the row has left; its resize handler re-elides.
  m_timeLabel->setFixedWidth(width);
}

void MainWindow::showAddArtistPopover(const QStringList &missingAuthors,
                                     const QString &songTitle, const QPoint &globalPos) {
  if (missingAuthors.isEmpty()) {
    return;
  }
  auto *popover = new CommonUi::PopoverCard(this);
  popover->setObjectName(QStringLiteral("artistLinkPopover"));
  popover->setAttribute(Qt::WA_DeleteOnClose);
  popover->setFixedWidth(260);

  auto *layout = new QVBoxLayout(popover);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(4);

  auto *header = new QLabel(QStringLiteral("Link Spotify artist:"), popover);
  CommonUi::setTextStyle(header, CommonUi::TextStyles::Section);
  layout->addWidget(header);

  auto *list = new QListWidget(popover);
  list->setObjectName(QStringLiteral("artistLinkPopoverList"));
  list->setFrameShape(QFrame::NoFrame);
  list->setUniformItemSizes(true);
  list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list->setFocusPolicy(Qt::NoFocus);
  CommonUi::makeFlat(list);
  CommonUi::setTextStyle(list, {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xs});
  for (const QString &author : missingAuthors) {
    auto *item = new QListWidgetItem(author, list);
    item->setData(Qt::UserRole, author);
  }
  const int rowH = list->sizeHintForRow(0) > 0 ? list->sizeHintForRow(0) : 24;
  const int visible = qBound(1, static_cast<int>(missingAuthors.size()), 8);
  list->setFixedHeight(visible * rowH + 4);
  layout->addWidget(list);
  popover->setFixedHeight(header->sizeHint().height() + list->height() + 20);

  connect(list, &QListWidget::itemClicked, popover,
          [this, popover, songTitle](QListWidgetItem *item) {
            const QString author = item->data(Qt::UserRole).toString();
            popover->close();
            if (!author.isEmpty()) {
              linkSpotifyArtist(author, songTitle);
            }
          });
  popover->showAt(globalPos);
}

void MainWindow::reindexSpotifyArtist(const QString &artistName,
                                      const QStringList &preferredTitles) {
  const QString key = spotifyArtistKey(artistName);
  if (key.isEmpty()) {
    return;
  }
  QStringList titles;
  for (const QString &title : preferredTitles) {
    const QString clean = title.trimmed();
    if (!clean.isEmpty() && !titles.contains(clean, Qt::CaseInsensitive)) {
      titles.append(clean);
    }
  }
  for (const TrackItem &track : m_cachedLibraryTracks) {
    for (const QString &author : spotifyArtistNames(track.artist)) {
      if (spotifyArtistKey(author) == key && !track.title.trimmed().isEmpty() &&
          !titles.contains(track.title.trimmed(), Qt::CaseInsensitive) && titles.size() < 4) {
        titles.append(track.title.trimmed());
      }
    }
  }
  if (titles.isEmpty()) {
    CommonUi::InAppToast::post(this, QStringLiteral("Spotify reindex"),
                               QStringLiteral("No song titles found for %1.").arg(artistName));
    return;
  }
  m_attemptedAutoIndexKeys.remove(key);
  m_autoIndexQueue.prepend(ArtistIndexJob{artistName, titles, 0, true, true});
  processNextAutoIndexJob();
}

void optimizeSpotifyArtistImagesDir() {
  const QList<QPair<QString, int>> imageDirs = {
      {spotifyArtistImagesDir(), kSpotifyArtistImageMaxPx},
      {spotifyArtistThumbnailsDir(), kSpotifyArtistAvatarPx},
  };
  for (const auto &[dir, sidePx] : imageDirs) {
    const QDir imageDir(dir);
    if (!imageDir.exists()) {
      continue;
    }
    CommonUi::FileLock lock(dir + QStringLiteral(".lock"), false);
    if (!lock.held()) {
      continue;
    }
    const QStringList files =
        imageDir.entryList({QStringLiteral("*.jpg"), QStringLiteral("*.jpeg")}, QDir::Files);
    for (const QString &file : files) {
      const QString path = imageDir.filePath(file);
      if (QImageReader(path).size() == QSize(sidePx, sidePx)) {
        continue;
      }
      const QImage image = CommonUi::ImageUtils::centerCropSquare(QImage(path), sidePx);
      if (image.isNull()) {
        continue;
      }
      QSaveFile output(path);
      if (!output.open(QIODevice::WriteOnly)) {
        continue;
      }
      if (!image.save(&output, "JPG", 85) || !output.commit()) {
        output.cancelWriting();
      }
    }
  }
}

void MainWindow::reindexAllSpotifyArtists(bool includeLinked) {
  QHash<QString, QString> displayNames;
  QHash<QString, QStringList> titlesByArtist;
  for (const TrackItem &track : m_cachedLibraryTracks) {
    const QString title = track.title.trimmed();
    if (title.isEmpty()) {
      continue;
    }
    for (const QString &author : spotifyArtistNames(track.artist)) {
      const QString key = spotifyArtistKey(author);
      if (key.isEmpty()) {
        continue;
      }
      if (!displayNames.contains(key)) {
        displayNames.insert(key, author);
      }
      QStringList &titles = titlesByArtist[key];
      if (titles.size() < 3 && !titles.contains(title, Qt::CaseInsensitive)) {
        titles.append(title);
      }
    }
  }

  if (includeLinked) {
    m_attemptedAutoIndexKeys.clear();
    m_autoIndexQueue.clear();
    optimizeSpotifyArtistImagesDir();
  }

  QSet<QString> queuedKeys;
  for (const ArtistIndexJob &existing : std::as_const(m_autoIndexQueue)) {
    queuedKeys.insert(spotifyArtistKey(existing.artistName));
  }

  for (auto it = displayNames.cbegin(); it != displayNames.cend(); ++it) {
    const QString &key = it.key();
    if (queuedKeys.contains(key)) {
      continue;
    }
    const bool hasLink = !m_artistLinks.urls.value(key).isEmpty();
    if (!includeLinked && (hasLink || m_attemptedAutoIndexKeys.contains(key))) {
      continue;
    }
    const QStringList titles = titlesByArtist.value(key);
    if (!titles.isEmpty()) {
      m_autoIndexQueue.append(
          ArtistIndexJob{it.value(), titles, 0, includeLinked, includeLinked});
    }
  }
  processNextAutoIndexJob();
}

void MainWindow::processNextAutoIndexJob() {
  if (CommonUi::externalLaunchSuppressed()) {
    return;
  }
  if (m_autoIndexInFlight || m_autoIndexQueue.isEmpty() || !m_spotifyArtistMatcher) {
    return;
  }
  ArtistIndexJob job = m_autoIndexQueue.takeFirst();
  const QString key = spotifyArtistKey(job.artistName);
  if (!job.overwriteExisting && !m_artistLinks.urls.value(key).isEmpty()) {
    processNextAutoIndexJob();
    return;
  }
  if (job.titleIndex >= job.songTitles.size()) {
    m_attemptedAutoIndexKeys.insert(key);
    if (job.interactive) {
      CommonUi::InAppToast::post(
          this, QStringLiteral("Spotify match not found"),
          QStringLiteral("Could not verify %1 on Spotify from local song titles.")
              .arg(job.artistName));
    }
    processNextAutoIndexJob();
    return;
  }

  m_autoIndexInFlight = true;
  const QString songTitle = job.songTitles.at(job.titleIndex);
  m_spotifyArtistMatcher->matchArtistWithTrack(
      job.artistName, songTitle,
      [this, job, key](const SpotifyCoverSearch::ArtistMatchResult &result,
                       const QString &) mutable {
        m_autoIndexInFlight = false;
        if (result.found) {
          applySpotifyArtistLink(job.artistName, result.url, result.imageUrl);
          if (job.interactive) {
            CommonUi::InAppToast::post(
                this, QStringLiteral("Spotify artist linked"),
                QStringLiteral("%1 → %2").arg(job.artistName, result.name));
          }
        } else {
          job.titleIndex += 1;
          if (job.titleIndex < job.songTitles.size()) {
            m_autoIndexQueue.prepend(job);
          } else {
            m_attemptedAutoIndexKeys.insert(key);
            if (job.interactive) {
              CommonUi::InAppToast::post(
                  this, QStringLiteral("Spotify match not found"),
                  QStringLiteral("Could not verify %1 on Spotify from local song titles.")
                      .arg(job.artistName));
            }
          }
        }
        QTimer::singleShot(150, this, &MainWindow::processNextAutoIndexJob);
      });
}

void MainWindow::updateTrackDuration(const QString &filePath, qint64 durationMs, bool persist) {
  if (filePath.isEmpty() || durationMs <= 0) {
    return;
  }
  const QString clean = QDir::cleanPath(filePath);
  const QString canonical = QFileInfo(filePath).canonicalFilePath();
  const auto matches = [&](const TrackItem &track) {
    return (!track.filePath.isEmpty() && QDir::cleanPath(track.filePath) == clean) ||
           (!track.canonicalPath.isEmpty() && QDir::cleanPath(track.canonicalPath) == clean) ||
           (!canonical.isEmpty() &&
            ((!track.filePath.isEmpty() && QDir::cleanPath(track.filePath) == canonical) ||
             (!track.canonicalPath.isEmpty() && QDir::cleanPath(track.canonicalPath) == canonical)));
  };

  bool mprisNeedsUpdate = false;
  for (int r = 0; r < m_libraryModel->rowCount(); ++r) {
    TrackItem *track = m_libraryModel->trackAt(r);
    if (track && matches(*track) && track->durationMs != durationMs) {
      track->durationMs = durationMs;
      m_libraryModel->updateTrack(r, *track);
      mprisNeedsUpdate = true;
    }
  }
  for (TrackItem &track : m_cachedLibraryTracks) {
    if (matches(track) && track.durationMs != durationMs) {
      track.durationMs = durationMs;
      mprisNeedsUpdate = true;
    }
  }
  for (TrackItem &track : m_activePlayQueue) {
    if (matches(track) && track.durationMs != durationMs) {
      track.durationMs = durationMs;
      mprisNeedsUpdate = true;
    }
  }
  if (m_playlistMgr) {
    m_playlistMgr->updateTrackDuration(filePath, durationMs, persist);
  }

  if (mprisNeedsUpdate && m_audio && !m_audio->currentFilePath().isEmpty()) {
    const QString curClean = QDir::cleanPath(m_audio->currentFilePath());
    const QString curCanon = QFileInfo(m_audio->currentFilePath()).canonicalFilePath();
    if (curClean == clean || (!canonical.isEmpty() && (curClean == canonical || curCanon == canonical))) {
      TrackItem item = nowPlayingTrack();
      item.durationMs = durationMs;
      updateMprisTrack(item);
    }
  }
}

void MainWindow::updateCoverArt(const QString &filePath) {
  const QImage art = TagReader::extractAlbumArt(filePath);
  m_hasCoverArt = !art.isNull();
  m_coverArtLabel->setPixmap(CoverArt::render(art, m_coverArtLabel->width(), devicePixelRatioF()));
  m_coverArtLabel->setCursor(m_hasCoverArt ? Qt::ArrowCursor : Qt::PointingHandCursor);
  m_coverArtLabel->setToolTip(m_hasCoverArt ? QString() : QStringLiteral("Click to add album art"));
}

void MainWindow::setNowPlayingText(const QString &text) {
  m_nowPlayingText = text;
  updateNowPlayingLabel();
}

void MainWindow::setNowPlayingTrack(const TrackItem &item) {
  setNowPlayingText(item.artist.isEmpty()
                        ? item.displayTitle()
                        : (item.artist + " — " + item.displayTitle()));
}

void MainWindow::updateNowPlayingLabel() {
  if (!m_nowPlayingLabel) {
    return;
  }
  const int available = m_nowPlayingLabel->width();
  if (available <= 0) {
    // Not laid out yet: the ignored size hint means the full text cannot
    // resize anything, and the first resize elides it.
    if (m_nowPlayingLabel->text() != m_nowPlayingText) {
      m_nowPlayingLabel->setText(m_nowPlayingText);
    }
    return;
  }
  const QFontMetrics metrics(m_nowPlayingLabel->fontMetrics());
  const QString elided =
      metrics.elidedText(m_nowPlayingText, Qt::ElideRight, available);
  if (m_nowPlayingLabel->text() != elided) {
    m_nowPlayingLabel->setText(elided);
  }
  // Keeps the full title readable when it does not fit.
  m_nowPlayingLabel->setToolTip(m_nowPlayingText);
}

bool MainWindow::trackTableHasFocus() const {
  return m_trackTable && (m_trackTable->hasFocus() || m_trackTable->viewport()->hasFocus());
}

QString MainWindow::selectedTrackPath() const {
  if (!m_trackTable) {
    return {};
  }
  const QModelIndex index = m_trackTable->currentIndex();
  if (!index.isValid()) {
    return {};
  }
  return index.data(TrackModel::FilePathRole).toString();
}

bool MainWindow::revealSelectedTrack() {
  const QString path = selectedTrackPath();
  if (path.isEmpty()) {
    return false;
  }
  CommonUi::ShellActions::revealInFileManager(path);
  return true;
}

void MainWindow::playSelectedTrack() {
  const QModelIndex index = m_trackTable ? m_trackTable->currentIndex() : QModelIndex();
  if (index.isValid()) {
    onPlayTrack(index);
  }
}
