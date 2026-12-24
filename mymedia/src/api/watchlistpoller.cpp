#include "api/watchlistpoller.h"
#include <common-qt/date_utils.h>
#include "media/playback/remoteplayback.h"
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
#include <QTimer>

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
    const QJsonObject object = value.toObject();
    WatchlistLANPeer peer;
    peer.hostname = object.value(QStringLiteral("hostname")).toString().trimmed();
    peer.address = object.value(QStringLiteral("address")).toString().trimmed();
    peer.port = object.value(QStringLiteral("port")).toInt();
    peer.serving = object.value(QStringLiteral("serving")).toBool();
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
    WatchlistJobHealth job;
    job.name = object.value(QStringLiteral("name")).toString();
    job.status = object.value(QStringLiteral("status")).toString();
    job.message = object.value(QStringLiteral("message")).toString();
    job.consecutiveFailures =
        object.value(QStringLiteral("consecutive_failures")).toInt();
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

} // namespace

WatchlistPoller::WatchlistPoller(QObject *parent) : QObject(parent) {
  qRegisterMetaType<QList<WatchlistLANPeer>>("QList<WatchlistLANPeer>");
  qRegisterMetaType<QList<WatchlistJobHealth>>("QList<WatchlistJobHealth>");
}

WatchlistPoller::~WatchlistPoller() {
  m_stopped = true;
  abortInFlight();
}

void WatchlistPoller::abortInFlight() {
  if (!m_manager) {
    return;
  }
  const QList<QNetworkReply *> replies = m_manager->findChildren<QNetworkReply *>();
  for (QNetworkReply *reply : replies) {
    if (!reply) {
      continue;
    }
    QObject::disconnect(reply, nullptr, this, nullptr);
    reply->abort();
  }
}

QNetworkAccessManager *WatchlistPoller::manager() {
  if (!m_manager) {
    m_manager = new QNetworkAccessManager(this);
    m_manager->setProxy(QNetworkProxy::NoProxy);
  }
  return m_manager;
}

QUrl WatchlistPoller::endpoint(const QString &path) const {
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

void WatchlistPoller::send(const QString &path, Done done) {
  if (m_stopped) {
    return;
  }
  QNetworkRequest request(endpoint(path));
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                       QNetworkRequest::AlwaysNetwork);
  QNetworkReply *reply = manager()->get(request);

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
            if (!m_stopped) {
              done(ok, body);
            }
          });
}

void WatchlistPoller::setApiRoot(const QUrl &baseUrl) {
  m_root = baseUrl;
}

void WatchlistPoller::pollPeers() {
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

void WatchlistPoller::pollHealth() {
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
  if (!callback || m_stopped) {
    if (callback) {
      callback(false, QString());
    }
    return;
  }
  const QString host = address.trimmed();
  const QString id = itemId.trimmed();
  if (host.isEmpty() || port <= 0 || id.isEmpty()) {
    callback(false, QString());
    return;
  }
  const QString urlString = QStringLiteral("http://%1:%2/api/items/%3")
                                .arg(host)
                                .arg(port)
                                .arg(QString::fromUtf8(QUrl::toPercentEncoding(id)));
  QNetworkRequest request{QUrl(urlString)};
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                       QNetworkRequest::AlwaysNetwork);
  QNetworkReply *reply = manager()->get(request);

  auto *timeout = new QTimer(reply);
  timeout->setSingleShot(true);
  connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
  timeout->start(kRequestTimeoutMs);

  connect(reply, &QNetworkReply::finished, this, [this, reply, timeout, id, callback]() {
    timeout->stop();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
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
    callback(found, folder);
  });
}

void WatchlistPoller::fetchPeerFolderNames(
    const QString &folderUrl, std::function<void(const QStringList &names)> callback) {
  if (!callback || m_stopped || folderUrl.trimmed().isEmpty()) {
    if (callback) {
      callback({});
    }
    return;
  }
  QNetworkRequest request{QUrl(folderUrl.trimmed())};
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                       QNetworkRequest::AlwaysNetwork);
  request.setRawHeader("Depth", "1");
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/xml"));
  QNetworkReply *reply = manager()->sendCustomRequest(
      request, "PROPFIND",
      QByteArrayLiteral("<?xml version=\"1.0\"?><propfind xmlns=\"DAV:\">"
                        "<prop><displayname/></prop></propfind>"));

  auto *timeout = new QTimer(reply);
  timeout->setSingleShot(true);
  connect(timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
  timeout->start(kRequestTimeoutMs);

  connect(reply, &QNetworkReply::finished, this, [this, reply, timeout, callback]() {
    timeout->stop();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
    const QByteArray body = ok ? reply->readAll() : QByteArray();
    reply->deleteLater();
    if (m_stopped) {
      return;
    }
    callback(ok ? RemotePlayback::namesFromDavMultistatus(body) : QStringList{});
  });
}
