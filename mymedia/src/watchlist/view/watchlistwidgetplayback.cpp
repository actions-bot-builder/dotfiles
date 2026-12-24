#include "watchlist/view/watchlistwidget.h"
#include "api/watchlistclient.h"
#include "media/tree/mediatreepopup.h"
#include "media/tree/mediatreewidget.h"
#include "media/playback/playbackresolver.h"
#include "streaming/core/torrentmetadata.h"
#include "watchlist/view/itemdetailswidget.h"
#include "watchorder/watchordermodels.h"
#include "api/watchlistpoller.h"
#include "watchlist/controller/remoteplaybackcontroller.h"

#include <common-qt/media_filename_parser.h>
#include <common-qt/widgets.h>
#include <common-qt/ui.h>
#include <common-qt/text_utils.h>

#include <QFileInfo>
#include <QToolTip>

#include <algorithm>
#include <iterator>
#include <utility>

bool WatchlistWidget::isMediaTreePopupVisible() const {
  return m_mediaTreePopup && m_mediaTreePopup->isVisible();
}

bool WatchlistWidget::closeMediaTreePopup() {
  return m_mediaTreePopup && m_mediaTreePopup->closePopup();
}

void WatchlistWidget::openMediaTreeAt(const QString &path, const QString &lastPlayedPath,
                                      QWidget *focusReturnWidget) {
  const QString target = path.trimmed();
  if (target.isEmpty() || !QDir::isAbsolutePath(target)) {
    return;
  }

  const QStringList roots = mediaRoots();
  // The tree only holds the marked folders, so a path outside them (a peer's, or
  // a mount that is gone) would come up empty; stat-ing it can also block.
  const QString cleanTarget = QDir::cleanPath(target);
  const bool inRoots = std::any_of(roots.cbegin(), roots.cend(), [&cleanTarget](const QString &root) {
    const QString cleanRoot = QDir::cleanPath(root);
    return cleanTarget == cleanRoot || cleanTarget.startsWith(cleanRoot + QLatin1Char('/'));
  });
  if (!inRoots) {
    return;
  }

  // A book-like local file has no folder to browse: open it in its reader.
  const QFileInfo targetInfo(target);
  if (targetInfo.isFile() && !CommonUi::MediaFilenameParser::isMediaFile(targetInfo.fileName())) {
    CommonUi::ShellActions::openFile(target);
    return;
  }

  if (!m_mediaTreePopup) {
    m_mediaTreePopup = new MediaTreePopup(m_thumbMgr, window());
    connect(m_mediaTreePopup, &MediaTreePopup::closed, this, [this]() {
      if (m_deleteShortcut) {
        m_deleteShortcut->setEnabled(true);
      }
      if (m_popupClosedByFileActivation) {
        m_popupClosedByFileActivation = false;
        if (m_popupOriginWidget && m_popupOriginWidget->isVisible()) {
          m_popupOriginWidget->setFocus();
        } else if (m_latestWatchedView && m_latestWatchedView->isVisible()) {
          m_latestWatchedView->setFocus();
        } else {
          m_listView->setFocus();
        }
      } else {
        m_listView->setFocus();
      }
      m_popupOriginWidget = nullptr;
    });
    connect(m_mediaTreePopup, &MediaTreePopup::fileActivated, this, [this]() {
      m_popupClosedByFileActivation = true;
    });
  }
  if (m_deleteShortcut) {
    m_deleteShortcut->setEnabled(false);
  }

  // The Open button passes the played file's folder; select the file itself
  // when it is still there, so the marked row is also the focused row. When it
  // is gone the tree itself climbs to the nearest surviving ancestor, which is
  // the same rule the Media & History tab uses.
  QString focusTarget = target;
  const QString played = lastPlayedPath.trimmed();
  const QFileInfo focusInfo(target);
  const QString focusDir =
      focusInfo.isDir() ? focusInfo.absoluteFilePath() : focusInfo.absolutePath();
  const QString cleanPlayed =
      played.isEmpty() || !QDir::isAbsolutePath(played)
          ? QString()
          : QDir::cleanPath(QFileInfo(played).absoluteFilePath());
  const QString cleanFocusDir = QDir::cleanPath(focusDir);
  if (!cleanPlayed.isEmpty() && QFileInfo(cleanPlayed).isFile() &&
      (cleanPlayed == cleanFocusDir ||
       cleanPlayed.startsWith(cleanFocusDir == QStringLiteral("/") ? cleanFocusDir
                                                                       : cleanFocusDir + QLatin1Char('/')))) {
    focusTarget = played;
  }
  m_popupOriginWidget = focusReturnWidget ? focusReturnWidget : QApplication::focusWidget();
  m_mediaTreePopup->showAtPath(roots, focusTarget, played);
  m_mediaTreePopup->setChildDisplayNames(
      mediaTreeChildTitles(m_mediaTreePopup->topLevelChildPaths()));
}

void WatchlistWidget::torrentResumeFinished(const QString &itemID) {
  m_activeTorrentResumes.remove(itemID);
}

QHash<QString, QString> WatchlistWidget::mediaTreeChildTitles(
    const QStringList &childPaths) const {
  QHash<QString, QString> names;
  if (!m_model) {
    return names;
  }
  const QList<MediaItem> &shows = m_model->allShowsRef();
  if (shows.isEmpty()) {
    return names;
  }

  for (const QString &childPath : childPaths) {
    const QString name = QFileInfo(childPath).fileName();
    if (name.isEmpty()) {
      continue;
    }
    for (const MediaItem &show : shows) {
      if (show.isReading()) {
        continue;
      }
      const QString title = show.title.trimmed();
      if (title.isEmpty()) {
        continue;
      }
      // A numbered film ("Example Movie Part Two") is its own title, not a copy of
      // "Example Movie"; series keep the lenient matcher.
      const bool matches = show.isMovie()
                               ? CommonUi::Text::movieNameMatchesTitle(name, title)
                               : CommonUi::Text::nameMatchesTitle(name, title);
      if (matches) {
        names.insert(QDir::cleanPath(childPath), title);
        break;
      }
    }
  }
  return names;
}

bool WatchlistWidget::tryPlayRecordedEpisode(const MediaItem &item) {
  if (m_model->lastPlaybackIsTorrent(item.id)) {
    const QString torrentPath = m_model->lastTorrentPath(item.id);
    if (!torrentPath.isEmpty()) {
      // The daemon probe and metadata lookup are asynchronous. Ignore every
      // additional resume until the current mpv process exits, so rapid clicks
      // cannot queue up a series of players.
      if (!m_activeTorrentResumes.isEmpty()) {
        return true;
      }
      m_activeTorrentResumes.insert(item.id);
      const QString code = TorrentMeta::episodeCode(torrentPath);
      CommonUi::InAppToast::post(
          window(), code.isEmpty() ? tr("Loading stream") : tr("Loading stream %1").arg(code),
          item.title, 10000);
      const WatchOrderRecord record = m_client->cachedWatchOrder(item.id);
      emit resumeTorrentRequested(
          item.title, item.id, streamAssignmentTargets(item, record),
          m_model->lastTorrentSource(item.id), m_model->lastTorrentHash(item.id),
          m_model->lastTorrentFileID(item.id).value_or(0), torrentPath,
          m_model->lastTorrentPosition(item.id).value_or(0.0));
      return true;
    }
  }

  const QString recordedPath = m_model->lastWatchedPath(item.id);
  // Relocate by season/episode so a renamed show or file keeps its resume point.
  const QString historyPath =
      PlaybackResolver::relocateRecordedPath(recordedPath, m_model->localFolderFor(item));
  if (historyPath.isEmpty() || !QFileInfo(historyPath).isFile()) {
    // Only when nothing is local: a half-copied library must not silently
    // switch machines.
    if (m_model->localFolderFor(item).isEmpty()) {
      if (m_remotePlayback && m_remotePlayback->playCachedRemote(item)) {
        return true;
      }
    }
    return false;
  }
  const std::optional<double> storedPosition = m_model->lastWatchedPosition(item.id, recordedPath);
  const QString target = PlaybackResolver::resolvePlayTarget(
      historyPath, PlaybackResolver::defaultHistoryLogPath(), storedPosition);
  const double startSeconds = target == historyPath ? storedPosition.value_or(0.0) : 0.0;
  m_model->notePlayed(item.id, target);
  emit playLocalFileRequested(target, item.id, startSeconds);
  return true;
}

bool WatchlistWidget::openFocusedMediaTree() {
  if (!m_delegate || !m_delegate->isButtonFocused()) {
    return false;
  }
  const QModelIndex cur = m_listView->currentIndex();
  const QString localPath = cur.data(WatchlistModel::LocalFolderRole).toString();
  if (localPath.isEmpty()) {
    return false;
  }
  openMediaTreeAt(localPath,
                  m_model->lastWatchedPath(cur.data(WatchlistModel::ImdbIdRole).toString()));
  return true;
}

void WatchlistWidget::playHistoryPath() {
  if (const MediaItem *s = detailsItem()) {
    tryPlayRecordedEpisode(*s);
  }
}

void WatchlistWidget::playNextEpisode(const QString &path) {
  const MediaItem *s = detailsItem();
  const QString target = path.trimmed();
  if (!s || s->isDeleted || m_model->isSessionDeleted(s->id) || target.isEmpty() ||
      !QFileInfo(target).isFile()) {
    return;
  }
  const QString itemId = s->id;
  m_model->notePlayed(itemId, target);
  emit playLocalFileRequested(target, itemId, 0.0);
  updateDetails();
}

void WatchlistWidget::playSelectedMedia() {
  const MediaItem *s = currentItem();
  if (s) {
    playMediaById(s->id, m_listView);
  }
}

void WatchlistWidget::playLatestWatchedItem(const QModelIndex &index) {
  if (!index.isValid()) {
    return;
  }
  if (m_latestWatchedView) {
    m_latestWatchedView->setFocus(Qt::MouseFocusReason);
  }
  playMediaById(index.data(WatchlistModel::ImdbIdRole).toString(), m_latestWatchedView);
}

void WatchlistWidget::showLatestWatchedDetails(const QModelIndex &index) {
  if (m_latestWatchedView) {
    m_latestWatchedView->setFocus(Qt::MouseFocusReason);
  }
  const QString id = index.data(WatchlistModel::ImdbIdRole).toString();
  if (id.isEmpty()) {
    return;
  }
  const bool alreadyShowing =
      id == m_latestWatchedDetailsId && m_listView && !m_listView->currentIndex().isValid();
  if (alreadyShowing) {
    return;
  }

  m_latestWatchedDetailsId = id;
  if (m_detailsWidget) {
    m_detailsWidget->flushPendingSaves();
  }
  // The middle list gives up its item so the details belong to this card.
  if (m_listView && m_listView->selectionModel()) {
    m_listView->selectionModel()->clear();
  }
  if (m_listView) {
    m_listView->setCurrentIndex(QModelIndex());
  }
  if (m_selectionKeeper) {
    // Forget the released row, so a background refresh does not select it again.
    m_selectionKeeper->setKey(QString());
  }
  if (m_delegate) {
    m_delegate->hideNotesPopover();
  }
  if (m_latestWatchedDelegate) {
    m_latestWatchedDelegate->setOpenedImdbId(id);
  }
  if (m_latestWatchedView && m_latestWatchedView->viewport()) {
    m_latestWatchedView->viewport()->update();
  }
  updateDetails();
  updateLazyLoadedItems();
}

void WatchlistWidget::playMediaById(const QString &imdbId, QWidget *focusReturnWidget) {
  const MediaItem *s = m_model ? m_model->showById(imdbId) : nullptr;
  if (!s || s->isDeleted || m_model->isSessionDeleted(s->id)) {
    return;
  }
  if ((s->isTV() || s->isMovie()) &&
      s->tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive)) {
    const quint32 nextSeason = s->isMovie() ? 1 : s->progress.value_or(0) + 1;
    if (!confirmWatchOrderPredecessors(*s, nextSeason)) {
      return;
    }
  }

  if (tryPlayRecordedEpisode(*s)) {
    return;
  }

  const QString folder = m_model->localFolderFor(*s);
  if (!folder.isEmpty()) {
    openMediaTreeAt(folder, m_model->lastWatchedPath(s->id), focusReturnWidget);
    return;
  }
  // A remote-only copy plays over the LAN; unavailable titles do nothing.
  if (m_model->isAvailableAnywhere(*s) && m_remotePlayback) {
    m_remotePlayback->openRemoteItem(s->id);
  }
}

void WatchlistWidget::showNoServerTooltip(const QStringList &hosts) {
  // The switch lives in this app, not on the serving host (which may run the
  // daemon alone), so name the control the user can actually reach.
  QToolTip::showText(QCursor::pos(),
                     QStringLiteral("No machine is serving this title over the LAN.\n"
                                    "Enable \"Serve from peers\" to ask %1.")
                         .arg(hosts.join(QStringLiteral(", "))),
                     this);
}
