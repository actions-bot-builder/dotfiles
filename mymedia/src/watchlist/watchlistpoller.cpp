#include "watchlist/watchlistpoller.h"
#include <common-qt/date_utils.h>
#include "gen/apimodelfields.h"
#include "media/remoteplayback.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include <common-qt/json_store.h>
#include <common-qt/prelude.h>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>


namespace {

/// Matches the generated client's timeout for optional lookups: a poll that is
/// still unanswered after this says nothing the user can act on.
constexpr int kRequestTimeoutMs = 5000;

QList<WatchlistLANPeer> parsePeers(const QByteArray &body) {
  const QJsonDocument document = QJsonDocument::fromJson(body);
  QList<WatchlistLANPeer> peers;
  if (!document.isArray()) {
    return peers;
  }
  for (const QJsonValue &value : document.array()) {
    WatchlistLANPeer peer =
        CommonUi::JsonMapping::fromJson<WatchlistLANPeer>(value.toObject());
    peer.hostname = peer.hostname.trimmed();
    peer.address = peer.address.trimmed();
    if (!peer.hostname.isEmpty()) {
      peers.append(peer);
    }
  }
  return peers;
}

QList<WatchlistJobHealth> parseJobs(const QJsonArray &array) {
  QList<WatchlistJobHealth> jobs;
  for (const QJsonValue &value : array) {
    const QJsonObject object = value.toObject();
    WatchlistJobHealth job =
        CommonUi::JsonMapping::fromJson<WatchlistJobHealth>(object);
    if (job.name.isEmpty()) {
      continue;
    }
    // CommonUi::Dates::instant accepts the millisecond stamps the shared decoder does not.
    job.failingSince =
        CommonUi::Dates::instant(object.value(QStringLiteral("failing_since")).toString());
    jobs.append(job);
  }
  return jobs;
}

}
/// Creates the network manager on the poll thread and tracks each asynchronous
/// reply independently, so overlapping polls and shutdown cancel safely.
class WatchlistPollWorker : public QObject {
  Q_OBJECT
public:
  explicit WatchlistPollWorker(QUrl root) : m_root(std::move(root)) {}

public slots:
  void setRoot(const QUrl &root) { m_root = root; }

  void pollPeers() {
    if (m_stopped || m_peersInFlight) {
      return;
    }
    m_peersInFlight = true;
    send(QStringLiteral("/api/lan/peers"), [this](bool ok, const QByteArray &body) {
      m_peersInFlight = false;
      if (!ok) {
        emit peersUnavailable();
        return;
      }
      emit peersReceived(parsePeers(body));
    });
  }

  void pollHealth() {
    if (m_stopped || m_healthInFlight) {
      return;
    }
    m_healthInFlight = true;
    send(QStringLiteral("/api/health"), [this](bool ok, const QByteArray &body) {
      m_healthInFlight = false;
      if (!ok) {
        emit healthUnavailable();
        return;
      }
      const QJsonObject object = QJsonDocument::fromJson(body).object();
      const int skippedEvents =
          static_cast<int>(object.value(QStringLiteral("skipped_events")).toInteger());
      emit healthReceived(skippedEvents, object.value(QStringLiteral("status")).toString(),
                          parseJobs(object.value(QStringLiteral("jobs")).toArray()));
    });
  }

  /// Asks the peer where it keeps one item. A peer answers with its own
  /// `local_path`, which is the only thing that can map this host's recorded
  /// history entry into that peer's served tree.
  void fetchPeerItem(const QString &address, int port, const QString &itemId) {
    if (m_stopped) {
      emit peerItemUnavailable();
      return;
    }
    if (!m_manager) {
      m_manager = new QNetworkAccessManager(this);
      m_manager->setProxy(QNetworkProxy::NoProxy);
    }
    const QString host = address.trimmed();
    const QString id = itemId.trimmed();
    if (host.isEmpty() || port <= 0 || id.isEmpty()) {
      emit peerItemUnavailable();
      return;
    }
    const QString urlString = QStringLiteral("http://%1:%2/api/items/%3")
                                  .arg(host)
                                  .arg(port)
                                  .arg(QString::fromUtf8(QUrl::toPercentEncoding(id)));
    QNetworkRequest request{QUrl(urlString)};
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    QNetworkReply *reply = m_manager->get(request);

    auto *timeout = new QTimer(reply);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
    timeout->start(kRequestTimeoutMs);

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, timeout, id]() {
              timeout->stop();
              const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
              const bool ok =
                  reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
              bool found = false;
              QString folder;
              if (ok) {
                const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
                // An older daemon answers the item route with its inventory.
                const auto takeItem = [&](const QJsonObject &object) {
                  if (found || object.value(QStringLiteral("id")).toString().trimmed().compare(
                                   id, Qt::CaseInsensitive) != 0) {
                    return;
                  }
                  found = true;
                  folder = object.value(QStringLiteral("local_path")).toString().trimmed();
                };
                if (document.isObject()) {
                  takeItem(document.object());
                } else if (document.isArray()) {
                  for (const QJsonValue &value : document.array()) {
                    takeItem(value.toObject());
                  }
                }
              }
              reply->deleteLater();
              if (m_stopped) {
                return;
              }
              if (found) {
                emit peerItemReceived(true, folder);
              } else {
                emit peerItemUnavailable();
              }
            });
  }

  /// The sibling names of a resumed episode come from the folder listing the
  /// peer already serves as WebDAV.
  void fetchPeerFolderNames(const QString &folderUrl) {
    if (m_stopped || folderUrl.trimmed().isEmpty()) {
      emit peerFolderNamesReceived({});
      return;
    }
    if (!m_manager) {
      m_manager = new QNetworkAccessManager(this);
      m_manager->setProxy(QNetworkProxy::NoProxy);
    }
    QNetworkRequest request{QUrl(folderUrl.trimmed())};
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    request.setRawHeader("Depth", "1");
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/xml"));
    QNetworkReply *reply = m_manager->sendCustomRequest(
        request, "PROPFIND",
        QByteArrayLiteral("<?xml version=\"1.0\"?><propfind xmlns=\"DAV:\">"
                          "<prop><displayname/></prop></propfind>"));

    auto *timeout = new QTimer(reply);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
    timeout->start(kRequestTimeoutMs);

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, timeout]() {
              timeout->stop();
              const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
              const bool ok =
                  reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
              const QByteArray body = ok ? reply->readAll() : QByteArray();
              reply->deleteLater();
              if (m_stopped) {
                return;
              }
              emit peerFolderNamesReceived(ok ? RemotePlayback::namesFromDavMultistatus(body)
                                              : QStringList{});
            });
  }

  /// Stops the worker and interrupts every poll in flight, so shutdown never
  /// waits for a timeout. Polls queued behind this one see the flag and return.
  void stop() {
    m_stopped = true;
    // Both endpoints can have a reply outstanding at the same time now, so this
    // aborts the whole set rather than one remembered reply.
    if (m_manager) {
      const QList<QNetworkReply *> replies = m_manager->findChildren<QNetworkReply *>();
      for (QNetworkReply *reply : replies) {
        reply->abort();
      }
    }
  }

signals:
  void peersReceived(const QList<WatchlistLANPeer> &peers);
  void peersUnavailable();
  void healthReceived(int skippedEvents, const QString &status,
                      const QList<WatchlistJobHealth> &jobs);
  void healthUnavailable();
  void peerItemReceived(bool found, const QString &folder);
  void peerItemUnavailable();
  void peerFolderNamesReceived(const QStringList &names);

private:
  /// Called with the response body when the daemon answered 2xx, and with an
  /// empty body otherwise (unreachable, refused, timed out, non-2xx).
  using Done = std::function<void(bool ok, const QByteArray &body)>;

  QUrl endpoint(const QString &path) const {
    QUrl url = m_root;
    QString base = url.path();
    while (base.length() > 1 && base.endsWith('/')) {
      base.chop(1);
    }
    if (base.endsWith(QStringLiteral("/api"))) {
      base.chop(4);
    }
    url.setPath(base + path);
    return url;
  }

  /// Arms one request and returns; the reply reports through `done` on the poll
  /// thread's event loop. The timeout lives with the reply, so a reply that is
  /// aborted (by stop()) tears its timer down with it.
  void send(const QString &path, Done done) {
    if (!m_manager) {
      m_manager = new QNetworkAccessManager(this);
      m_manager->setProxy(QNetworkProxy::NoProxy);
    }
    QNetworkRequest request(endpoint(path));
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    QNetworkReply *reply = m_manager->get(request);

    auto *timeout = new QTimer(reply);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
    timeout->start(kRequestTimeoutMs);

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, timeout, done = std::move(done)]() {
              timeout->stop();
              const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
              const bool ok =
                  reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
              const QByteArray body = ok ? reply->readAll() : QByteArray();
              reply->deleteLater();
              // A stop() in progress must not report a reply nobody asked for
              // any more: the owner is on its way out.
              if (!m_stopped) {
                done(ok, body);
              }
            });
  }

  QUrl m_root;
  QNetworkAccessManager *m_manager = nullptr;
  bool m_peersInFlight = false;
  bool m_healthInFlight = false;
  bool m_stopped = false;
};

WatchlistPoller::WatchlistPoller(QObject *parent) : QObject(parent) {
  qRegisterMetaType<QList<WatchlistLANPeer>>("QList<WatchlistLANPeer>");
  qRegisterMetaType<QList<WatchlistJobHealth>>("QList<WatchlistJobHealth>");

  auto *worker = new WatchlistPollWorker(QUrl());
  worker->moveToThread(&m_thread);
  connect(&m_thread, &QThread::finished, worker, &QObject::deleteLater);
  connect(this, &WatchlistPoller::apiRootChanged, worker,
          &WatchlistPollWorker::setRoot, Qt::QueuedConnection);
  connect(this, &WatchlistPoller::peersPollRequested, worker,
          &WatchlistPollWorker::pollPeers, Qt::QueuedConnection);
  connect(this, &WatchlistPoller::healthPollRequested, worker,
          &WatchlistPollWorker::pollHealth, Qt::QueuedConnection);
  connect(
      this, &WatchlistPoller::shutdownRequested, worker,
      [worker]() {
        worker->stop();
        QThread::currentThread()->quit();
      },
      Qt::QueuedConnection);
  connect(worker, &WatchlistPollWorker::peersReceived, this,
          &WatchlistPoller::peersReceived);
  connect(worker, &WatchlistPollWorker::peersUnavailable, this,
          &WatchlistPoller::peersUnavailable);
  connect(worker, &WatchlistPollWorker::healthReceived, this,
          &WatchlistPoller::healthReceived);
  connect(worker, &WatchlistPollWorker::healthUnavailable, this,
          &WatchlistPoller::healthUnavailable);
  connect(worker, &WatchlistPollWorker::peerItemReceived, this,
          &WatchlistPoller::peerItemReceived);
  connect(worker, &WatchlistPollWorker::peerItemUnavailable, this,
          &WatchlistPoller::peerItemUnavailable);
  connect(worker, &WatchlistPollWorker::peerFolderNamesReceived, this,
          &WatchlistPoller::peerFolderNamesReceived);
  connect(this, &WatchlistPoller::peerItemRequested, worker,
          &WatchlistPollWorker::fetchPeerItem, Qt::QueuedConnection);
  connect(this, &WatchlistPoller::peerFolderNamesRequested, worker,
          &WatchlistPollWorker::fetchPeerFolderNames, Qt::QueuedConnection);
  m_thread.setObjectName(QStringLiteral("watchlist-poller"));
  m_thread.start();
}

WatchlistPoller::~WatchlistPoller() {
  if (!m_thread.isRunning()) {
    // The finished handler already deleted the worker with its thread.
    return;
  }
  // Abort polls on the worker before stopping its event loop.
  emit shutdownRequested();
  m_thread.wait();
}

void WatchlistPoller::setApiRoot(const QUrl &baseUrl) {
  emit apiRootChanged(baseUrl);
}

void WatchlistPoller::pollPeers() {
  emit peersPollRequested();
}

void WatchlistPoller::pollHealth() {
  emit healthPollRequested();
}

void WatchlistPoller::fetchPeersOnce(
    std::function<void(const QList<WatchlistLANPeer> &)> callback) {
  if (!callback) {
    pollPeers();
    return;
  }
  // Both connections are dropped by the first answer, so a slow request cannot
  // deliver twice. They also die with the poller, which the widget owns.
  auto shared =
      std::make_shared<std::function<void(const QList<WatchlistLANPeer> &)>>(std::move(callback));
  auto peersConnection = std::make_shared<QMetaObject::Connection>();
  auto unavailableConnection = std::make_shared<QMetaObject::Connection>();
  *peersConnection = connect(
      this, &WatchlistPoller::peersReceived, this,
      [peersConnection, unavailableConnection, shared](const QList<WatchlistLANPeer> &peers) {
        QObject::disconnect(*peersConnection);
        QObject::disconnect(*unavailableConnection);
        (*shared)(peers);
      });
  *unavailableConnection = connect(this, &WatchlistPoller::peersUnavailable, this,
                                   [peersConnection, unavailableConnection, shared]() {
                                     QObject::disconnect(*peersConnection);
                                     QObject::disconnect(*unavailableConnection);
                                     (*shared)({});
                                   });
  pollPeers();
}

void WatchlistPoller::fetchPeerItem(const QString &address, int port, const QString &itemId,
                                    std::function<void(bool found, const QString &folder)> callback) {
  if (!callback) {
    return;
  }
  // Both connections are dropped by the first answer, so a slow request cannot
  // deliver twice. They also die with the poller, which the widget owns.
  auto shared = std::make_shared<std::function<void(bool, const QString &)>>(std::move(callback));
  auto receivedConnection = std::make_shared<QMetaObject::Connection>();
  auto unavailableConnection = std::make_shared<QMetaObject::Connection>();
  *receivedConnection = connect(
      this, &WatchlistPoller::peerItemReceived, this,
      [receivedConnection, unavailableConnection, shared](bool found, const QString &folder) {
        QObject::disconnect(*receivedConnection);
        QObject::disconnect(*unavailableConnection);
        (*shared)(found, folder);
      });
  *unavailableConnection = connect(this, &WatchlistPoller::peerItemUnavailable, this,
                                   [receivedConnection, unavailableConnection, shared]() {
                                     QObject::disconnect(*receivedConnection);
                                     QObject::disconnect(*unavailableConnection);
                                     (*shared)(false, QString());
                                   });
  emit peerItemRequested(address, port, itemId);
}

void WatchlistPoller::fetchPeerFolderNames(const QString &folderUrl,
                                           std::function<void(const QStringList &names)> callback) {
  if (!callback) {
    return;
  }
  auto shared = std::make_shared<std::function<void(const QStringList &)>>(std::move(callback));
  auto connection = std::make_shared<QMetaObject::Connection>();
  *connection = connect(this, &WatchlistPoller::peerFolderNamesReceived, this,
                        [connection, shared](const QStringList &names) {
                          QObject::disconnect(*connection);
                          (*shared)(names);
                        });
  emit peerFolderNamesRequested(folderUrl);
}

#include "watchlistpoller.moc"
