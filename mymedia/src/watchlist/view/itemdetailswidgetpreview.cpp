#include "watchlist/view/itemdetailswidget.h"
#include "watchlist/view/itemdetailswidgetinternal.h"
#include <common-qt/date_utils.h>

#include "watchorder/watchordermodels.h"
#include "watchorder/inlinewatchorderwidget.h"
#include "media/playback/foldermanager.h"
#include "media/playback/playbackresolver.h"
#include "media/playback/remoteplayback.h"
#include "seriesgraph/seriesgraphpanel.h"
#include <common-qt/perf_timer.h>
#include "app/styles.h"
#include "api/watchlistclient.h"
#include "watchlist/model/watchlistmodel.h"
#include <common-qt/async_video_frame_extractor.h>

#include <QContextMenuEvent>
#include <QDir>
#include <QStyle>
#include <common-qt/hover_action_controller.h>
#include <common-qt/text_popover.h>
#include <common-qt/ui.h>

#include <common-qt/widgets.h>
#include <qnamespace.h>

#include <cmath>

using namespace ItemDetails;

namespace {

QString formatFrameTimestamp(double positionSeconds) {
  const qint64 totalSeconds =
      std::isfinite(positionSeconds) && positionSeconds > 0.0
          ? static_cast<qint64>(std::floor(positionSeconds))
          : 0;
  const qint64 hours = totalSeconds / 3600;
  const qint64 minutes = (totalSeconds % 3600) / 60;
  const qint64 seconds = totalSeconds % 60;
  if (hours > 0) {
    return QStringLiteral("%1:%2:%3")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
  }
  return QStringLiteral("%1:%2")
      .arg(minutes, 2, 10, QLatin1Char('0'))
      .arg(seconds, 2, 10, QLatin1Char('0'));
}

} // namespace


void ItemDetailsWidget::resolveHistoryPath(const QString &recordedPath, const QString &localPath,
                                           std::optional<double> positionSeconds) {
  if (recordedPath.isEmpty()) {
    clearHistoryResolution();
    return;
  }
  // Details re-render on every model update; the same selection at the same
  // position must keep the frame it already resolved instead of walking the
  // folder again.
  const QString key = m_activeImdbId + QChar(0x1f) + recordedPath + QChar(0x1f) + localPath +
                      QChar(0x1f) + QString::number(positionSeconds.value_or(-1)) +
                      QChar(0x1f) + m_remotePeerFolder + QChar(0x1f) + m_remoteStreamBase;
  if (key == m_historyResolvingKey) {
    return;
  }
  m_historyResolvingKey = key;
  // The previous title's frame must not sit under the new title while the
  // worker resolves.
  resetFramePreview();

  if (!m_historyQueue) {
    m_historyQueue = std::make_unique<HistoryQueue>(this, 1);
    m_historyQueue->setHandlers(
        nullptr,
        [this](quint64, const HistoryResolution &resolution) {
          applyHistoryResolution(resolution);
        },
        nullptr);
  }

  HistoryResolutionInput input{m_activeImdbId,  recordedPath,   localPath, m_markedFolders,
                               positionSeconds, m_remotePeerFolder, m_remoteStreamBase};
  const quint64 generation = m_historyQueue->startGeneration();
  m_historyQueue->submit(
      generation, input,
      [](const HistoryResolutionInput &jobInput, const HistoryQueue::CancelToken &cancelled,
         const HistoryQueue::Emit &) -> HistoryResolution {
        HistoryResolution resolution;
        resolution.itemId = jobInput.itemId;
        resolution.positionSeconds = jobInput.positionSeconds;
        if (cancelled->load()) {
          return resolution;
        }
        // The recording names the peer's own file; map it into its served folder.
        if (!jobInput.peerFolder.isEmpty() && !jobInput.streamBase.isEmpty()) {
          const QString relative =
              RemotePlayback::relativePath(jobInput.recordedPath, jobInput.peerFolder);
          if (!relative.isEmpty()) {
            resolution.historyPath = jobInput.recordedPath;
            resolution.streamUrl = RemotePlayback::fileUrl(jobInput.streamBase, relative);
            resolution.hasHistoryFile = !resolution.streamUrl.isEmpty();
            return resolution;
          }
        }
        // Same rule as WatchlistModel::localFolderFor: the daemon's local path
        // wins, else the recorded file's own folder.
        QString localFolder = jobInput.localPath;
        if (localFolder.isEmpty()) {
          const QFileInfo recordedInfo(jobInput.recordedPath);
          if (recordedInfo.isFile()) {
            localFolder = recordedInfo.absolutePath();
          }
        }
        const QString relocated =
            PlaybackResolver::relocateRecordedPath(jobInput.recordedPath, localFolder);
        // Fall back to the stale recorded path for display: it still explains
        // what was watched when the media is gone.
        resolution.historyPath = relocated.isEmpty() ? jobInput.recordedPath : relocated;
        resolution.hasHistoryFile = QFileInfo(resolution.historyPath).isFile();
        if (cancelled->load()) {
          return resolution;
        }
        // Link only while the recording (or a surviving folder inside a marked
        // root) can be revealed; otherwise the panel shows plain text, no hand
        // cursor.
        const QStringList markedFolders = jobInput.markedFolders.isEmpty()
                                              ? FolderManager::existingFoldersFromDisk()
                                              : jobInput.markedFolders;
        resolution.revealTarget = revealTargetForPath(resolution.historyPath, markedFolders);
        if (cancelled->load()) {
          return resolution;
        }
        if (resolution.hasHistoryFile && !cancelled->load()) {
          const QString probeTarget =
              resolution.streamUrl.isEmpty() ? resolution.historyPath : resolution.streamUrl;
          PlaybackPosition position;
          if (jobInput.positionSeconds.has_value()) {
            position.timeSeconds = *jobInput.positionSeconds;
            position.found = true;
          } else if (resolution.streamUrl.isEmpty()) {
            position = PlaybackResolver::latestPositionForPath(
                PlaybackResolver::defaultHistoryLogPath(), resolution.historyPath);
          }
          if (position.found && position.timeSeconds > 0.0 && !cancelled->load()) {
            const ProbedMedia probed = PlaybackResolver::probeMedia(probeTarget);
            if (probed.durationSeconds > 0.0) {
              position.lengthSeconds = probed.durationSeconds;
            } else if (resolution.streamUrl.isEmpty() &&
                       jobInput.positionSeconds.has_value() &&
                       position.lengthSeconds <= 0.0) {
              position.lengthSeconds = PlaybackResolver::latestPositionForPath(
                  PlaybackResolver::defaultHistoryLogPath(), resolution.historyPath)
                  .lengthSeconds;
            }
            resolution.currentEpisodeFinished =
                PlaybackResolver::isEpisodeFinished(position, probed.chapters);
          }
        }
        if (cancelled->load()) {
          return resolution;
        }
        if (resolution.streamUrl.isEmpty() && QDir::isAbsolutePath(resolution.historyPath)) {
          const SeasonEpisodeNumber current =
              PlaybackResolver::seasonEpisodeFromPath(resolution.historyPath);
          if (current.isValid()) {
            resolution.nextEpisodePath =
                PlaybackResolver::findNextEpisodeFile(resolution.historyPath, current);
          }
        }
        return resolution;
      });
}

void ItemDetailsWidget::clearHistoryResolution() {
  if (m_historyQueue) {
    // A queued answer for the deselected title must not refill the panel.
    m_historyQueue->cancelAll();
  }
  m_historyResolvingKey.clear();
  resetFramePreview();
}

void ItemDetailsWidget::showFramePathPopover(const QPoint &globalPos) {
  if (!m_framePopover || !m_frameLabel->isVisible() || m_historyPath.isEmpty()) {
    return;
  }
  m_framePopover->showText(m_historyPath, globalPos);
}

void ItemDetailsWidget::hideFramePathPopover() {
  if (m_frameHover) {
    m_frameHover->cancel();
  }
  if (m_framePopover && m_framePopover->isVisible()) {
    m_framePopover->hide();
  }
}

void ItemDetailsWidget::showFrameTextFallback() {
  if (m_frameTimestampLabel) {
    m_frameTimestampLabel->clear();
    m_frameTimestampLabel->hide();
  }
  const QString fileName = QFileInfo(m_historyPath).fileName();
  if (fileName.isEmpty()) {
    return;
  }
  // Dot-separated release filenames have no spaces, so Qt wordWrap clips both
  // sides. Elide in the middle with the mono font instead.
  CommonUi::applyCodeFont(m_frameLabel);
  m_frameLabel->setWordWrap(false);
  const int avail = qMax(80, m_frameLabel->contentsRect().width() - 12);
  m_frameLabel->setText(m_frameLabel->fontMetrics().elidedText(fileName, Qt::ElideMiddle, avail));
  // The frame is only a preview: a playable file or a revealable folder stays
  // clickable even when extraction produced no image.
  if (m_framePlayable || !m_historyRevealTarget.isEmpty()) {
    m_frameLabel->setCursor(Qt::PointingHandCursor);
  } else {
    m_frameLabel->unsetCursor();
  }
  m_frameTextFallback = true;
}

void ItemDetailsWidget::resetFramePreview() {
  m_historyPath.clear();
  m_historyRevealTarget.clear();
  m_framePlayable = false;
  m_frameIsTorrent = false;
  m_currentEpisodeFinished = false;
  setNextEpisodePath(QString());
  updateFramePreview(QString(), false, std::nullopt);
}

void ItemDetailsWidget::setRemoteSource(const QString &itemId, const QString &peerFolder,
                                        const QString &streamBase) {
  if (m_remoteItemId == itemId && m_remotePeerFolder == peerFolder &&
      m_remoteStreamBase == streamBase) {
    return;
  }
  m_remoteItemId = itemId;
  m_remotePeerFolder = peerFolder;
  m_remoteStreamBase = streamBase;
  if (!itemId.isEmpty() && itemId != m_activeImdbId) {
    // Only the selected title may re-render.
    return;
  }
  // Resolve again: the cached key now carries the peer.
  m_historyResolvingKey.clear();
  updateDetails();
}

void ItemDetailsWidget::showTorrentFramePreview(const QString &torrentFileName,
                                                const QString &episodeCode) {
  if (m_historyQueue) {
    m_historyQueue->cancelAll();
  }
  m_historyResolvingKey.clear();
  m_historyRevealTarget.clear();
  m_historyPath = torrentFileName;
  m_framePlayable = true;
  hideFramePathPopover();
  m_frameIsTorrent = true;
  m_currentEpisodeFinished = false;
  setNextEpisodePath(QString());
  m_frameLoader->cancel();
  m_framePath.clear();
  m_frameInput.clear();
  m_framePosition = -1;
  m_frameSource = QPixmap();
  m_frameTextFallback = false;
  m_frameLabel->setPixmap(QPixmap());
  m_frameLabel->setWordWrap(true);
  QString text = QStringLiteral("Torrent stream");
  if (!episodeCode.isEmpty()) {
    text += QLatin1Char(' ') + episodeCode;
  }
  if (m_frameTimestampLabel) {
    m_frameTimestampLabel->clear();
    m_frameTimestampLabel->hide();
  }
  m_frameLabel->setText(text);
  m_frameLabel->setCursor(Qt::PointingHandCursor);
  m_frameLabel->show();
}

void ItemDetailsWidget::applyHistoryResolution(const HistoryResolution &resolution) {
  if (resolution.itemId != m_activeImdbId || resolution.historyPath.isEmpty()) {
    return;
  }
  m_historyPath = resolution.historyPath;
  m_historyRevealTarget = resolution.revealTarget;
  m_currentEpisodeFinished = resolution.currentEpisodeFinished;
  setNextEpisodePath(resolution.nextEpisodePath);
  updateFramePreview(resolution.historyPath, resolution.hasHistoryFile,
                     resolution.positionSeconds, resolution.streamUrl);
  if (m_seriesGraphPanel && !m_frameIsTorrent) {
    const QPair<int, int> watchedEpisode = seasonEpisodeNumbersFromPath(resolution.historyPath);
    if (watchedEpisode.first > 0 && watchedEpisode.second > 0) {
      m_seriesGraphPanel->setWatchedEpisode(watchedEpisode.first, watchedEpisode.second,
                                            m_currentEpisodeFinished);
    }
  }
}

void ItemDetailsWidget::updateFramePreview(const QString &historyPath, bool playable,
                                           std::optional<double> positionSeconds,
                                           const QString &streamUrl) {
  m_historyPath = historyPath;
  m_framePlayable = playable;
  m_frameIsTorrent = false;
  // A LAN peer's file is fetched from its URL.
  const QString frameInput = streamUrl.isEmpty() ? historyPath : streamUrl;
  m_frameLabel->setToolTip(QString());
  hideFramePathPopover();
  if (historyPath.isEmpty()) {
    m_frameLoader->cancel();
    m_framePath.clear();
    m_frameInput.clear();
    m_framePosition = -1;
    m_frameSource = QPixmap();
    m_frameTextFallback = false;
    if (m_frameTimestampLabel) {
      m_frameTimestampLabel->clear();
      m_frameTimestampLabel->hide();
    }
    m_frameLabel->setPixmap(QPixmap());
    m_frameLabel->clear();
    m_frameLabel->setToolTip(QString());
    m_frameLabel->unsetCursor();
    m_frameLabel->hide();
    return;
  }

  if (!playable) {
    // Nothing to extract or play: name the last played file and let a click
    // reveal it when a marked media folder is available.
    m_frameLoader->cancel();
    m_framePath.clear();
    m_frameInput.clear();
    m_framePosition = -1;
    m_frameSource = QPixmap();
    m_frameLabel->setPixmap(QPixmap());
    showFrameTextFallback();
    m_frameLabel->show();
    return;
  }

  const double position = positionSeconds.value_or(0);
  if (historyPath == m_framePath && position == m_framePosition && frameInput == m_frameInput) {
    return;
  }
  m_framePath = historyPath;
  m_frameInput = frameInput;
  m_framePosition = position;
  m_frameSource = QPixmap();
  m_frameTextFallback = false;
  m_frameLabel->setPixmap(QPixmap());
  m_frameLabel->setWordWrap(false);
  if (m_frameTimestampLabel) {
    m_frameTimestampLabel->clear();
    m_frameTimestampLabel->hide();
  }
  m_frameLabel->setText(QStringLiteral("Loading frame…"));
  m_frameLabel->setCursor(Qt::PointingHandCursor);
  m_frameLabel->show();
  m_frameLoader->extractFrame(m_frameInput, position, 480);
}

void ItemDetailsWidget::applyFramePixmap() {
  if (!m_frameLabel || m_frameSource.isNull()) {
    return;
  }
  const QSize room = m_frameLabel->contentsRect().size();
  if (room.width() <= 0 || room.height() <= 0) {
    return;
  }
  m_frameTextFallback = false;
  m_frameLabel->setText(QString());
  m_frameLabel->setPixmap(
      m_frameSource.scaled(room, Qt::KeepAspectRatio, Qt::SmoothTransformation));
  applyFrameTimestampBadge();
}

void ItemDetailsWidget::applyFrameTimestampBadge() {
  if (!m_frameTimestampLabel || !m_frameLabel) {
    return;
  }
  if (m_frameSource.isNull() || m_frameTextFallback || m_framePosition < 0.0) {
    m_frameTimestampLabel->clear();
    m_frameTimestampLabel->hide();
    return;
  }
  const QRect room = m_frameLabel->contentsRect();
  if (room.width() <= 0 || room.height() <= 0) {
    m_frameTimestampLabel->hide();
    return;
  }
  m_frameTimestampLabel->setText(formatFrameTimestamp(m_framePosition));
  m_frameTimestampLabel->ensurePolished();
  m_frameTimestampLabel->adjustSize();
  const int inset = CommonUi::scalePx(10);
  const int x = room.right() - m_frameTimestampLabel->width() - inset + 1;
  const int y = room.bottom() - m_frameTimestampLabel->height() - inset + 1;
  m_frameTimestampLabel->move(qMax(room.left(), x), qMax(room.top(), y));
  m_frameTimestampLabel->raise();
  m_frameTimestampLabel->show();
}

int ItemDetailsWidget::posterWidthForHeight(int height) const {
  if (height <= 0) {
    return ItemDetails::kPosterMinWidth;
  }
  const int artworkWidth = qRound(double(height) * 2.0 / 3.0);
  // The panel's margin and frame sit outside the artwork, so the label is a
  // little wider than the poster itself.
  const int chrome = 2 * (m_posterLabel->margin() +
                          m_posterLabel->style()->pixelMetric(QStyle::PM_DefaultFrameWidth));
  return artworkWidth + chrome;
}

void ItemDetailsWidget::applyPosterPixmap() {
  if (!m_posterLabel) {
    return;
  }

  const int availableHeight = m_posterLabel->contentsRect().height();
  if (availableHeight <= 0) {
    return;
  }
  const int width = posterWidthForHeight(availableHeight);
  if (width > 0 && m_posterLabel->width() != width) {
    m_posterLabel->setFixedWidth(width);
  }

  if (m_posterSource.isNull()) {
    m_posterDisplay = QPixmap();
    m_posterLabel->setPixmap(QPixmap());
    return;
  }

  // Scale to cover the fixed 2:3 artwork area, then crop the excess from the
  // center so every pixel is artwork and every title takes the same width.
  const QSize artworkSize(qRound(double(availableHeight) * 2.0 / 3.0), availableHeight);
  const QPixmap scaled = m_posterSource.scaled(artworkSize, Qt::KeepAspectRatioByExpanding,
                                               Qt::SmoothTransformation);
  const QRect crop((scaled.width() - artworkSize.width()) / 2,
                   (scaled.height() - artworkSize.height()) / 2, artworkSize.width(),
                   artworkSize.height());
  m_posterDisplay = scaled.copy(crop);
  m_posterLabel->setText(QString());
  m_posterLabel->setPixmap(m_posterDisplay);
}

bool ItemDetailsWidget::eventFilter(QObject *obj, QEvent *event) {
  if (event->type() == QEvent::ContextMenu && obj->isWidgetType() &&
      obj->property("detailsForwardContextMenu").toBool() && !m_activeImdbId.isEmpty()) {
    auto *contextEvent = static_cast<QContextMenuEvent *>(event);
    emit itemContextMenuRequested(m_activeImdbId, contextEvent->globalPos());
    event->accept();
    return true;
  }
  if (m_notesEdit && obj == m_notesEdit->editor() && event->type() == QEvent::FocusOut) {
    saveCurrentNotes();
  }

  if (m_titleEditor && obj == m_titleEditor->label() &&
      event->type() == QEvent::MouseButtonRelease) {
    beginTitleEdit();
    return true;
  }

  if ((obj == m_imdbRatingBadge || obj == m_anilistRatingBadge) &&
      event->type() == QEvent::MouseButtonRelease) {
    auto *me = static_cast<QMouseEvent *>(event);
    if (me->button() == Qt::LeftButton) {
      const QString &url = obj == m_imdbRatingBadge ? m_imdbRatingUrl : m_anilistRatingUrl;
      if (!url.isEmpty()) {
        emit providerRatingClicked(url);
        return true;
      }
    }
  }

  if (obj == m_frameLabel) {
    if (event->type() == QEvent::Leave) {
      hideFramePathPopover();
    }
    if (event->type() == QEvent::MouseButtonRelease) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (me->button() == Qt::LeftButton) {
        hideFramePathPopover();
        if (m_framePlayable) {
          // A missing preview must not block playback of an existing file.
          emit playHistoryPathClicked();
          return true;
        }
        if (!m_historyRevealTarget.isEmpty() && !m_historyPath.isEmpty()) {
          emit revealHistoryPathRequested(m_historyPath);
          return true;
        }
      }
    } else if (event->type() == QEvent::Resize) {
      if (!m_frameSource.isNull()) {
        applyFramePixmap();
      } else if (m_frameTextFallback) {
        showFrameTextFallback();
      }
    }
  }

  if (obj == m_posterLabel) {
    if (event->type() == QEvent::Enter) {
      emit synopsisHovered();
    } else if (event->type() == QEvent::Leave) {
      emit synopsisHoverLeft();
    } else if (event->type() == QEvent::ToolTip) {
      return true;
    } else if (event->type() == QEvent::MouseButtonRelease) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (me->button() == Qt::LeftButton) {
        if (m_titleEditor && m_titleEditor->isEditing()) {
          m_titleEditor->commit();
          return true;
        }
        emit posterClicked();
        return true;
      }
    } else if (event->type() == QEvent::Resize) {
      // The notes block decides the row height, so the art is re-fitted to the
      // card whenever the layout hands it a new one.
      applyPosterPixmap();
    }
  }

  return QWidget::eventFilter(obj, event);
}

void ItemDetailsWidget::contextMenuEvent(QContextMenuEvent *event) {
  if (m_activeImdbId.isEmpty()) {
    QWidget::contextMenuEvent(event);
    return;
  }
  emit itemContextMenuRequested(m_activeImdbId, event->globalPos());
  event->accept();
}
