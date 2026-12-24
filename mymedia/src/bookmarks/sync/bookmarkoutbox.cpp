#include "bookmarks/sync/bookmarkoutbox.h"

#include "bookmarks/sync/bookmarkjournal.h"
#include <common-qt/json_store.h>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <utility>

using namespace BookmarkJournal;

BookmarkOutbox::BookmarkOutbox()
    : BookmarkOutbox(defaultPath(), defaultJournalDirectory(), localNodeId()) {}

BookmarkOutbox::BookmarkOutbox(QString legacyPath)
    : BookmarkOutbox(
          legacyPath,
          legacyPath == defaultPath()
              ? defaultJournalDirectory()
              : QFileInfo(legacyPath).dir().filePath(QStringLiteral("bookmark-events")),
          localNodeId()) {}

BookmarkOutbox::BookmarkOutbox(QString legacyPath, QString journalDirectory, QString nodeId)
    : m_path(std::move(legacyPath)), m_journalDirectory(std::move(journalDirectory)),
      m_nodeId(nodeId.isEmpty() ? localNodeId() : std::move(nodeId)) {
  if (!validNodeId(m_nodeId)) {
    m_lastError = QStringLiteral("Bookmark journal has an invalid local machine ID.");
    m_usable = false;
    return;
  }
  if (reload())
    recoverLocalInFlight();
}

QString BookmarkOutbox::defaultPath() {
  return CommonUi::JsonStore::dataPath(QStringLiteral("mymedia"),
                                       QStringLiteral("bookmark_outbox.json"));
}

QString BookmarkOutbox::defaultJournalDirectory() {
  return CommonUi::JsonStore::configDir(QStringLiteral("mymedia")) +
         QStringLiteral("/bookmark-events");
}

QString BookmarkOutbox::localNodeId() { return CommonUi::JsonStore::hostName(); }

bool BookmarkOutbox::isTerminal(BookmarkBridge::Status status) {
  return status == BookmarkBridge::Status::Applied ||
         status == BookmarkBridge::Status::AppliedMissing ||
         status == BookmarkBridge::Status::NotFound ||
         status == BookmarkBridge::Status::Cancelled;
}

bool BookmarkOutbox::isUnresolved(BookmarkBridge::Status status) {
  return status == BookmarkBridge::Status::Pending ||
         status == BookmarkBridge::Status::Applying ||
         status == BookmarkBridge::Status::RetryableFailure ||
         status == BookmarkBridge::Status::PermanentFailure ||
         status == BookmarkBridge::Status::Conflict ||
         status == BookmarkBridge::Status::ProfileMismatch ||
         status == BookmarkBridge::Status::OutcomeUnknown ||
         status == BookmarkBridge::Status::NeedsReview;
}

bool BookmarkOutbox::hasPending() const {
  if (!m_usable)
    return false;
  return std::any_of(m_entries.cbegin(), m_entries.cend(), [this](const Entry &entry) {
    return isLocalEntry(entry) && entry.status == BookmarkBridge::Status::Pending;
  });
}

QList<BookmarkBridge::Operation> BookmarkOutbox::pendingBatch(const QString &profileId,
                                                               int limit) const {
  QList<BookmarkBridge::Operation> operations;
  if (!m_usable || profileId.isEmpty() || limit <= 0)
    return operations;
  for (const Entry &entry : m_entries) {
    if (isLocalEntry(entry) && entry.status == BookmarkBridge::Status::Pending &&
        entry.operation.profileId == profileId) {
      operations.append(entry.operation);
      if (operations.size() >= limit)
        break;
    }
  }
  return operations;
}

QList<BookmarkOutbox::Entry> BookmarkOutbox::unconfirmedCreates(const QString &profileId) const {
  QList<Entry> result;
  for (const Entry &entry : m_entries) {
    const bool profileMatches = profileId.isEmpty() || entry.operation.profileId == profileId;
    if (!isLocalEntry(entry) || entry.snapshotReconciled)
      continue;
    const bool visibleStatus = entry.status == BookmarkBridge::Status::Pending ||
                               entry.status == BookmarkBridge::Status::Applying ||
                               entry.status == BookmarkBridge::Status::RetryableFailure ||
                               entry.status == BookmarkBridge::Status::PermanentFailure ||
                               entry.status == BookmarkBridge::Status::Conflict ||
                               entry.status == BookmarkBridge::Status::ProfileMismatch ||
                               entry.status == BookmarkBridge::Status::OutcomeUnknown ||
                               entry.status == BookmarkBridge::Status::NeedsReview ||
                               (entry.status == BookmarkBridge::Status::Applied &&
                                entry.resultBookmark.has_value());
    if (entry.operation.action == BookmarkBridge::Action::Create && profileMatches &&
        visibleStatus) {
      result.append(entry);
    }
  }
  return result;
}

QStringList BookmarkOutbox::pendingDeleteIds(const QString &profileId) const {
  QStringList ids;
  for (const Entry &entry : m_entries) {
    const bool profileMatches = profileId.isEmpty() || entry.operation.profileId == profileId;
    if (isLocalEntry(entry) && profileMatches &&
        entry.operation.action == BookmarkBridge::Action::Delete &&
        !entry.operation.bookmarkId.isEmpty() &&
        (entry.status == BookmarkBridge::Status::Pending ||
         entry.status == BookmarkBridge::Status::Applying)) {
      ids.append(entry.operation.bookmarkId);
    }
  }
  return ids;
}

QStringList BookmarkOutbox::hiddenDeleteIds(const QString &profileId) const {
  QStringList ids = pendingDeleteIds(profileId);
  for (const Entry &entry : m_entries) {
    const bool profileMatches = profileId.isEmpty() || entry.operation.profileId == profileId;
    if (isLocalEntry(entry) && !entry.snapshotReconciled && profileMatches &&
        entry.operation.action == BookmarkBridge::Action::Delete &&
        !entry.operation.bookmarkId.isEmpty() &&
        (entry.status == BookmarkBridge::Status::Applied ||
         entry.status == BookmarkBridge::Status::NotFound)) {
      ids.append(entry.operation.bookmarkId);
    }
  }
  ids.removeDuplicates();
  return ids;
}

QList<BookmarkBridge::Operation>
BookmarkOutbox::hiddenDeleteOperations(const QString &profileId) const {
  QList<BookmarkBridge::Operation> operations;
  if (profileId.isEmpty())
    return operations;
  for (const Entry &entry : m_entries) {
    if (!isLocalEntry(entry) || entry.snapshotReconciled)
      continue;
    const bool pending = entry.status == BookmarkBridge::Status::Pending ||
                        entry.status == BookmarkBridge::Status::Applying;
    const bool confirmed = entry.status == BookmarkBridge::Status::Applied ||
                           entry.status == BookmarkBridge::Status::NotFound;
    if (entry.operation.action == BookmarkBridge::Action::Delete &&
        entry.operation.profileId == profileId && (pending || confirmed))
      operations.append(entry.operation);
  }
  return operations;
}

bool BookmarkOutbox::enqueue(const QList<BookmarkBridge::Operation> &operations, QString *error) {
  if (!m_usable) {
    if (error)
      *error = m_lastError.isEmpty() ? QStringLiteral("Bookmark outbox is unavailable.")
                                     : m_lastError;
    return false;
  }
  QList<Entry> added;
  for (const BookmarkBridge::Operation &operation : operations) {
    QString validationError;
    if (!operation.isValid(&validationError)) {
      if (error)
        *error = validationError;
      return false;
    }
    const Entry *existing = nullptr;
    const qsizetype existingIndex = entryIndexById(m_entries, operation.operationId);
    if (existingIndex >= 0) {
      existing = &m_entries.at(existingIndex);
    } else {
      const qsizetype addedIndex = entryIndexById(added, operation.operationId);
      if (addedIndex >= 0) {
        existing = &added.at(addedIndex);
      }
    }
    if (existing) {
      if (!isLocalEntry(*existing) || existing->operation != operation) {
        if (error)
          *error = QStringLiteral("Operation ID is already recorded by another machine or "
                                  "bound to another request.");
        return false;
      }
      continue;
    }
    Entry entry;
    entry.originNodeId = m_nodeId;
    entry.operation = operation;
    entry.queuedAtMs = QDateTime::currentMSecsSinceEpoch();
    added.append(std::move(entry));
  }
  return added.isEmpty() || commit(std::move(added), error);
}

bool BookmarkOutbox::markApplying(const QStringList &operationIds, QString *error) {
  if (!m_usable)
    return false;
  const QSet<QString> ids(operationIds.begin(), operationIds.end());
  if (ids.isEmpty())
    return true;
  QList<Entry> changed;
  QSet<QString> found;
  for (const Entry &stored : std::as_const(m_entries)) {
    if (!ids.contains(stored.operation.operationId))
      continue;
    if (!isLocalEntry(stored) || stored.status != BookmarkBridge::Status::Pending) {
      if (error)
        *error = QStringLiteral("Only pending bookmark operations can be dispatched.");
      return false;
    }
    Entry entry = stored;
    entry.status = BookmarkBridge::Status::Applying;
    changed.append(std::move(entry));
    found.insert(stored.operation.operationId);
  }
  if (found != ids) {
    if (error)
      *error = QStringLiteral("The bookmark batch no longer matches the durable queue.");
    return false;
  }
  return commit(std::move(changed), error);
}

bool BookmarkOutbox::markUnanswered(const QStringList &operationIds, const QString &errorText,
                                    QString *error) {
  if (!m_usable)
    return false;
  const QSet<QString> ids(operationIds.begin(), operationIds.end());
  QList<Entry> changed;
  for (const Entry &stored : std::as_const(m_entries)) {
    if (!isLocalEntry(stored) || !ids.contains(stored.operation.operationId) ||
        stored.status != BookmarkBridge::Status::Applying)
      continue;
    Entry entry = stored;
    if (entry.operation.action == BookmarkBridge::Action::Create) {
      entry.status = BookmarkBridge::Status::OutcomeUnknown;
    } else {
      // Replaying an identity-validated delete is safe: the extension receipt
      // and the full node identity prevent it from targeting a replacement.
      entry.status = BookmarkBridge::Status::Pending;
    }
    entry.error = errorText;
    changed.append(std::move(entry));
  }
  return changed.isEmpty() || commit(std::move(changed), error);
}

bool BookmarkOutbox::retry(const QString &operationId, QString *error) {
  if (!m_usable)
    return false;
  const qsizetype index = entryIndexById(m_entries, operationId);
  if (index < 0 || !isLocalEntry(m_entries.at(index))) {
    if (error)
      *error = QStringLiteral("Bookmark operation was not found.");
    return false;
  }
  Entry entry = m_entries.at(index);
  if (entry.status != BookmarkBridge::Status::RetryableFailure) {
    if (error)
      *error = QStringLiteral("Only retryable bookmark failures can be retried automatically.");
    return false;
  }
  entry.status = BookmarkBridge::Status::Pending;
  entry.error.clear();
  return commit(QList<Entry>{std::move(entry)}, error);
}

bool BookmarkOutbox::resumeProfileMismatches(const QString &profileId, QString *error) {
  if (!m_usable || profileId.isEmpty())
    return false;
  QList<Entry> changed;
  for (const Entry &stored : std::as_const(m_entries)) {
    if (isLocalEntry(stored) && stored.status == BookmarkBridge::Status::ProfileMismatch &&
        stored.operation.profileId == profileId) {
      Entry entry = stored;
      entry.status = BookmarkBridge::Status::Pending;
      entry.error.clear();
      changed.append(std::move(entry));
    }
  }
  return changed.isEmpty() || commit(std::move(changed), error);
}

bool BookmarkOutbox::resumeRetryableFailures(const QString &profileId, QString *error) {
  if (!m_usable || profileId.isEmpty())
    return false;
  QList<Entry> changed;
  for (const Entry &stored : std::as_const(m_entries)) {
    if (isLocalEntry(stored) && stored.status == BookmarkBridge::Status::RetryableFailure &&
        stored.operation.profileId == profileId) {
      Entry entry = stored;
      entry.status = BookmarkBridge::Status::Pending;
      entry.error.clear();
      changed.append(std::move(entry));
    }
  }
  return changed.isEmpty() || commit(std::move(changed), error);
}

bool BookmarkOutbox::dismissUnresolved(const QString &operationId, QString *error) {
  if (!m_usable)
    return false;
  const qsizetype index = entryIndexById(m_entries, operationId);
  if (index < 0 || !isLocalEntry(m_entries.at(index))) {
    if (error)
      *error = QStringLiteral("Bookmark operation was not found.");
    return false;
  }
  Entry entry = m_entries.at(index);
  if (!isUnresolved(entry.status) || entry.status == BookmarkBridge::Status::Applying) {
    if (error)
      *error = QStringLiteral("This bookmark operation cannot be dismissed in its current state.");
    return false;
  }
  entry.status = BookmarkBridge::Status::Cancelled;
  entry.completedAtMs = QDateTime::currentMSecsSinceEpoch();
  entry.error = QStringLiteral("Dismissed by the user; this does not undo a Chrome mutation.");
  return commit(QList<Entry>{std::move(entry)}, error);
}

bool BookmarkOutbox::cancelUnsent(const QString &operationId, QString *error) {
  if (!m_usable)
    return false;
  const qsizetype index = entryIndexById(m_entries, operationId);
  if (index < 0 || !isLocalEntry(m_entries.at(index))) {
    if (error)
      *error = QStringLiteral("Bookmark operation was not found.");
    return false;
  }
  Entry entry = m_entries.at(index);
  if (entry.status != BookmarkBridge::Status::Pending) {
    if (error)
      *error = QStringLiteral("Only an operation that has not been dispatched can be cancelled.");
    return false;
  }
  entry.status = BookmarkBridge::Status::Cancelled;
  entry.completedAtMs = QDateTime::currentMSecsSinceEpoch();
  return commit(QList<Entry>{std::move(entry)}, error);
}

bool BookmarkOutbox::applyResult(const BookmarkBridge::Result &result,
                                 quint64 snapshotRevision, QString *error) {
  if (!m_usable)
    return false;
  const qsizetype index = entryIndexById(m_entries, result.operationId);
  if (index < 0 || !isLocalEntry(m_entries.at(index))) {
    return true;
  }
  Entry entry = m_entries.at(index);
  if (result.profileId != entry.operation.profileId) {
    if (error)
      *error = QStringLiteral("Bookmark result profile does not match the queued operation.");
    return false;
  }
  if (isTerminal(entry.status))
    return true;
  if (result.status == BookmarkBridge::Status::Pending ||
      result.status == BookmarkBridge::Status::Applying ||
      result.status == BookmarkBridge::Status::NeedsReview ||
      result.status == BookmarkBridge::Status::Cancelled) {
    if (error)
      *error = QStringLiteral("The bridge returned an invalid operation result state.");
    return false;
  }
  if ((result.status == BookmarkBridge::Status::AppliedMissing &&
       entry.operation.action != BookmarkBridge::Action::Create) ||
      (result.status == BookmarkBridge::Status::NotFound &&
       entry.operation.action != BookmarkBridge::Action::Delete)) {
    if (error)
      *error = QStringLiteral("The bridge returned a result that does not match the operation.");
    return false;
  }
  if (result.status == BookmarkBridge::Status::Applied &&
      entry.operation.action == BookmarkBridge::Action::Create) {
    const QString expectedTitle = entry.operation.title.isEmpty() ? entry.operation.url
                                                                  : entry.operation.title;
    if (result.bookmark.id.isEmpty() || result.bookmark.parentId.isEmpty() ||
        result.bookmark.url != entry.operation.url || result.bookmark.title != expectedTitle) {
      if (error)
        *error = QStringLiteral("The create receipt does not identify the requested bookmark.");
      return false;
    }
  }
  entry.status = result.status;
  entry.error = result.error;
  entry.resultSnapshotRevision = snapshotRevision;
  if (result.status == BookmarkBridge::Status::Applied ||
      result.status == BookmarkBridge::Status::AppliedMissing ||
      result.status == BookmarkBridge::Status::NotFound) {
    entry.completedAtMs = QDateTime::currentMSecsSinceEpoch();
  }
  if (result.status == BookmarkBridge::Status::Applied &&
      !result.bookmark.id.isEmpty()) {
    entry.resultBookmark = result.bookmark;
  } else if (result.status == BookmarkBridge::Status::AppliedMissing) {
    entry.resultBookmark.reset();
  }
  return commit(QList<Entry>{std::move(entry)}, error);
}

bool BookmarkOutbox::reconcileSnapshot(const QString &profileId, quint64 revision,
                                        const QStringList &bookmarkIds, QString *error) {
  if (!m_usable || profileId.isEmpty())
    return false;
  const QSet<QString> present(bookmarkIds.begin(), bookmarkIds.end());
  QList<Entry> changed;
  for (const Entry &entry : std::as_const(m_entries)) {
    if (!isLocalEntry(entry) || entry.snapshotReconciled ||
        entry.operation.profileId != profileId || revision < entry.resultSnapshotRevision) {
      continue;
    }
    const bool newerSnapshot = revision > entry.resultSnapshotRevision;
    const bool confirmedDelete = entry.operation.action == BookmarkBridge::Action::Delete &&
                                 (entry.status == BookmarkBridge::Status::Applied ||
                                  entry.status == BookmarkBridge::Status::NotFound) &&
                                 !present.contains(entry.operation.bookmarkId);
    const bool deleteStillPresent = entry.operation.action == BookmarkBridge::Action::Delete &&
                                    (entry.status == BookmarkBridge::Status::Applied ||
                                     entry.status == BookmarkBridge::Status::NotFound) &&
                                    newerSnapshot &&
                                    present.contains(entry.operation.bookmarkId);
    // Any newer authoritative tree resolves the temporary create row. If its
    // ID is present the live row replaces it; if absent, Chrome or another
    // device removed it after creation.
    const bool reconciledCreate = entry.operation.action == BookmarkBridge::Action::Create &&
                                  entry.status == BookmarkBridge::Status::Applied &&
                                  entry.resultBookmark.has_value() &&
                                  (present.contains(entry.resultBookmark->id) || newerSnapshot);
    if (deleteStillPresent) {
      Entry conflict = entry;
      conflict.status = BookmarkBridge::Status::Conflict;
      conflict.error = QStringLiteral("A newer Chrome snapshot still contains the selected "
                                      "bookmark instance.");
      changed.append(std::move(conflict));
      continue;
    }
    if (confirmedDelete || reconciledCreate ||
        (entry.status == BookmarkBridge::Status::AppliedMissing &&
         entry.operation.action == BookmarkBridge::Action::Create)) {
      Entry reconciled = entry;
      reconciled.snapshotReconciled = true;
      changed.append(std::move(reconciled));
    }
  }
  return changed.isEmpty() || commit(std::move(changed), error);
}

bool BookmarkOutbox::commit(QList<Entry> changedEntries, QString *error) {
  if (!m_usable) {
    if (error)
      *error = m_lastError.isEmpty() ? QStringLiteral("Bookmark outbox is unavailable.")
                                     : m_lastError;
    return false;
  }
  if (changedEntries.isEmpty()) {
    m_lastError.clear();
    return true;
  }

  QSet<QString> seen;
  QList<Entry> entriesToWrite;
  entriesToWrite.reserve(changedEntries.size());
  for (const Entry &entry : std::as_const(changedEntries)) {
    const QString id = entry.operation.operationId;
    if (seen.contains(id)) {
      if (error)
        *error = QStringLiteral("Bookmark journal state cannot duplicate operation IDs.");
      return false;
    }
    seen.insert(id);
    if (!isLocalEntry(entry)) {
      if (error)
        *error = QStringLiteral("Only the machine that recorded an operation may change it.");
      return false;
    }
    QString validationError;
    if (!operationIsValidForStatus(entry, &validationError)) {
      if (error)
        *error = validationError;
      return false;
    }
    const qsizetype previousIndex = entryIndexById(m_entries, id);
    if (previousIndex >= 0) {
      const Entry &previous = m_entries.at(previousIndex);
      if (entryPayloadEqual(previous, entry))
        continue;
      if (!transitionAllowed(previous, entry)) {
        if (error)
          *error = QStringLiteral("Bookmark operation state cannot move backward or change its "
                                  "identity.");
        return false;
      }
    }
    entriesToWrite.append(entry);
  }
  if (entriesToWrite.isEmpty()) {
    m_lastError.clear();
    return true;
  }

  QString writeError;
  QList<Entry> refreshed;
  if (!appendEvent(entriesToWrite, &refreshed, &writeError)) {
    m_lastError = writeError;
    m_usable = false;
    m_writeFailureSticky = true;
    if (error)
      *error = writeError;
    return false;
  }
  for (const Entry &entry : std::as_const(entriesToWrite)) {
    const qsizetype index = entryIndexById(refreshed, entry.operation.operationId);
    if (index < 0 || !entryPayloadEqual(refreshed.at(index), entry)) {
      m_lastError = QStringLiteral("Bookmark event was appended but could not be verified.");
      m_usable = false;
      m_writeFailureSticky = true;
      if (error)
        *error = m_lastError;
      return false;
    }
  }
  m_entries = std::move(refreshed);
  m_loadedSignature = journalSignature();
  m_signatureValid = true;
  m_lastError.clear();
  return true;
}
