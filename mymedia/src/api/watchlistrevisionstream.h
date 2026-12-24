#pragma once

#include <common-qt/logging_network_access_manager.h>

#include <QByteArray>
#include <QNetworkReply>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

// Server-sent event stream of watchlist revisions.

class WatchlistRevisionStream : public QObject {
  Q_OBJECT
public:
  explicit WatchlistRevisionStream(const QUrl &streamUrl, QObject *parent = nullptr);

  void setStreamUrl(const QUrl &streamUrl);
  void start();
  void stop();
  bool isRunning() const { return m_running; }

signals:
  void revisionChanged(const QString &revision);
  void connectionStatusChanged(bool connected);

private:
  void connectToStream();
  void consumeBuffer(QNetworkReply *reply);
  void scheduleReconnect();

  QUrl m_streamUrl;
  CommonUi::LoggingNetworkAccessManager m_network;
  QNetworkReply *m_reply = nullptr;
  QByteArray m_buffer;
  QByteArray m_eventData;
  QTimer m_reconnectTimer;
  int m_retryBackoffMs = 1000;
  bool m_running = false;
};
