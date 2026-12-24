#pragma once

#include "core/models.h"
#include "media/playback/remoteplayback.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class WatchlistModel;
class WatchlistPoller;

/// Resolves and plays the LAN copy of a watchlist title. Discovery, peer
/// handshakes, folder listing and the ffprobe credits check live here; the
/// widget only binds the results to its details pane/player signals.
class RemotePlaybackController : public QObject {
  Q_OBJECT
public:
  explicit RemotePlaybackController(WatchlistModel *model, WatchlistPoller *poller,
                                    QObject *parent = nullptr);

  void refreshLANPeers();
  /// Opens the title's peer copy straight away (recorded file or folder).
  void openRemoteItem(const QString &imdbId);
  /// Opens the peer's WebDAV folder for a title with no local media tree.
  void openRemoteMediaTree(const QString &imdbId);
  /// Resolves the peer copy once and reports it for the details preview.
  void ensureRemoteSource(const MediaItem &item);
  /// Plays an already-resolved peer copy without a new discovery round.
  bool playCachedRemote(const MediaItem &item);
  void playHistoryRemote(const MediaItem &item, const ViewHistoryEntry &entry);
  /// Drops copies discovery no longer advertises at that address and port.
  void pruneRemoteSources(const QList<WatchlistLANPeer> &peers);

signals:
  void remoteSourceResolved(const QString &itemId, const QString &peerFolder,
                            const QString &streamBase);
  void remotePlayRequested(const QString &streamUrl, const QString &remotePath,
                           const QString &itemID, double startSeconds,
                           const QString &nextStreamUrl, const QString &nextRemotePath);
  void openRemoteFolderRequested(const QString &url);
  void noServerAvailable(const QStringList &hosts);

private:
  /// An invalid source means no discovered peer serves `item`.
  void requestRemoteSource(const MediaItem &item,
                           std::function<void(const RemoteMediaSource &)> ready);
  /// Resolves the peer's copy and hands the current item and source to `then`.
  void withRemoteSource(
      const QString &imdbId,
      std::function<void(const MediaItem &, const RemoteMediaSource &)> then);
  void probeRemoteHosts(const QList<WatchlistLANPeer> &serving, int index,
                        const QString &itemId,
                        std::function<void(const RemoteMediaSource &)> ready);
  /// The successor when the position sits in the credits.
  void playRemoteItem(const MediaItem &item, const RemoteMediaSource &source);
  /// Plays the recorded file inside a peer's copy; an empty relative path opens
  /// the peer's folder instead. `position` applies to that file only.
  void playRemoteItemAt(const MediaItem &item, const RemoteMediaSource &source,
                        const QString &recordedPath, std::optional<double> position);
  void openRemoteFolder(const RemoteMediaSource &source);

  WatchlistModel *m_model = nullptr;
  WatchlistPoller *m_poller = nullptr;
  /// Resolved copies by watchlist id, dropped when discovery stops seeing them.
  QHash<QString, RemoteMediaSource> m_remoteSources;
  /// Waiters on the lookup in flight per title.
  QHash<QString, QList<std::function<void(const RemoteMediaSource &)>>> m_remoteLookups;
};
