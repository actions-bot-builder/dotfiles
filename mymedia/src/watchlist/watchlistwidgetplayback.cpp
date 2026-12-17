#include "watchlist/watchlistwidget.h"
#include "media/mediatreepopup.h"
#include "media/mediatreewidget.h"
#include "media/playbackresolver.h"
#include "media/torrentmetadata.h"
#include "watchlist/itemdetailswidget.h"
#include "watchlist/watchordermodels.h"
#include "watchlist/watchlistpoller.h"

#include <common-qt/media_filename_parser.h>
#include <common-qt/widgets.h>
#include <common-qt/ui.h>
#include <common-qt/text_utils.h>

#include <QFileInfo>
#include <QToolTip>

#include <algorithm>
#include <iterator>
#include <utility>

namespace {

QString relativeIn(const QString &folder, const QString &name) {
  return folder.isEmpty() ? name : folder + QLatin1Char('/') + name;
}

} // namespace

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
  m_mediaTreePopup->setChildDisplayNames(mediaTreeChildTitles(roots));
  m_popupOriginWidget = focusReturnWidget ? focusReturnWidget : QApplication::focusWidget();
  m_mediaTreePopup->showAtPath(roots, focusTarget, played);
}

void WatchlistWidget::torrentResumeFinished(const QString &itemID) {
  m_activeTorrentResumes.remove(itemID);
}

QHash<QString, QString> WatchlistWidget::mediaTreeChildTitles(const QStringList &roots) const {
  QHash<QString, QString> names;
  if (!m_model) {
    return names;
  }
  const QList<MediaItem> &shows = m_model->allShowsRef();
  if (shows.isEmpty()) {
    return names;
  }

  for (const QString &rootPath : roots) {
    const QFileInfoList children =
        QDir(rootPath).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &child : children) {
      const QString name = child.fileName();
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
          names.insert(QDir::cleanPath(child.absoluteFilePath()), title);
          break;
        }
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
      const auto cached = m_remoteSources.constFind(item.id);
      if (cached != m_remoteSources.cend() && cached->isValid()) {
        playRemoteItem(item, *cached);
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
  if (m_model->isAvailableAnywhere(*s)) {
    openRemoteItem(s->id);
  }
}

void WatchlistWidget::refreshLANPeers() {
  if (!m_poller) {
    return;
  }
  m_poller->pollPeers();
}

void WatchlistWidget::openRemoteItem(const QString &imdbId) {
  withRemoteSource(imdbId, [this](const MediaItem &item, const RemoteMediaSource &source) {
    if (source.isValid()) {
      playRemoteItem(item, source);
    } else {
      showNoServerTooltip(item.remoteHosts);
    }
  });
}

void WatchlistWidget::ensureRemoteSource(const MediaItem &item) {
  if (!m_poller || item.remoteHosts.isEmpty() ||
      !m_model->localFolderFor(item).isEmpty()) {
    return;
  }
  // A folder-less source cannot map history, so it cannot drive the preview.
  const auto applyToDetails = [this](const QString &itemId, const RemoteMediaSource &source) {
    if (!m_detailsWidget || !source.isValid() || source.folder.isEmpty()) {
      return;
    }
    m_detailsWidget->setRemoteSource(itemId, source.folder,
                                     RemotePlayback::streamBaseUrl(source));
  };
  if (const auto cached = m_remoteSources.constFind(item.id);
      cached != m_remoteSources.cend()) {
    applyToDetails(item.id, *cached);
    return;
  }
  const QString itemId = item.id;
  requestRemoteSource(
      item, [applyToDetails, itemId](const RemoteMediaSource &source) {
        applyToDetails(itemId, source);
      });
}

void WatchlistWidget::withRemoteSource(
    const QString &imdbId, std::function<void(const MediaItem &, const RemoteMediaSource &)> then) {
  const MediaItem *item = m_model->showById(imdbId.trimmed());
  if (!item || !m_poller) {
    return;
  }
  const QString itemId = item->id;
  requestRemoteSource(*item, [this, itemId, then = std::move(then)](
                                 const RemoteMediaSource &source) {
    // The list can be reloaded while the peer answers.
    const MediaItem *current = m_model->showById(itemId);
    if (current) {
      then(*current, source);
    }
  });
}

void WatchlistWidget::requestRemoteSource(
    const MediaItem &item, std::function<void(const RemoteMediaSource &)> ready) {
  const QString itemId = item.id.trimmed();
  if (const auto cached = m_remoteSources.constFind(itemId);
      cached != m_remoteSources.cend()) {
    ready(*cached);
    return;
  }
  // A click and the pane share one round of discovery.
  if (m_remoteLookups.contains(itemId)) {
    m_remoteLookups[itemId].append(std::move(ready));
    return;
  }
  m_remoteLookups.insert(itemId, {});
  const QStringList hosts = item.remoteHosts;
  m_poller->fetchPeersOnce([this, itemId, hosts, ready = std::move(ready)](
                               const QList<WatchlistLANPeer> &peers) {
    // Negative answers are cached too, so a repaint cannot fire a request each.
    const auto deliver = [this, itemId, ready](const RemoteMediaSource &source) {
      m_remoteSources.insert(itemId, source);
      QList<std::function<void(const RemoteMediaSource &)>> waiters =
          m_remoteLookups.take(itemId);
      waiters.append(ready);
      for (const auto &waiter : waiters) {
        if (waiter) {
          waiter(source);
        }
      }
    };

    QList<WatchlistLANPeer> serving;
    for (const WatchlistLANPeer &peer : peers) {
      if (peer.serving && peer.port > 0) {
        serving.append(peer);
      }
    }
    if (serving.isEmpty()) {
      deliver(RemoteMediaSource{});
      return;
    }
    // Advertised hosts first; a peer's inventory can be newer than this copy.
    QList<WatchlistLANPeer> ordered;
    for (const QString &host : hosts) {
      for (const WatchlistLANPeer &peer : serving) {
        if (peer.hostname.compare(host, Qt::CaseInsensitive) == 0) {
          ordered.append(peer);
        }
      }
    }
    for (const WatchlistLANPeer &peer : serving) {
      const bool known = std::any_of(ordered.cbegin(), ordered.cend(),
                                     [&peer](const WatchlistLANPeer &entry) {
                                       return entry.hostname == peer.hostname &&
                                              entry.port == peer.port;
                                     });
      if (!known) {
        ordered.append(peer);
      }
    }
    probeRemoteHosts(ordered, 0, itemId, deliver);
  });
}

void WatchlistWidget::probeRemoteHosts(const QList<WatchlistLANPeer> &serving, int index,
                                       const QString &itemId,
                                       std::function<void(const RemoteMediaSource &)> ready) {
  if (index >= serving.size()) {
    ready(RemoteMediaSource{});
    return;
  }
  const WatchlistLANPeer peer = serving.at(index);
  const QString address = peer.address.isEmpty() ? peer.hostname : peer.address;
  m_poller->fetchPeerItem(
      address, peer.port, itemId,
      [this, serving, index, itemId, address, peer, ready](bool found, const QString &folder) {
        // Serving without a folder still counts; browsing is all that is left.
        if (found) {
          ready(RemoteMediaSource{address, peer.port, itemId, folder});
          return;
        }
        probeRemoteHosts(serving, index + 1, itemId, ready);
      });
}

void WatchlistWidget::playRemoteItem(const MediaItem &item, const RemoteMediaSource &source) {
  const QString recordedPath = m_model->lastWatchedPath(item.id);
  playRemoteItemAt(item, source, recordedPath,
                   m_model->lastWatchedPosition(item.id, recordedPath));
}

void WatchlistWidget::playRemoteItemAt(const MediaItem &item, const RemoteMediaSource &source,
                                       const QString &recordedPath,
                                       std::optional<double> position) {
  if (!source.isValid() || !m_poller) {
    return;
  }
  const QString relative = RemotePlayback::relativePath(recordedPath, source.folder);
  if (relative.isEmpty()) {
    openRemoteFolder(source);
    return;
  }

  const QString directory = QFileInfo(relative).path();
  const QString folder = directory == QStringLiteral(".") ? QString() : directory;
  const QString fileName = QFileInfo(relative).fileName();
  m_poller->fetchPeerFolderNames(
      RemotePlayback::folderUrl(source, folder),
      [this, item, source, folder, fileName, position](const QStringList &names) {
        const QString name =
            names.isEmpty() ? fileName : RemotePlayback::listedName(fileName, names);
        if (name.isEmpty()) {
          openRemoteFolder(source);
          return;
        }

        QString target = relativeIn(folder, name);
        // A different file has its own timeline; only this file's position resumes.
        double startSeconds = name.compare(fileName, Qt::CaseInsensitive) == 0
                                  ? position.value_or(0.0)
                                  : 0.0;

        // The same credits rule, probed over the network.
        const ProbedMedia probed =
            PlaybackResolver::probeMedia(RemotePlayback::fileUrl(source, target));
        if (RemotePlayback::episodeFinished(startSeconds, probed.durationSeconds,
                                            probed.chapters)) {
          const QString next = RemotePlayback::nextEpisodeName(name, names);
          if (!next.isEmpty()) {
            target = relativeIn(folder, next);
            startSeconds = 0.0;
          }
        }

        const QString nextName = RemotePlayback::nextEpisodeName(target, names);
        const QString nextRelative = nextName.isEmpty() ? QString() : relativeIn(folder, nextName);
        const QString remotePath = RemotePlayback::peerPath(source, target);
        const QString nextRemotePath = nextRelative.isEmpty()
                                          ? QString()
                                          : RemotePlayback::peerPath(source, nextRelative);
        m_model->notePlayed(item.id, remotePath);
        emit remotePlayRequested(RemotePlayback::fileUrl(source, target), remotePath, item.id,
                                 startSeconds,
                                 nextRelative.isEmpty() ? QString()
                                                       : RemotePlayback::fileUrl(source, nextRelative),
                                 nextRemotePath);
      });
}

void WatchlistWidget::openRemoteFolder(const RemoteMediaSource &source) {
  const QString url = WatchlistLAN::mediaUrl(source.address, source.port, source.itemId);
  if (!url.isEmpty()) {
    emit openRemoteFolderRequested(url);
  }
}

void WatchlistWidget::pruneRemoteSources(const QList<WatchlistLANPeer> &peers) {
  for (auto it = m_remoteSources.begin(); it != m_remoteSources.end();) {
    const bool stillAdvertised =
        std::any_of(peers.cbegin(), peers.cend(), [&entry = *it](const WatchlistLANPeer &peer) {
          const QString address = peer.address.isEmpty() ? peer.hostname : peer.address;
          return peer.serving && peer.port == entry.port && address == entry.address;
        });
    it = stillAdvertised ? std::next(it) : m_remoteSources.erase(it);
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
