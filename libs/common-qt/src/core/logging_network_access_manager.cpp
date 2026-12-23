#include "common-qt/logging_network_access_manager.h"

#include <common-qt/prelude.h>
#include <QLoggingCategory>
#include <QNetworkReply>


namespace CommonUi {

Q_LOGGING_CATEGORY(lcNetwork, "commonui.network")

namespace {

QString methodName(QNetworkAccessManager::Operation op) {
  switch (op) {
  case QNetworkAccessManager::HeadOperation:
    return QStringLiteral("HEAD");
  case QNetworkAccessManager::GetOperation:
    return QStringLiteral("GET");
  case QNetworkAccessManager::PutOperation:
    return QStringLiteral("PUT");
  case QNetworkAccessManager::PostOperation:
    return QStringLiteral("POST");
  case QNetworkAccessManager::DeleteOperation:
    return QStringLiteral("DELETE");
  case QNetworkAccessManager::CustomOperation:
    return QStringLiteral("CUSTOM");
  case QNetworkAccessManager::UnknownOperation:
    break;
  }
  return QStringLiteral("REQUEST");
}

/// Query parameters that carry credentials, so the value never reaches a log.
bool isSecretParameter(const QString &name) {
  static const QStringList hints = {QStringLiteral("key"),       QStringLiteral("token"),
                                    QStringLiteral("secret"),    QStringLiteral("password"),
                                    QStringLiteral("passwd"),    QStringLiteral("auth"),
                                    QStringLiteral("signature"), QStringLiteral("credential")};
  const QString lower = name.toLower();
  for (const QString &hint : hints) {
    if (lower.contains(hint)) {
      return true;
    }
  }
  return false;
}

}
LoggingNetworkAccessManager::LoggingNetworkAccessManager(QObject *parent)
    : QNetworkAccessManager(parent) {}

void LoggingNetworkAccessManager::setLogSource(const QString &source) {
  const QString trimmed = source.trimmed();
  if (!trimmed.isEmpty()) {
    m_source = trimmed;
  }
}

QUrl LoggingNetworkAccessManager::redactedUrl(const QUrl &url) {
  QUrl redacted = url;
  if (!redacted.userName().isEmpty() || !redacted.password().isEmpty()) {
    redacted.setUserName(redacted.userName().isEmpty() ? QString() : QStringLiteral("REDACTED"));
    redacted.setPassword(redacted.password().isEmpty() ? QString() : QStringLiteral("REDACTED"));
  }
  if (!redacted.hasQuery()) {
    return redacted;
  }
  QUrlQuery query(redacted);
  QUrlQuery safe;
  const auto items = query.queryItems(QUrl::FullyDecoded);
  for (const auto &item : items) {
    safe.addQueryItem(item.first,
                      isSecretParameter(item.first) ? QStringLiteral("REDACTED") : item.second);
  }
  redacted.setQuery(safe);
  return redacted;
}

QString LoggingNetworkAccessManager::describeFailure(QNetworkReply *reply) {
  if (!reply) {
    return QString();
  }
  const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  const QString error = reply->errorString();
  if (status > 0) {
    return QStringLiteral("%1 (HTTP %2)").arg(error).arg(status);
  }
  return error;
}

QNetworkReply *LoggingNetworkAccessManager::createRequest(Operation op,
                                                          const QNetworkRequest &request,
                                                          QIODevice *outgoingData) {
  QNetworkReply *reply = QNetworkAccessManager::createRequest(op, request, outgoingData);
  if (!reply) {
    return reply;
  }

  const QString source = m_source;
  const QString method = methodName(op);
  const QString url = redactedUrl(request.url()).toString();

  QElapsedTimer elapsed;
  elapsed.start();
  auto received = std::make_shared<qint64>(0);

  qCDebug(lcNetwork).noquote() << QStringLiteral("[net] %1 %2 %3").arg(source, method, url);

  QObject::connect(reply, &QNetworkReply::downloadProgress, reply,
                   [received](qint64 bytesReceived, qint64) { *received = bytesReceived; });
  QObject::connect(
      reply, &QNetworkReply::finished, reply, [reply, source, method, url, elapsed, received]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const qint64 millis = elapsed.elapsed();
        if (reply->error() != QNetworkReply::NoError) {
          qCDebug(lcNetwork).noquote()
              << QStringLiteral("[net] %1 %2 %3 FAILED: %4 (%5 B, %6 ms)")
                     .arg(source, method, url, describeFailure(reply))
                     .arg(*received)
                     .arg(millis);
          return;
        }
        qCDebug(lcNetwork).noquote()
            << QStringLiteral("[net] %1 %2 %3 -> HTTP %4 (%5 B, %6 ms)")
                   .arg(source, method, url)
                   .arg(status > 0 ? QString::number(status) : QStringLiteral("no status"))
                   .arg(*received)
                   .arg(millis);
      });

  return reply;
}

}
