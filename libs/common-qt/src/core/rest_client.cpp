#include "common-qt/rest_client.h"

#include <common-qt/prelude.h>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace CommonUi {

namespace {

ApiErrorInfo buildError(QNetworkReply *reply, const QByteArray &payload,
                        const QJsonDocument &document, const QByteArray &method) {
  ApiErrorInfo error;

  const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  error.httpStatus = status;
  error.endpoint = reply->url().path();
  error.method = QString::fromLatin1(method);
  error.rawResponse = payload;

  if (document.isObject()) {
    const QJsonObject object = document.object();
    const QString code = object.value(QStringLiteral("code")).toVariant().toString();
    if (!code.isEmpty()) {
      error.errorCode = code;
    }
    QString message = object.value(QStringLiteral("message")).toString();
    if (message.isEmpty()) {
      message = object.value(QStringLiteral("error")).toString();
    }
    if (message.isEmpty()) {
      message = object.value(QStringLiteral("detail")).toString();
    }
    if (!message.isEmpty()) {
      error.message = message;
    }
  }
  if (error.errorCode.isEmpty() && reply->error() != QNetworkReply::NoError) {
    error.errorCode = QString::number(static_cast<int>(reply->error()));
  }

  if (document.isNull() && reply->error() == QNetworkReply::NoError) {
    error.errorCode = QStringLiteral("invalid_json");
    error.message = QStringLiteral("The response was not valid JSON");
  }
  if (error.message.isEmpty()) {
    error.message = reply->errorString();
  }
  return error;
}

}
RestClient::RestClient(QUrl baseUrl, QObject *parent)
    : QObject(parent), m_baseUrl(std::move(baseUrl)) {}

void RestClient::setBaseUrl(QUrl baseUrl) {
  m_baseUrl = std::move(baseUrl);
}

void RestClient::setDefaultHeaders(QHash<QByteArray, QByteArray> headers) {
  m_defaultHeaders = std::move(headers);
}

void RestClient::setTimeout(int timeoutMs) {
  m_timeoutMs = qMax(1, timeoutMs);
}

void RestClient::setNetworkLogSource(const QString &source) {
  m_network.setLogSource(source);
}

QUrl RestClient::urlForPath(const QString &path, const QUrlQuery &query) const {
  QUrl url = m_baseUrl;
  QString basePath = url.path();
  if (!basePath.endsWith('/')) {
    basePath.append('/');
  }
  QString relativePath = path;
  while (relativePath.startsWith('/')) {
    relativePath.remove(0, 1);
  }
  // Paths may arrive with percent-encoded segments; TolerantMode keeps those
  // encodings instead of escaping the percent sign a second time.
  url.setPath(basePath + relativePath, QUrl::TolerantMode);
  url.setQuery(query);
  return url;
}

QNetworkReply *RestClient::sendRawRequest(const QNetworkRequest &request, const QByteArray &method,
                                          const QByteArray &body, int timeoutMs) {
  QNetworkRequest configured = request;
  for (auto it = m_defaultHeaders.cbegin(); it != m_defaultHeaders.cend(); ++it) {
    if (!configured.hasRawHeader(it.key())) {
      configured.setRawHeader(it.key(), it.value());
    }
  }
  // A caller that set a timeout on the request (calendar sync waits up to two
  // minutes) keeps it: applying one here would silently truncate the request.
  if (configured.transferTimeout() <= 0) {
    configured.setTransferTimeout(timeoutMs > 0 ? timeoutMs : m_timeoutMs);
  }
  if (!body.isEmpty() && !configured.header(QNetworkRequest::ContentTypeHeader).isValid()) {
    configured.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  }
  return m_network.sendCustomRequest(configured, method, body);
}

void RestClient::getJson(QObject *context, const QString &path, const QUrlQuery &query,
                         JsonCallback callback, RequestConfigurator configureRequest) {
  sendJson(context, "GET", path, query, {}, std::move(callback), std::move(configureRequest));
}

void RestClient::postJson(QObject *context, const QString &path, const QByteArray &body,
                          JsonCallback callback, RequestConfigurator configureRequest) {
  sendJson(context, "POST", path, {}, body, std::move(callback), std::move(configureRequest));
}

void RestClient::postJson(QObject *context, const QString &path, const QJsonObject &body,
                          JsonCallback callback, RequestConfigurator configureRequest) {
  postJson(context, path, QJsonDocument(body).toJson(QJsonDocument::Compact), std::move(callback),
           std::move(configureRequest));
}

void RestClient::postGraphql(QObject *context, const QString &path, const QString &query,
                             const QJsonObject &variables, JsonCallback callback,
                             RequestConfigurator configureRequest) {
  QJsonObject body;
  body.insert(QStringLiteral("query"), query);
  body.insert(QStringLiteral("variables"), variables);

  postJson(
      context, path, body,
      [callback = std::move(callback)](bool success, const QJsonDocument &document,
                                       const ApiErrorInfo &error) {
        if (!callback) {
          return;
        }
        if (!success) {
          callback(false, document, error);
          return;
        }

        // GraphQL reports query-level problems in `errors` with HTTP 200.
        const QJsonValue errors = document.object().value(QStringLiteral("errors"));
        if (errors.isArray() && !errors.toArray().isEmpty()) {
          ApiErrorInfo graphqlError = error;
          graphqlError.httpStatus = 200;
          graphqlError.errorCode = QStringLiteral("graphql_error");
          graphqlError.rawResponse = document.toJson(QJsonDocument::Compact);
          for (const QJsonValue &entry : errors.toArray()) {
            const QString message = entry.toObject().value(QStringLiteral("message")).toString();
            if (!message.isEmpty()) {
              graphqlError.message = message;
              break;
            }
          }
          if (graphqlError.message.isEmpty()) {
            graphqlError.message = QStringLiteral("GraphQL request failed");
          }
          callback(false, document, graphqlError);
          return;
        }

        callback(true, document, error);
      },
      std::move(configureRequest));
}

void RestClient::sendJson(QObject *context, const QByteArray &method, const QString &path,
                          const QUrlQuery &query, const QByteArray &body, JsonCallback callback,
                          RequestConfigurator configureRequest) {
  if (!context) {
    return;
  }

  QNetworkRequest request(urlForPath(path, query));
  for (auto it = m_defaultHeaders.cbegin(); it != m_defaultHeaders.cend(); ++it) {
    request.setRawHeader(it.key(), it.value());
  }
  request.setTransferTimeout(m_timeoutMs);
  if (method != "GET") {
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  }
  if (configureRequest) {
    configureRequest(request);
  }

  QNetworkReply *reply = method == "GET" ? m_network.get(request) : m_network.post(request, body);
  const QPointer<QObject> contextGuard(context);
  connect(reply, &QNetworkReply::finished, this,
          [reply, contextGuard, method, callback = std::move(callback)]() mutable {
            const QByteArray payload = reply->readAll();
            const QJsonDocument document = QJsonDocument::fromJson(payload);
            const bool success = reply->error() == QNetworkReply::NoError && !document.isNull();

            ApiErrorInfo error;
            if (!success) {
              error = buildError(reply, payload, document, method);
            }

            reply->deleteLater();
            if (contextGuard && callback) {
              callback(success, document, error);
            }
          });
}

}