#include "watchlist/watchlistgateway.h"

#include <common-qt/logging_network_access_manager.h>
#include <common-qt/pending_network_tracker.h>
#include <common-qt/prelude.h>

#include <QJsonParseError>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QPointer>
#include <QSet>

namespace {

QUrl serverRoot(const QUrl &baseUrl) {
  // Config points at the API root (.../api); generated paths carry that prefix.
  QUrl serverUrl = baseUrl;
  QString path = serverUrl.path();
  while (path.length() > 1 && path.endsWith('/')) {
    path.chop(1);
  }
  if (path.endsWith(QStringLiteral("/api"))) {
    path.chop(4);
  }
  serverUrl.setPath(path);
  return serverUrl;
}

/// Every generated non-GET request changes server state. `runMaintenance` is
/// an administrative sweep whose duration is unrelated to shutdown safety.
bool isWriteRequest(const QString &operation, const QString &method) {
  return method.compare(QStringLiteral("GET"), Qt::CaseInsensitive) != 0 &&
         operation != QStringLiteral("runMaintenance");
}

ApiCallResult blockedWriteResult(const QString &reason) {
  ApiCallResult result;
  result.error = QNetworkReply::OperationCanceledError;
  result.localWriteBlocked = true;
  result.errorString = reason.isEmpty()
                           ? QStringLiteral("Write blocked until MyMedia is updated.")
                           : reason;
  return result;
}

} // namespace

bool ApiCallResult::malformedJson() const {
  if (jsonParseFailed) {
    return true;
  }
  if (!json.isNull()) {
    return false;
  }
  const QByteArray trimmed = body.trimmed();
  if (trimmed.isEmpty()) {
    return false;
  }
  QJsonParseError error{};
  QJsonDocument::fromJson(trimmed, &error);
  return error.error != QJsonParseError::NoError;
}

QJsonDocument ApiCallResult::parsedJson() const {
  if (!json.isNull() || jsonParseFailed) {
    return json;
  }
  const QByteArray trimmed = body.trimmed();
  if (trimmed.isEmpty()) {
    return {};
  }
  QJsonParseError error{};
  const QJsonDocument parsed = QJsonDocument::fromJson(trimmed, &error);
  return error.error == QJsonParseError::NoError ? parsed : QJsonDocument();
}

QString ApiCallResult::header(const QString &name) const {
  for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
    if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
      return it.value();
    }
  }
  return {};
}

ApiCallResult ApiCallResult::fromReply(QNetworkReply *reply) {
  ApiCallResult result;
  bool statusOk = false;
  const int status =
      reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(&statusOk);
  result.httpStatus = statusOk ? status : 0;
  result.error = reply->error();
  result.errorString = reply->errorString();
  result.body = reply->readAll();
  for (const auto &pair : reply->rawHeaderPairs()) {
    result.headers.insert(QString::fromLatin1(pair.first), QString::fromUtf8(pair.second));
  }
  const QByteArray trimmed = result.body.trimmed();
  if (!trimmed.isEmpty()) {
    QJsonParseError parseError{};
    result.json = QJsonDocument::fromJson(trimmed, &parseError);
    result.jsonParseFailed = parseError.error != QJsonParseError::NoError;
  }
  // A 2xx non-JSON body must fail instead of parsing as empty models.
  if (result.httpStatus >= 200 && result.httpStatus < 300 &&
      result.error == QNetworkReply::NoError) {
    if (result.jsonParseFailed) {
      result.error = QNetworkReply::UnknownContentError;
      result.errorString = QStringLiteral("Malformed JSON response");
    } else {
      // Callers of a successful call read parsedJson(); keeping the raw bytes
      // as well would double the transient memory of large list responses.
      // Replacing the array (instead of clear()) releases its capacity too.
      result.body = QByteArray();
    }
  }
  return result;
}

WatchlistGateway::WatchlistGateway(const QUrl &baseUrl, QObject *parent)
    : QObject(parent), m_rootUrl(baseUrl), m_client(serverRoot(baseUrl), this),
      m_interactiveClient(serverRoot(baseUrl), this) {
  for (CommonUi::RestClient *client : {&m_client, &m_interactiveClient}) {
    client->setTimeout(5000);
    client->setNetworkLogSource(QStringLiteral("watchlist daemon"));
    client->networkAccessManager().setProxy(QNetworkProxy::NoProxy);
    CommonUi::PendingNetworkTracker::instance().registerManager(
        &client->networkAccessManager());
  }
  qRegisterMetaType<ApiErrorInfo>();
}

void WatchlistGateway::setBaseUrl(const QUrl &baseUrl) {
  m_rootUrl = baseUrl;
  m_client.setBaseUrl(serverRoot(baseUrl));
  m_interactiveClient.setBaseUrl(serverRoot(baseUrl));
}

void WatchlistGateway::setContractRevision(const QString &revision) {
  m_contractRevision = revision.trimmed();
}

void WatchlistGateway::setWriteGate(WriteGate gate, const QString &blockedReason) {
  m_writeGate = gate;
  m_writeBlockedReason = blockedReason;
  if (gate == WriteGate::Deferred || m_deferredWrites.isEmpty()) {
    return;
  }
  QList<DeferredWrite> pending = std::move(m_deferredWrites);
  m_deferredWrites.clear();
  if (gate == WriteGate::Blocked) {
    // Entering Blocked must never replay held writes to the outdated server.
    // Settle them locally so callers keep the durable outbox entry.
    const ApiCallResult result = blockedWriteResult(m_writeBlockedReason);
    const QPointer<WatchlistGateway> gatewayGuard(this);
    for (const DeferredWrite &entry : pending) {
      if (!gatewayGuard) {
        return;
      }
      // Match the start/finish accounting that a normally sent request uses;
      // WatchlistApiCall calls callFinished from the callback below.
      callStarted(entry.request);
      if (entry.done) {
        entry.done(result);
      } else {
        callFinished(entry.request);
      }
    }
    return;
  }
  const QPointer<WatchlistGateway> gatewayGuard(this);
  for (DeferredWrite &entry : pending) {
    if (!gatewayGuard) {
      return;
    }
    send(entry.request, entry.timeoutMs, entry.interactive, std::move(entry.done));
  }
}

void WatchlistGateway::send(const WatchlistApi::Request &request, int timeoutMs,
                            bool interactive,
                            std::function<void(const ApiCallResult &)> done) {
  const bool isWrite =
      QString::fromLatin1(request.method).compare(QStringLiteral("GET"), Qt::CaseInsensitive) != 0;
  if (isWrite && m_writeGate == WriteGate::Deferred) {
    m_deferredWrites.append(DeferredWrite{request, timeoutMs, interactive, std::move(done)});
    return;
  }
  callStarted(request);
  if (isWrite && m_writeGate == WriteGate::Blocked) {
    if (done) {
      done(blockedWriteResult(m_writeBlockedReason));
    }
    return;
  }
  CommonUi::RestClient &client = interactive ? m_interactiveClient : m_client;
  QNetworkRequest networkRequest(client.urlForPath(request.path, request.query));
  if (!m_contractRevision.isEmpty() && m_contractRevision != QLatin1String("unknown")) {
    networkRequest.setRawHeader("X-Contract-Revision", m_contractRevision.toUtf8());
  }
  if (!request.body.isEmpty()) {
    networkRequest.setHeader(QNetworkRequest::ContentTypeHeader,
                             QStringLiteral("application/json"));
  }
  QNetworkReply *reply =
      client.sendRawRequest(networkRequest, request.method, request.body, timeoutMs);
  const QPointer<WatchlistGateway> gatewayGuard(this);
  connect(reply, &QNetworkReply::finished, this,
          [gatewayGuard, reply, done = std::move(done)]() {
            const ApiCallResult result = ApiCallResult::fromReply(reply);
            reply->deleteLater();
            if (gatewayGuard && done) {
              done(result);
            }
          });
}

void WatchlistGateway::callStarted(const WatchlistApi::Request &request) {
  callStarted(request.operation, request.method);
}

void WatchlistGateway::callFinished(const WatchlistApi::Request &request) {
  callFinished(request.operation, request.method);
}

void WatchlistGateway::callStarted(const QString &operation, const QString &method) {
  ++m_pendingCalls;
  if (isWriteRequest(operation, method)) {
    ++m_pendingWrites;
  }
}

void WatchlistGateway::callFinished(const QString &operation, const QString &method) {
  --m_pendingCalls;
  if (isWriteRequest(operation, method) && m_pendingWrites > 0) {
    --m_pendingWrites;
  }
}

void WatchlistGateway::waitForPendingRequests(int timeoutMs) {
  if (m_pendingCalls <= 0 || timeoutMs <= 0) {
    return;
  }
  QEventLoop loop;
  QTimer timeout;
  QTimer poll;
  timeout.setSingleShot(true);
  connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  connect(&poll, &QTimer::timeout, &loop, [this, &loop]() {
    if (m_pendingCalls <= 0) {
      loop.quit();
    }
  });
  timeout.start(timeoutMs);
  poll.start(5);
  while (m_pendingCalls > 0 && timeout.isActive()) {
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  }
}

void WatchlistGateway::waitForPendingWrites(int timeoutMs) {
  if (m_pendingWrites <= 0 || timeoutMs <= 0) {
    return;
  }
  // Only the write counter is polled: a GET that is still in flight must not
  // hold up shutdown, and its reply is dropped with the window anyway.
  QEventLoop loop;
  QTimer timeout;
  QTimer poll;
  timeout.setSingleShot(true);
  connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  connect(&poll, &QTimer::timeout, &loop, [this, &loop]() {
    if (m_pendingWrites <= 0) {
      loop.quit();
    }
  });
  timeout.start(timeoutMs);
  poll.start(5);
  while (m_pendingWrites > 0 && timeout.isActive()) {
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  }
}

ApiErrorInfo WatchlistGateway::describeFailure(const QString &operation,
                                               const ApiCallResult &result) {
  // IssueLog retains every failure entry, so cap the diagnostic body; a huge
  // response must not stay pinned in RAM for the lifetime of the window.
  static constexpr qsizetype kMaxRawResponseBytes = 16 * 1024;
  ApiErrorInfo error;
  error.httpStatus = result.httpStatus;
  error.endpoint = operation;
  error.rawResponse = result.body.left(kMaxRawResponseBytes);
  const QJsonDocument document = result.parsedJson();
  if (document.isObject()) {
    const QJsonObject object = document.object();
    error.errorCode = object.value(QStringLiteral("code")).toString();
    error.message = object.value(QStringLiteral("message")).toString();
  }
  if (error.message.isEmpty()) {
    error.message = result.errorString;
  }
  return error;
}

void WatchlistGateway::reportFailure(const QString &operation, const ApiCallResult &result) {
  emit requestFailed(describeFailure(operation, result));
}
