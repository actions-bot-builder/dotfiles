#pragma once

#include "bookmarks/sync/bookmarkoperation.h"

#include <QList>
#include <QObject>
#include <QString>

class QLocalSocket;
class QTimer;

struct BookmarkBridgeBatchResult {
  QString requestId;
  QString profileId;
  quint64 sessionId = 0;
  QList<BookmarkBridge::Result> results;
};

/// Thin client for the bookmark half of the `watchers media` Unix socket.
///
/// The extension owns Chrome access; this class only reads the last tree and
/// forwards already-persisted operations. It deliberately does not fall back to
/// writing Chrome's Bookmarks JSON.
class BookmarkBridgeClient : public QObject {
  Q_OBJECT
public:
  explicit BookmarkBridgeClient(QObject *parent = nullptr);
  ~BookmarkBridgeClient() override;

  void start();
  bool isDaemonConnected() const { return m_daemonConnected; }
  bool isBrowserConnected() const { return m_browserConnected; }
  bool hasAuthoritativeSnapshot() const { return m_hasSnapshot; }
  QString profileId() const { return m_profileId; }
  quint64 snapshotRevision() const { return m_snapshotRevision; }
  quint64 sessionId() const { return m_sessionId; }
  const QList<CommonUi::BookmarkItem> &bookmarks() const { return m_bookmarks; }

  /// Returns the request id, or an empty string when the daemon is offline.
  QString apply(const QString &profileId, quint64 sessionId,
                const QList<BookmarkBridge::Operation> &operations);

signals:
  void connectionChanged();
  void snapshotChanged();
  void resultsReady(const BookmarkBridgeBatchResult &result);

private slots:
  void tryConnect();
  void onConnected();
  void onDisconnected();
  void onReadyRead();

private:
  void handleMessage(const QByteArray &line);
  static QString socketPath();

  QLocalSocket *m_socket = nullptr;
  QTimer *m_reconnectTimer = nullptr;
  QByteArray m_readBuffer;
  QList<CommonUi::BookmarkItem> m_bookmarks;
  QString m_profileId;
  quint64 m_snapshotRevision = 0;
  quint64 m_sessionId = 0;
  bool m_daemonConnected = false;
  bool m_browserConnected = false;
  bool m_hasSnapshot = false;
};
