#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QString>
#include <QUrl>

class QIODevice;
class QNetworkReply;

namespace CommonUi {

/// QNetworkAccessManager that logs request and response details through the
/// `commonui.network` debug category when enabled.
class LoggingNetworkAccessManager : public QNetworkAccessManager {
public:
  explicit LoggingNetworkAccessManager(QObject *parent = nullptr);

  /// Prefix for the log lines, e.g. "OpenLibrary".
  void setLogSource(const QString &source);
  QString logSource() const { return m_source; }

  /// Last request/reply summary, for the UI.
  static QString describeFailure(QNetworkReply *reply);

  /// Strips credentials (`key`, `token`, ... and URL user info) from a URL.
  static QUrl redactedUrl(const QUrl &url);

protected:
  QNetworkReply *createRequest(Operation op, const QNetworkRequest &request,
                               QIODevice *outgoingData) override;

private:
  QString m_source = QStringLiteral("http");
};

}
