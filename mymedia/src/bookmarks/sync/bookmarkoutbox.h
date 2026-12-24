#pragma once

#include "bookmarks/sync/bookmarkoperation.h"

#include <QList>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>

/// Materialized view of the shared bookmark event journal. Events are stored
/// by origin machine; only this machine's events are eligible for execution.
class BookmarkOutbox {
public:
  struct Entry {
    QString originNodeId;
    BookmarkBridge::Operation operation;
    BookmarkBridge::Status status = BookmarkBridge::Status::Pending;
    QString error;
    qint64 queuedAtMs = 0;
    qint64 completedAtMs = 0;
    quint64 resultSnapshotRevision = 0;
    bool snapshotReconciled = false;
    std::optional<CommonUi::BookmarkItem> resultBookmark;
    QJsonObject futureFields;
    QJsonObject resultBookmarkFutureFields;
  };

  BookmarkOutbox();
  explicit BookmarkOutbox(QString legacyPath);
  BookmarkOutbox(QString legacyPath, QString journalDirectory, QString nodeId);

  bool reload(bool *changed = nullptr);
  const QList<Entry> &entries() const { return m_entries; }
  QString nodeId() const { return m_nodeId; }
  bool isLocalEntry(const Entry &entry) const { return entry.originNodeId == m_nodeId; }
  bool isUsable() const { return m_usable; }
  QString lastError() const { return m_lastError; }
  QString path() const { return m_path; }
  bool hasPending() const;
  QList<BookmarkBridge::Operation> pendingBatch(const QString &profileId,
                                                int limit = 100) const;
  QList<Entry> unconfirmedCreates(const QString &profileId = {}) const;
  QStringList pendingDeleteIds(const QString &profileId = {}) const;
  QStringList hiddenDeleteIds(const QString &profileId = {}) const;
  QList<BookmarkBridge::Operation> hiddenDeleteOperations(const QString &profileId) const;

  bool enqueue(const QList<BookmarkBridge::Operation> &operations, QString *error = nullptr);
  bool markApplying(const QStringList &operationIds, QString *error = nullptr);
  bool markUnanswered(const QStringList &operationIds, const QString &error,
                      QString *saveError = nullptr);
  bool retry(const QString &operationId, QString *error = nullptr);
  bool resumeRetryableFailures(const QString &profileId, QString *error = nullptr);
  bool resumeProfileMismatches(const QString &profileId, QString *error = nullptr);
  bool dismissUnresolved(const QString &operationId, QString *error = nullptr);
  bool cancelUnsent(const QString &operationId, QString *error = nullptr);
  bool applyResult(const BookmarkBridge::Result &result, quint64 snapshotRevision,
                   QString *error = nullptr);
  bool reconcileSnapshot(const QString &profileId, quint64 revision,
                         const QStringList &bookmarkIds, QString *error = nullptr);

  static QString defaultPath();
  static QString defaultJournalDirectory();
  static QString localNodeId();

private:
  bool loadLegacyEntries(QList<Entry> *entries, QString *error = nullptr) const;
  bool readJournal(QList<Entry> *entries, quint64 *localSequence, quint64 *maxLamport,
                   QString *error = nullptr) const;
  QByteArray journalSignature() const;
  QString localJournalPath() const;
  bool appendEvent(const QList<Entry> &entries, QList<Entry> *refreshed,
                   QString *error = nullptr);
  bool recoverLocalInFlight(QString *error = nullptr);
  bool commit(QList<Entry> changedEntries, QString *error = nullptr);
  static bool isTerminal(BookmarkBridge::Status status);
  static bool isUnresolved(BookmarkBridge::Status status);

  QString m_path;
  QString m_journalDirectory;
  QString m_nodeId;
  QList<Entry> m_entries;
  QString m_lastError;
  bool m_usable = true;
  bool m_writeFailureSticky = false;
  bool m_signatureValid = false;
  QByteArray m_loadedSignature;
};
