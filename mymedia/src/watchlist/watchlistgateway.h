#pragma once

#include <common-qt/api_error.h>

#include <QJsonDocument>
#include <QMap>
#include <common-qt/logging_network_access_manager.h>
#include <QNetworkReply>
#include <QObject>
#include <QString>
#include <QUrl>

namespace OpenAPI {
class OAIDefaultApi;
class OAIHttpRequestWorker;
}
using ApiErrorInfo = CommonUi::ApiErrorInfo;

/// Transport-level outcome of one generated-client call: revision header, and
/// "unreachable" versus "rejected".
struct ApiCallResult {
  int httpStatus = 0;
  QNetworkReply::NetworkError error = QNetworkReply::NoError;
  QString errorString;
  QByteArray body;
  QMap<QString, QString> headers;
  QJsonDocument json;
  bool jsonParseFailed = false;

  bool networkFailed() const { return error != QNetworkReply::NoError; }
  /// The generated client reports a non-JSON 2xx body as an empty success model.
  bool malformedJson() const;
  QJsonDocument parsedJson() const;
  bool failed() const { return networkFailed() || httpStatus >= 400 || malformedJson(); }
  QString header(const QString &name) const;

  static ApiCallResult fromWorker(OpenAPI::OAIHttpRequestWorker *worker);
};

/// Owns the network access manager and hands out configured OAIDefaultApi
/// instances. Every watchlist request goes through the generated client, so
/// paths, query encoding and payloads all come from openapi.yaml.
class WatchlistGateway : public QObject {
  Q_OBJECT
public:
  explicit WatchlistGateway(const QUrl &baseUrl, QObject *parent = nullptr);

  OpenAPI::OAIDefaultApi *makeApi(int timeoutMs);
  void setBaseUrl(const QUrl &baseUrl);
  QUrl baseUrl() const { return m_rootUrl; }

  /// Mutations also count as pending writes: shutdown waits for them, never for
  /// refresh GETs.
  void callStarted(const QString &operation);
  void callFinished(const QString &operation);
  void waitForPendingRequests(int timeoutMs);
  void waitForPendingWrites(int timeoutMs);
  int pendingWrites() const { return m_pendingWrites; }
  void reportFailure(const QString &operation, const ApiCallResult &result);
  /// The error a failed call describes; for callers that report inline instead
  /// of through requestFailed.
  static ApiErrorInfo describeFailure(const QString &operation, const ApiCallResult &result);

signals:
  void reachabilityChanged(bool serverOnline);
  void requestFailed(const ApiErrorInfo &error);

private:
  CommonUi::LoggingNetworkAccessManager m_manager;
  QUrl m_rootUrl;
  int m_pendingCalls = 0;
  int m_pendingWrites = 0;
};
