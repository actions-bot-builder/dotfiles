#pragma once

#include "common-qt/api_error.h"
#include "common-qt/logging_network_access_manager.h"

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QUrl>
#include <QUrlQuery>

#include <functional>

namespace CommonUi {

/// Thin JSON-over-HTTP client with a base URL, default headers and a transfer
/// timeout. Failures are reported through a single ApiErrorInfo.
///
/// Callbacks are guarded by `context`: nothing fires after its destruction.
class RestClient : public QObject {
public:
  using JsonCallback = std::function<void(bool, const QJsonDocument &, const ApiErrorInfo &)>;
  using RequestConfigurator = std::function<void(QNetworkRequest &)>;

  explicit RestClient(QUrl baseUrl = {}, QObject *parent = nullptr);

  void setBaseUrl(QUrl baseUrl);
  void setDefaultHeaders(QHash<QByteArray, QByteArray> headers);
  void setTimeout(int timeoutMs);
  /// Label used by the request log, e.g. "OpenLibrary".
  void setNetworkLogSource(const QString &source);
  QNetworkAccessManager &networkAccessManager() { return m_network; }
  QUrl urlForPath(const QString &path, const QUrlQuery &query = {}) const;
  QNetworkReply *sendRawRequest(const QNetworkRequest &request, const QByteArray &method,
                                const QByteArray &body = {}, int timeoutMs = 0);

  void getJson(QObject *context, const QString &path, const QUrlQuery &query, JsonCallback callback,
               RequestConfigurator configureRequest = {});

  void postJson(QObject *context, const QString &path, const QByteArray &body,
                JsonCallback callback, RequestConfigurator configureRequest = {});
  void postJson(QObject *context, const QString &path, const QJsonObject &body,
                JsonCallback callback, RequestConfigurator configureRequest = {});

  /// POSTs a GraphQL document. Transport failures, non-2xx responses and the
  /// GraphQL HTTP-200 `{"errors": [...]}` envelope all report `success == false`.
  void postGraphql(QObject *context, const QString &path, const QString &query,
                   const QJsonObject &variables, JsonCallback callback,
                   RequestConfigurator configureRequest = {});

private:
  void sendJson(QObject *context, const QByteArray &method, const QString &path,
                const QUrlQuery &query, const QByteArray &body, JsonCallback callback,
                RequestConfigurator configureRequest);

  QUrl m_baseUrl;
  QHash<QByteArray, QByteArray> m_defaultHeaders;
  int m_timeoutMs = 15000;
  LoggingNetworkAccessManager m_network;
};

}