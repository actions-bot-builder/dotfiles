#pragma once

#include "gen/watchlistapiclient.h"

#include <common-qt/api_error.h>
#include <common-qt/rest_client.h>

#include <QJsonDocument>
#include <QMap>
#include <QNetworkReply>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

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
  /// A 2xx response whose body was not valid JSON.
  bool malformedJson() const;
  QJsonDocument parsedJson() const;
  bool failed() const { return networkFailed() || httpStatus >= 400 || malformedJson(); }
  QString header(const QString &name) const;

  static ApiCallResult fromReply(QNetworkReply *reply);
};

/// Owns the network access managers that carry every watchlist request. Paths,
/// query encoding and JSON bodies come from the generated WatchlistApi requests.
class WatchlistGateway : public QObject {
  Q_OBJECT
public:
  explicit WatchlistGateway(const QUrl &baseUrl, QObject *parent = nullptr);

  void setBaseUrl(const QUrl &baseUrl);
  QUrl baseUrl() const { return m_rootUrl; }

  /// Starts one generated request. WatchlistApiCall wraps the lifecycle; direct
  /// callers are responsible for matching callFinished.
  void send(const WatchlistApi::Request &request, int timeoutMs, bool interactive,
            std::function<void(const ApiCallResult &)> done);

  /// Non-GET requests count as pending writes: shutdown waits for them, never
  /// for refresh GETs. Long-running maintenance is excluded so shutdown does
  /// not wait on an administrative sweep.
  void callStarted(const WatchlistApi::Request &request);
  void callFinished(const WatchlistApi::Request &request);
  void callStarted(const QString &operation, const QString &method);
  void callFinished(const QString &operation, const QString &method);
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
  QUrl m_rootUrl;
  CommonUi::RestClient m_client;
  /// Interactive reads (SeriesGraph, airing) run beside the item list and
  /// poster downloads instead of queueing behind the manager's connection cap.
  CommonUi::RestClient m_interactiveClient;
  int m_pendingCalls = 0;
  int m_pendingWrites = 0;
};
