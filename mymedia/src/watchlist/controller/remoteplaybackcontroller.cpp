#include "watchlist/controller/remoteplaybackcontroller.h"

#include "media/playback/playbackresolver.h"
#include "watchlist/model/watchlistmodel.h"
#include "api/watchlisttypes.h"
#include "api/watchlistpoller.h"

#include <common-qt/async_task.h>

#include <QFileInfo>
#include <QPointer>

#include <algorithm>
#include <iterator>
#include <utility>

namespace {

QString relativeIn(const QString &folder, const QString &name) {
  return folder.isEmpty() ? name : folder + QLatin1Char('/') + name;
}

} // namespace

RemotePlaybackController::RemotePlaybackController(WatchlistModel *model,
                                                   WatchlistPoller *poller,
                                                   QObject *parent)
    : QObject(parent), m_model(model), m_poller(poller) {
  if (m_poller) {
    connect(m_poller, &WatchlistPoller::peersReceived, this,
            &RemotePlaybackController::pruneRemoteSources);
  }
}

void RemotePlaybackController::refreshLANPeers() {
  if (m_poller) {
    m_poller->pollPeers();
  }
}

void RemotePlaybackController::openRemoteItem(const QString &imdbId) {
  withRemoteSource(imdbId,
                   [this](const MediaItem &item, const RemoteMediaSource &source) {
                     if (source.isValid()) {
                       playRemoteItem(item, source);
                     } else {
                       emit noServerAvailable(item.remoteHosts);
                     }
                   });
}

void RemotePlaybackController::openRemoteMediaTree(const QString &imdbId) {
  withRemoteSource(imdbId,
                   [this](const MediaItem &item, const RemoteMediaSource &source) {
                     if (source.isValid()) {
                       openRemoteFolder(source);
                     } else {
                       emit noServerAvailable(item.remoteHosts);
                     }
                   });
}

void RemotePlaybackController::ensureRemoteSource(const MediaItem &item) {
  if (!m_poller || !m_model || item.remoteHosts.isEmpty() ||
      !m_model->localFolderFor(item).isEmpty()) {
    return;
  }
  // A folder-less source cannot map history, so it cannot drive the preview.
  const auto applyToDetails = [this](const QString &itemId,
                                     const RemoteMediaSource &source) {
    if (!source.isValid() || source.folder.isEmpty()) {
      return;
    }
    emit remoteSourceResolved(itemId, source.folder,
                              RemotePlayback::streamBaseUrl(source));
  };
  if (const auto cached = m_remoteSources.constFind(item.id);
      cached != m_remoteSources.cend()) {
    applyToDetails(item.id, *cached);
    return;
  }
  const QString itemId = item.id;
  const QPointer<RemotePlaybackController> self(this);
  requestRemoteSource(item, [self, itemId, applyToDetails](const RemoteMediaSource &source) {
    if (!self) {
      return;
    }
    applyToDetails(itemId, source);
  });
}

bool RemotePlaybackController::playCachedRemote(const MediaItem &item) {
  const auto cached = m_remoteSources.constFind(item.id);
  if (cached != m_remoteSources.cend() && cached->isValid()) {
    playRemoteItem(item, *cached);
    return true;
  }
  return false;
}

void RemotePlaybackController::withRemoteSource(
    const QString &imdbId,
    std::function<void(const MediaItem &, const RemoteMediaSource &)> then) {
  if (!m_model || !m_poller) {
    return;
  }
  const MediaItem *item = m_model->showById(imdbId.trimmed());
  if (!item) {
    return;
  }
  const QString itemId = item->id;
  const QPointer<RemotePlaybackController> self(this);
  requestRemoteSource(
      *item, [self, itemId, then = std::move(then)](const RemoteMediaSource &source) {
        // The list can be reloaded while the peer answers.
        if (!self || !self->m_model) {
          return;
        }
        const MediaItem *current = self->m_model->showById(itemId);
        if (current) {
          then(*current, source);
        }
      });
}

void RemotePlaybackController::requestRemoteSource(
    const MediaItem &item, std::function<void(const RemoteMediaSource &)> ready) {
  if (!m_poller || !m_model) {
    return;
  }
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
  const QPointer<RemotePlaybackController> self(this);
  m_poller->fetchPeersOnce(
      [self, itemId, hosts, ready = std::move(ready)](
          const QList<WatchlistLANPeer> &peers) {
        if (!self) {
          return;
        }
        // Negative answers are cached too, so a repaint cannot fire a request each.
        const auto deliver = [self, itemId, ready](const RemoteMediaSource &source) {
          if (!self) {
            return;
          }
          self->m_remoteSources.insert(itemId, source);
          QList<std::function<void(const RemoteMediaSource &)>> waiters =
              self->m_remoteLookups.take(itemId);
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
          const bool known =
              std::any_of(ordered.cbegin(), ordered.cend(),
                          [&peer](const WatchlistLANPeer &entry) {
                            return entry.hostname == peer.hostname &&
                                   entry.port == peer.port;
                          });
          if (!known) {
            ordered.append(peer);
          }
        }
        self->probeRemoteHosts(ordered, 0, itemId, deliver);
      });
}

void RemotePlaybackController::probeRemoteHosts(
    const QList<WatchlistLANPeer> &serving, int index, const QString &itemId,
    std::function<void(const RemoteMediaSource &)> ready) {
  if (index >= serving.size()) {
    ready(RemoteMediaSource{});
    return;
  }
  if (!m_poller) {
    ready(RemoteMediaSource{});
    return;
  }
  const WatchlistLANPeer peer = serving.at(index);
  const QString address = peer.address.isEmpty() ? peer.hostname : peer.address;
  const QPointer<RemotePlaybackController> self(this);
  m_poller->fetchPeerItem(
      address, peer.port, itemId,
      [self, serving, index, itemId, address, peer, ready](bool found,
                                                            const QString &folder) {
        if (!self) {
          return;
        }
        // Serving without a folder still counts; browsing is all that is left.
        if (found) {
          ready(RemoteMediaSource{address, peer.port, itemId, folder});
          return;
        }
        self->probeRemoteHosts(serving, index + 1, itemId, ready);
      });
}

void RemotePlaybackController::playRemoteItem(const MediaItem &item,
                                              const RemoteMediaSource &source) {
  if (!m_model) {
    return;
  }
  const QString recordedPath = m_model->lastWatchedPath(item.id);
  playRemoteItemAt(item, source, recordedPath,
                   m_model->lastWatchedPosition(item.id, recordedPath));
}

void RemotePlaybackController::playRemoteItemAt(const MediaItem &item,
                                                const RemoteMediaSource &source,
                                                const QString &recordedPath,
                                                std::optional<double> position) {
  if (!source.isValid() || !m_poller || !m_model) {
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
  const QPointer<RemotePlaybackController> self(this);
  m_poller->fetchPeerFolderNames(
      RemotePlayback::folderUrl(source, folder),
      [self, item, source, folder, fileName, position](const QStringList &names) {
        if (!self) {
          return;
        }
        const QString name =
            names.isEmpty() ? fileName : RemotePlayback::listedName(fileName, names);
        if (name.isEmpty()) {
          self->openRemoteFolder(source);
          return;
        }

        const QString target = relativeIn(folder, name);
        // A different file has its own timeline; only this file's position resumes.
        const double startSeconds =
            name.compare(fileName, Qt::CaseInsensitive) == 0 ? position.value_or(0.0)
                                                             : 0.0;

        const auto finishPlayback = [self, item, source, folder, name, names, target,
                                     startSeconds](const ProbedMedia &probed) {
          if (!self || !self->m_model) {
            return;
          }
          QString playTarget = target;
          double playStartSeconds = startSeconds;
          // The same credits rule, probed over the network off the GUI thread.
          if (RemotePlayback::episodeFinished(playStartSeconds, probed.durationSeconds,
                                              probed.chapters)) {
            const QString next = RemotePlayback::nextEpisodeName(name, names);
            if (!next.isEmpty()) {
              playTarget = relativeIn(folder, next);
              playStartSeconds = 0.0;
            }
          }

          const QString nextName = RemotePlayback::nextEpisodeName(playTarget, names);
          const QString nextRelative =
              nextName.isEmpty() ? QString() : relativeIn(folder, nextName);
          const QString remotePath = RemotePlayback::peerPath(source, playTarget);
          const QString nextRemotePath =
              nextRelative.isEmpty() ? QString() : RemotePlayback::peerPath(source, nextRelative);
          self->m_model->notePlayed(item.id, remotePath);
          emit self->remotePlayRequested(
              RemotePlayback::fileUrl(source, playTarget), remotePath, item.id,
              playStartSeconds,
              nextRelative.isEmpty() ? QString()
                                     : RemotePlayback::fileUrl(source, nextRelative),
              nextRemotePath);
        };

        CommonUi::AsyncTask<ProbedMedia>::run(
            self.data(),
            [url = RemotePlayback::fileUrl(source, target)](const auto &) {
              return PlaybackResolver::probeMedia(url);
            },
            [finishPlayback](ProbedMedia probed) { finishPlayback(probed); },
            [finishPlayback](const QString &) { finishPlayback(ProbedMedia{}); });
      });
}

void RemotePlaybackController::playHistoryRemote(const MediaItem &item,
                                                 const ViewHistoryEntry &entry) {
  withRemoteSource(
      item.id,
      [this, recordedPath = entry.path, position = entry.position](
          const MediaItem &current, const RemoteMediaSource &source) {
        if (!source.isValid()) {
          emit noServerAvailable(current.remoteHosts);
          return;
        }
        playRemoteItemAt(current, source, recordedPath, position);
      });
}

void RemotePlaybackController::openRemoteFolder(const RemoteMediaSource &source) {
  const QString url = WatchlistLAN::mediaUrl(source.address, source.port, source.itemId);
  if (!url.isEmpty()) {
    emit openRemoteFolderRequested(url);
  }
}

void RemotePlaybackController::pruneRemoteSources(const QList<WatchlistLANPeer> &peers) {
  for (auto it = m_remoteSources.begin(); it != m_remoteSources.end();) {
    const bool stillAdvertised =
        std::any_of(peers.cbegin(), peers.cend(), [&entry = *it](const WatchlistLANPeer &peer) {
          const QString address = peer.address.isEmpty() ? peer.hostname : peer.address;
          return peer.serving && peer.port == entry.port && address == entry.address;
        });
    it = stillAdvertised ? std::next(it) : m_remoteSources.erase(it);
  }
}
