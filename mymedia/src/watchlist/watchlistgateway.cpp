#include "watchlist/watchlistgateway.h"
#include <common-qt/pending_network_tracker.h>

#include "OAIDefaultApi.h"
#include "OAIHttpRequest.h"

#include <common-qt/prelude.h>
#include <QJsonParseError>
#include <QNetworkProxy>
#include <QSet>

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

ApiCallResult ApiCallResult::fromWorker(OpenAPI::OAIHttpRequestWorker *worker) {
  ApiCallResult result;
  result.httpStatus = worker->getHttpResponseCode();
  result.error = worker->error_type;
  result.errorString = worker->error_str;
  result.body = worker->response;
  result.headers = worker->getResponseHeaders();
  const QByteArray trimmed = result.body.trimmed();
  if (!trimmed.isEmpty()) {
    QJsonParseError parseError{};
    result.json = QJsonDocument::fromJson(trimmed, &parseError);
    result.jsonParseFailed = parseError.error != QJsonParseError::NoError;
  }
  // A 2xx non-JSON body must fail instead of parsing as empty models.
  if (result.httpStatus >= 200 && result.httpStatus < 300 &&
      result.error == QNetworkReply::NoError && result.jsonParseFailed) {
    result.error = QNetworkReply::UnknownContentError;
    result.errorString = QStringLiteral("Malformed JSON response");
  }
  return result;
}

WatchlistGateway::WatchlistGateway(const QUrl &baseUrl, QObject *parent)
    : QObject(parent), m_rootUrl(baseUrl) {
  m_manager.setProxy(QNetworkProxy::NoProxy);
  m_manager.setLogSource(QStringLiteral("watchlist daemon"));
  CommonUi::PendingNetworkTracker::instance().registerManager(&m_manager);
  qRegisterMetaType<ApiErrorInfo>();
}

void WatchlistGateway::setBaseUrl(const QUrl &baseUrl) {
  m_rootUrl = baseUrl;
}

OpenAPI::OAIDefaultApi *WatchlistGateway::makeApi(int timeoutMs) {
  auto *api = new OpenAPI::OAIDefaultApi(timeoutMs);
  api->setParent(this);
  api->setNetworkAccessManager(&m_manager);

  // Config points at the API root (.../api); generated paths carry that prefix.
  QUrl serverUrl = m_rootUrl;
  QString path = serverUrl.path();
  while (path.length() > 1 && path.endsWith('/')) {
    path.chop(1);
  }
  if (path.endsWith(QStringLiteral("/api"))) {
    path.chop(4);
  }
  serverUrl.setPath(path);
  api->setNewServerForAllOperations(serverUrl);
  return api;
}

namespace {

/// Operations that change server state: shutdown waits for these.
bool isMutation(const QString &operation) {
  static const QSet<QString> mutations = {
      QStringLiteral("addIgnored"),         QStringLiteral("removeIgnored"),
      QStringLiteral("setCustomOrder"),     QStringLiteral("setLANServing"),
      QStringLiteral("createItem"),         QStringLiteral("deleteItem"),
      QStringLiteral("restoreItem"),         QStringLiteral("setProgress"),
      QStringLiteral("clearProgress"),       QStringLiteral("setBacklog"),
      QStringLiteral("fullyIgnoreItem"),     QStringLiteral("checkAnimeWatchOrders"),
      QStringLiteral("patchItem"),          QStringLiteral("batchUpdateShows"),
      QStringLiteral("patchWatchOrder"),     QStringLiteral("setWatchOrderEntryWatched"),
      QStringLiteral("refreshItemMetadata"), QStringLiteral("syncCalendar"),
  };
  return mutations.contains(operation);
}

}
void WatchlistGateway::callStarted(const QString &operation) {
  ++m_pendingCalls;
  if (isMutation(operation)) {
    ++m_pendingWrites;
  }
}

void WatchlistGateway::callFinished(const QString &operation) {
  --m_pendingCalls;
  if (isMutation(operation) && m_pendingWrites > 0) {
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
  ApiErrorInfo error;
  error.httpStatus = result.httpStatus;
  error.endpoint = operation;
  error.rawResponse = result.body;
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