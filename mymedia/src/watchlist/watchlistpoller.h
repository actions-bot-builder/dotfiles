#pragma once

#include "core/models.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QUrl>

#include <functional>

/// Polls the daemon's LAN and health endpoints asynchronously on a worker
/// thread so unreachable peers cannot stall GUI painting.
/// Results are delivered queued to the GUI thread; a poll already in flight for
/// the same endpoint is skipped instead of stacking up.
class WatchlistPoller : public QObject {
  Q_OBJECT
public:
  explicit WatchlistPoller(QObject *parent = nullptr);
  ~WatchlistPoller() override;

  /// Accepts the same url the generated client is configured with: the
  /// trailing `/api` is optional and stripped before request paths are built.
  void setApiRoot(const QUrl &baseUrl);
  void pollPeers();
  void pollHealth();

  /// Resolves the current peer list once, off the GUI thread. Used when the
  /// user opens a title hosted by another machine; the callback runs on the
  /// GUI thread and receives an empty list when the daemon cannot answer.
  void fetchPeersOnce(std::function<void(const QList<WatchlistLANPeer> &)> callback);

  /// The peer's own `local_path`, the only thing that maps this host's history
  /// entry into that peer's tree. The callback runs on the GUI thread and gets
  /// an empty folder when the peer is unreachable or does not serve the item.
  void fetchPeerItem(const QString &address, int port, const QString &itemId,
                     std::function<void(bool found, const QString &folder)> callback);

  /// Names inside one served folder (WebDAV PROPFIND); empty when the listing
  /// failed.
  void fetchPeerFolderNames(const QString &folderUrl,
                            std::function<void(const QStringList &names)> callback);

  /// The thread the requests actually run on; the GUI thread never touches the
  /// network access manager.
  QThread *pollThread() { return &m_thread; }

signals:
  void peersReceived(const QList<WatchlistLANPeer> &peers);
  /// The daemon could not answer (unreachable, timed out or refused).
  void peersUnavailable();
  void healthReceived(int skippedEvents, const QString &status,
                      const QList<WatchlistJobHealth> &jobs);
  void healthUnavailable();
  void peerItemReceived(bool found, const QString &folder);
  void peerItemUnavailable();
  void peerFolderNamesReceived(const QStringList &names);

private:
  Q_SIGNAL void apiRootChanged(const QUrl &baseUrl);
  Q_SIGNAL void peersPollRequested();
  Q_SIGNAL void healthPollRequested();
  Q_SIGNAL void shutdownRequested();
  Q_SIGNAL void peerItemRequested(const QString &address, int port, const QString &itemId);
  Q_SIGNAL void peerFolderNamesRequested(const QString &folderUrl);

  QThread m_thread;
};
