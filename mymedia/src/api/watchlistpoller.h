#pragma once

#include "core/models.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

/// Polls the daemon's LAN and health endpoints asynchronously on the GUI event
/// loop. QNetworkAccessManager is already non-blocking, so no worker thread is
/// needed; a poll already in flight for the same endpoint is skipped instead of
/// stacking up.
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

  /// Resolves the current peer list once. Used when the user opens a title
  /// hosted by another machine; the callback runs on the GUI thread and
  /// receives an empty list when the daemon cannot answer.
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
  using Done = std::function<void(bool ok, const QByteArray &body)>;
  QNetworkAccessManager *manager();
  QUrl endpoint(const QString &path) const;
  void send(const QString &path, Done done);
  void abortInFlight();

  QNetworkAccessManager *m_manager = nullptr;
  QUrl m_root;
  bool m_peersInFlight = false;
  bool m_healthInFlight = false;
  bool m_stopped = false;
};
