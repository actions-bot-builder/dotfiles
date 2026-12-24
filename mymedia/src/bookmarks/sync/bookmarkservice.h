#pragma once

#include "core/config.h"
#include "bookmarks/sync/bookmarkbridgeclient.h"
#include "bookmarks/sync/bookmarkoutbox.h"

#include <QObject>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include <optional>

/// Application-owned bookmark state and mutation service shared by the
/// Bookmarks tab and Watchlist import.
class BookmarkService : public QObject {
  Q_OBJECT
public:
  explicit BookmarkService(const Config &config, QObject *parent = nullptr);
  BookmarkService(const Config &config, QString outboxPath, QString profileBindingPath,
                  QObject *parent = nullptr);

  struct EventSummary {
    int pending = 0;
    int waitingForProfile = 0;
    int unresolved = 0;
    int remote = 0;
  };

  void start();
  const QList<CommonUi::BookmarkItem> &bookmarks() const;
  QList<CommonUi::BookmarkItem> displayedBookmarks() const;
  const QList<BookmarkOutbox::Entry> &operations() const { return m_outbox.entries(); }
  QString localNodeId() const { return m_outbox.nodeId(); }
  QString profileId() const;
  quint64 snapshotRevision() const { return m_snapshotRevision; }
  quint64 sessionId() const;
  bool isDaemonConnected() const;
  bool isBrowserConnected() const;
  bool hasAuthoritativeSnapshot() const { return m_hasAuthoritativeSnapshot; }
  bool isOfflineJsonSnapshot() const { return m_offlineJsonSnapshot; }
  bool outboxUsable() const { return m_outbox.isUsable(); }
  QString outboxError() const { return m_outbox.lastError(); }
  QString statusText() const;
  EventSummary eventSummary() const;
  std::optional<BookmarkBridge::Status> operationStatus(const QString &operationId) const;

  /// Service snapshot when available, otherwise the legacy offline JSON file.
  static QList<CommonUi::BookmarkItem> displayedOrOfflineBookmarks(
      const BookmarkService *service, const QString &offlinePath);
  /// Whether a bookmark carries the verified Chrome identity needed to queue a
  /// deletion safely.
  static bool canDelete(const CommonUi::BookmarkItem &entry);

  QString enqueueCreate(const QString &url, const QString &title, QString *error = nullptr);
  QString enqueueDelete(const CommonUi::BookmarkItem &bookmark, QString *error = nullptr);
  int enqueueDeleteMany(const QList<CommonUi::BookmarkItem> &bookmarks, int *skipped = nullptr,
                        QString *error = nullptr);
  bool cancelUnsent(const QString &operationId, QString *error = nullptr);
  bool retry(const QString &operationId, QString *error = nullptr);
  bool dismissUnresolved(const QString &operationId, QString *error = nullptr);

signals:
  void stateChanged();
  void bookmarksChanged();
  void operationsChanged();
  void serviceError(const QString &message);

private slots:
  void onBridgeSnapshot();
  void onBridgeConnectionChanged();
  void onBatchResult(const BookmarkBridgeBatchResult &result);
  void flushOutbox();
  void onRequestTimeout();
  void pollBookmarkJournal();

private:
  struct ActiveRequest {
    QString requestId;
    QString profileId;
    quint64 sessionId = 0;
    QSet<QString> expectedOperationIds;
    QSet<QString> receivedOperationIds;
    qint64 startedAtMs = 0;
  };

  void loadProfileBinding();
  bool saveProfileBinding(const QString &profileId, QString *error = nullptr);
  void loadOfflineFallback();
  void scheduleFlush();
  void recoverActiveRequest(const QString &reason);
  void reconcileCurrentSnapshot();
  void pruneRecoverableRequests();

  Config m_config;
  QString m_profileBindingPath;
  BookmarkBridgeClient *m_bridge = nullptr;
  BookmarkOutbox m_outbox;
  /// Legacy file fallback only; the live snapshot is owned by m_bridge.
  QList<CommonUi::BookmarkItem> m_offlineBookmarks;
  QString m_lastKnownProfileId;
  QString m_currentSnapshotProfileId;
  QString m_profileBindingError;
  QString m_activeProfileId;
  QString m_activeRequestId;
  quint64 m_activeSessionId = 0;
  QSet<QString> m_activeOperationIds;
  QHash<QString, ActiveRequest> m_recoverableRequests;
  quint64 m_snapshotRevision = 0;
  quint64 m_lastRetrySessionId = 0;
  QString m_lastRetryProfileId;
  bool m_hasAuthoritativeSnapshot = false;
  bool m_offlineJsonSnapshot = false;
  bool m_started = false;

  QTimer *m_flushTimer = nullptr;
  QTimer *m_responseTimer = nullptr;
  QTimer *m_journalPollTimer = nullptr;
  QString m_lastJournalError;
};
