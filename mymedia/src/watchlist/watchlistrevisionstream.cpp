#include "watchlist/watchlistrevisionstream.h"

#include <common-qt/pending_network_tracker.h>

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkRequest>

WatchlistRevisionStream::WatchlistRevisionStream(const QUrl &streamUrl, QObject *parent)
    : QObject(parent), m_streamUrl(streamUrl) {
  m_network.setLogSource(QStringLiteral("watchlist events"));
  m_network.setProxy(QNetworkProxy::NoProxy);
  CommonUi::PendingNetworkTracker::instance().registerManager(&m_network);
  m_reconnectTimer.setSingleShot(true);
  connect(&m_reconnectTimer, &QTimer::timeout, this, &WatchlistRevisionStream::connectToStream);
}

void WatchlistRevisionStream::setStreamUrl(const QUrl &streamUrl) {
  if (m_streamUrl == streamUrl) {
    return;
  }
  const bool restart = m_running;
  if (restart) {
    stop();
  } else {
    m_reconnectTimer.stop();
  }
  m_streamUrl = streamUrl;
  if (restart) {
    start();
  }
}

void WatchlistRevisionStream::start() {
  if (m_running) {
    return;
  }
  m_running = true;
  connectToStream();
}

void WatchlistRevisionStream::stop() {
  m_running = false;
  m_reconnectTimer.stop();
  QNetworkReply *reply = m_reply;
  m_reply = nullptr;
  m_buffer.clear();
  m_eventData.clear();
  if (reply) {
    reply->abort();
    reply->deleteLater();
  }
  emit connectionStatusChanged(false);
}

void WatchlistRevisionStream::connectToStream() {
  if (!m_running || m_reply) {
    return;
  }
  m_buffer.clear();
  m_eventData.clear();
  QNetworkRequest request(m_streamUrl);
  request.setRawHeader("Accept", "text/event-stream");
  request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
  request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
  m_reply = m_network.get(request);
  QNetworkReply *const reply = m_reply;
  connect(reply, &QNetworkReply::readyRead, this, [this, reply]() { consumeBuffer(reply); });
  connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply]() {
    if (m_reply == reply &&
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
      m_retryBackoffMs = 1000;
      emit connectionStatusChanged(true);
    }
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply]() {
    reply->deleteLater();
    if (m_reply != reply) {
      return;
    }
    m_reply = nullptr;
    emit connectionStatusChanged(false);
    scheduleReconnect();
  });
}

void WatchlistRevisionStream::consumeBuffer(QNetworkReply *reply) {
  if (!reply || m_reply != reply) {
    return;
  }
  m_buffer.append(reply->readAll());
  while (true) {
    const qsizetype newline = m_buffer.indexOf('\n');
    if (newline < 0) {
      return;
    }
    QByteArray line = m_buffer.left(newline);
    m_buffer.remove(0, newline + 1);
    if (line.endsWith('\r')) {
      line.chop(1);
    }
    if (line.isEmpty()) {
      const QJsonDocument document = QJsonDocument::fromJson(m_eventData);
      if (document.isObject()) {
        const QString revision = document.object().value("revision").toString();
        if (!revision.isEmpty()) {
          emit revisionChanged(revision);
        }
      }
      m_eventData.clear();
    } else if (line.startsWith("data:")) {
      QByteArray value = line.mid(5);
      if (value.startsWith(' ')) {
        value.remove(0, 1);
      }
      if (!m_eventData.isEmpty()) {
        m_eventData.append('\n');
      }
      m_eventData.append(value);
    }
  }
}

void WatchlistRevisionStream::scheduleReconnect() {
  if (!m_running || m_reconnectTimer.isActive()) {
    return;
  }
  m_reconnectTimer.start(m_retryBackoffMs);
  m_retryBackoffMs = qMin(m_retryBackoffMs * 2, 30000);
}
