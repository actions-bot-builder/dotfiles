#include "bookmarks/sync/bookmarkjournal.h"

#include "bookmarks/sync/bookmarkoutbox.h"

#include <common-qt/file_lock.h>

#include <QDateTime>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <unistd.h>
#include <utility>

namespace BookmarkJournal {


bool readNonNegativeInteger(const QJsonValue &value, qint64 *out) {
  if (!value.isDouble())
    return false;
  const double number = value.toDouble();
  if (!std::isfinite(number) || number < 0 || number > 9.0e15 || std::floor(number) != number)
    return false;
  *out = static_cast<qint64>(number);
  return true;
}

QJsonObject bookmarkToJson(const CommonUi::BookmarkItem &bookmark,
                           const QJsonObject &futureFields) {
  QJsonObject object = futureFields;
  object.insert(QStringLiteral("id"), bookmark.id);
  object.insert(QStringLiteral("parent_id"), bookmark.parentId);
  object.insert(QStringLiteral("profile_id"), bookmark.profileId);
  object.insert(QStringLiteral("title"), bookmark.title);
  object.insert(QStringLiteral("url"), bookmark.url);
  object.insert(QStringLiteral("folder_path"), bookmark.folderPath);
  object.insert(QStringLiteral("date_added_ms"), static_cast<double>(bookmark.dateAdded));
  object.insert(QStringLiteral("date_last_used_ms"), static_cast<double>(bookmark.dateLastUsed));
  object.insert(QStringLiteral("syncing"), bookmark.syncingKnown ? QJsonValue(bookmark.syncing)
                                                                    : QJsonValue(QJsonValue::Null));
  object.insert(QStringLiteral("unmodifiable"),
                bookmark.unmodifiableKnown ? QJsonValue(bookmark.unmodifiable)
                                           : QJsonValue(QJsonValue::Null));
  object.insert(QStringLiteral("folder_type"), bookmark.folderType);
  return object;
}

bool terminalStatus(BookmarkBridge::Status status) {
  return status == BookmarkBridge::Status::Applied ||
         status == BookmarkBridge::Status::AppliedMissing ||
         status == BookmarkBridge::Status::NotFound ||
         status == BookmarkBridge::Status::Cancelled;
}

QJsonObject entryToJson(const BookmarkOutbox::Entry &entry) {
  QJsonObject object = entry.futureFields;
  object.insert(QStringLiteral("operation"), entry.operation.toJson());
  object.insert(QStringLiteral("status"), BookmarkBridge::statusName(entry.status));
  object.insert(QStringLiteral("error"), entry.error);
  object.insert(QStringLiteral("queued_at_ms"), static_cast<double>(entry.queuedAtMs));
  object.insert(QStringLiteral("completed_at_ms"), static_cast<double>(entry.completedAtMs));
  object.insert(QStringLiteral("result_snapshot_revision"),
                static_cast<double>(entry.resultSnapshotRevision));
  object.insert(QStringLiteral("snapshot_reconciled"), entry.snapshotReconciled);
  if (entry.resultBookmark)
    object.insert(QStringLiteral("result_bookmark"),
                  bookmarkToJson(*entry.resultBookmark, entry.resultBookmarkFutureFields));
  return object;
}

bool parseEntry(const QJsonObject &object, const QString &originNodeId, bool legacySchema,
                BookmarkOutbox::Entry *entry, QString *error) {
  static const QSet<QString> allowedEntryFields{
      QStringLiteral("operation"), QStringLiteral("status"),
      QStringLiteral("error"), QStringLiteral("queued_at_ms"),
      QStringLiteral("completed_at_ms"), QStringLiteral("result_snapshot_revision"),
      QStringLiteral("result_bookmark"), QStringLiteral("snapshot_reconciled")};
  if (object.contains(QStringLiteral("error")) &&
      !object.value(QStringLiteral("error")).isString()) {
    if (error)
      *error = QStringLiteral("Bookmark event entry error is malformed.");
    return false;
  }
  if (object.contains(QStringLiteral("snapshot_reconciled")) &&
      !object.value(QStringLiteral("snapshot_reconciled")).isBool()) {
    if (error)
      *error = QStringLiteral("Bookmark event reconciliation state is malformed.");
    return false;
  }
  const QJsonValue operationValue = object.value(QStringLiteral("operation"));
  if (!operationValue.isObject()) {
    if (error)
      *error = QStringLiteral("Bookmark event entry has no operation payload.");
    return false;
  }
  const auto status = BookmarkBridge::statusFromName(
      object.value(QStringLiteral("status")).toString());
  if (!status) {
    if (error)
      *error = QStringLiteral("Bookmark event entry has an unknown status.");
    return false;
  }
  QString operationError;
  const bool allowMissingProfile = legacySchema || *status == BookmarkBridge::Status::NeedsReview ||
                                   terminalStatus(*status);
  auto operation = BookmarkBridge::Operation::fromJson(
      operationValue.toObject(), &operationError, allowMissingProfile, legacySchema, true);
  if (!operation) {
    if (error)
      *error = QStringLiteral("Invalid bookmark event operation: %1").arg(operationError);
    return false;
  }

  BookmarkOutbox::Entry parsed;
  parsed.originNodeId = originNodeId;
  parsed.operation = *operation;
  parsed.status = *status;
  parsed.error = object.value(QStringLiteral("error")).toString();
  if (legacySchema && parsed.operation.action == BookmarkBridge::Action::Create) {
    // Schema 1 stored the created id in the immutable create request.
    parsed.operation.bookmarkId.clear();
    parsed.operation.parentId.clear();
    parsed.operation.expectedDateAddedMs = 0;
  }
  if (!readNonNegativeInteger(object.value(QStringLiteral("queued_at_ms")), &parsed.queuedAtMs)) {
    if (error)
      *error = QStringLiteral("Bookmark event enqueue timestamp is invalid.");
    return false;
  }
  if (object.contains(QStringLiteral("completed_at_ms")) &&
      !readNonNegativeInteger(object.value(QStringLiteral("completed_at_ms")),
                              &parsed.completedAtMs)) {
    if (error)
      *error = QStringLiteral("Bookmark event completion timestamp is invalid.");
    return false;
  }
  qint64 resultRevision = 0;
  if (object.contains(QStringLiteral("result_snapshot_revision")) &&
      !readNonNegativeInteger(object.value(QStringLiteral("result_snapshot_revision")),
                              &resultRevision)) {
    if (error)
      *error = QStringLiteral("Bookmark event snapshot revision is invalid.");
    return false;
  }
  parsed.resultSnapshotRevision = static_cast<quint64>(resultRevision);
  parsed.snapshotReconciled = object.value(QStringLiteral("snapshot_reconciled")).toBool();
  for (auto it = object.cbegin(); it != object.cend(); ++it) {
    if (!allowedEntryFields.contains(it.key()))
      parsed.futureFields.insert(it.key(), it.value());
  }
  if (object.value(QStringLiteral("result_bookmark")).isObject()) {
    const QJsonObject bookmarkObject = object.value(QStringLiteral("result_bookmark")).toObject();
    QString bookmarkError;
    if (!BookmarkBridge::bookmarkObjectIsValid(bookmarkObject, &bookmarkError)) {
      if (error)
        *error = QStringLiteral("Invalid result bookmark: %1").arg(bookmarkError);
      return false;
    }
    parsed.resultBookmark = BookmarkBridge::bookmarkItemFromJson(bookmarkObject);
    static const QSet<QString> knownBookmarkFields{
        QStringLiteral("id"), QStringLiteral("parent_id"), QStringLiteral("profile_id"),
        QStringLiteral("title"), QStringLiteral("url"), QStringLiteral("folder_path"),
        QStringLiteral("date_added_ms"), QStringLiteral("date_last_used_ms"),
        QStringLiteral("syncing"), QStringLiteral("unmodifiable"),
        QStringLiteral("folder_type")};
    for (auto it = bookmarkObject.cbegin(); it != bookmarkObject.cend(); ++it) {
      if (!knownBookmarkFields.contains(it.key()))
        parsed.resultBookmarkFutureFields.insert(it.key(), it.value());
    }
  } else if (object.contains(QStringLiteral("result_bookmark")) &&
             !object.value(QStringLiteral("result_bookmark")).isNull()) {
    if (error)
      *error = QStringLiteral("Bookmark event result bookmark is malformed.");
    return false;
  }

  if ((parsed.status == BookmarkBridge::Status::AppliedMissing &&
       parsed.operation.action != BookmarkBridge::Action::Create) ||
      (parsed.status == BookmarkBridge::Status::NotFound &&
       parsed.operation.action != BookmarkBridge::Action::Delete) ||
      (parsed.resultBookmark &&
       (parsed.status != BookmarkBridge::Status::Applied ||
        parsed.operation.action != BookmarkBridge::Action::Create ||
        parsed.resultBookmark->profileId != parsed.operation.profileId ||
        parsed.resultBookmark->url != parsed.operation.url ||
        parsed.resultBookmark->title != (parsed.operation.title.isEmpty()
                                            ? parsed.operation.url
                                            : parsed.operation.title)))) {
    if (error)
      *error = QStringLiteral("Bookmark event status and payload are inconsistent.");
    return false;
  }
  if ((legacySchema || parsed.operation.profileId.isEmpty()) && !terminalStatus(parsed.status)) {
    parsed.status = BookmarkBridge::Status::NeedsReview;
    parsed.error = QStringLiteral("This queued operation has no verified Chrome profile. "
                                  "Review it before creating a new profile-bound operation.");
  }
  if (legacySchema && parsed.status == BookmarkBridge::Status::Applying) {
    if (parsed.operation.action == BookmarkBridge::Action::Create) {
      parsed.status = BookmarkBridge::Status::OutcomeUnknown;
      parsed.error = QStringLiteral("The application stopped after dispatch began. Chrome may "
                                    "have created this bookmark; automatic replay is unsafe.");
    } else {
      parsed.status = BookmarkBridge::Status::Pending;
      parsed.error = QStringLiteral("The application stopped during deletion. The exact Chrome "
                                    "bookmark identity will be checked again before retrying.");
    }
  }
  *entry = std::move(parsed);
  return true;
}

bool validNodeId(const QString &nodeId) {
  if (nodeId.isEmpty() || nodeId == QStringLiteral(".") || nodeId == QStringLiteral(".."))
    return false;
  for (const QChar character : nodeId) {
    if (!(character.isLetterOrNumber() || character == QLatin1Char('-') ||
          character == QLatin1Char('_') || character == QLatin1Char('.')))
      return false;
  }
  return true;
}

bool entryPayloadEqual(const BookmarkOutbox::Entry &left, const BookmarkOutbox::Entry &right) {
  return left.originNodeId == right.originNodeId && entryToJson(left) == entryToJson(right);
}

bool operationIsValidForStatus(const BookmarkOutbox::Entry &entry, QString *error) {
  const bool allowMissingProfile = entry.status == BookmarkBridge::Status::NeedsReview ||
                                   terminalStatus(entry.status);
  QString validationError;
  if (!entry.operation.isValid(&validationError, allowMissingProfile)) {
    if (error)
      *error = validationError;
    return false;
  }
  return true;
}

bool transitionAllowed(const BookmarkOutbox::Entry &previous,
                       const BookmarkOutbox::Entry &next) {
  if (previous.originNodeId != next.originNodeId ||
      previous.operation != next.operation ||
      previous.queuedAtMs != next.queuedAtMs ||
      (previous.snapshotReconciled && !next.snapshotReconciled) ||
      next.completedAtMs < previous.completedAtMs ||
      next.resultSnapshotRevision < previous.resultSnapshotRevision)
    return false;
  if (previous.resultBookmark &&
      (!next.resultBookmark || bookmarkToJson(*previous.resultBookmark) !=
                                   bookmarkToJson(*next.resultBookmark)))
    return false;
  if (!previous.resultBookmark && next.resultBookmark &&
      next.status != BookmarkBridge::Status::Applied)
    return false;
  if (previous.status == next.status)
    return true;
  using Status = BookmarkBridge::Status;
  switch (previous.status) {
  case Status::Pending:
    return next.status == Status::Applying || next.status == Status::Cancelled ||
           next.status == Status::NeedsReview ||
           (previous.operation.action == BookmarkBridge::Action::Delete &&
            (next.status == Status::Applied || next.status == Status::NotFound ||
             next.status == Status::RetryableFailure ||
             next.status == Status::PermanentFailure || next.status == Status::Conflict ||
             next.status == Status::ProfileMismatch));
  case Status::Applying:
    return next.status == Status::Applied || next.status == Status::AppliedMissing ||
           next.status == Status::NotFound || next.status == Status::RetryableFailure ||
           next.status == Status::PermanentFailure || next.status == Status::Conflict ||
           next.status == Status::ProfileMismatch ||
           (previous.operation.action == BookmarkBridge::Action::Create &&
            next.status == Status::OutcomeUnknown) ||
           (previous.operation.action == BookmarkBridge::Action::Delete &&
            next.status == Status::Pending);
  case Status::RetryableFailure:
  case Status::ProfileMismatch:
    return next.status == Status::Pending || next.status == Status::Cancelled;
  case Status::OutcomeUnknown:
    return next.status == Status::Applied || next.status == Status::AppliedMissing ||
           next.status == Status::RetryableFailure || next.status == Status::PermanentFailure ||
           next.status == Status::Conflict || next.status == Status::Cancelled;
  case Status::PermanentFailure:
  case Status::Conflict:
  case Status::NeedsReview:
    return next.status == Status::Cancelled;
  case Status::Applied:
    return previous.operation.action == BookmarkBridge::Action::Delete &&
           next.status == Status::Conflict;
  case Status::NotFound:
    return next.status == Status::Conflict;
  case Status::AppliedMissing:
  case Status::Cancelled:
    return false;
  }
  return false;
}

bool syncFile(int fileDescriptor, QString *error, const QString &description) {
  if (::fsync(fileDescriptor) == 0)
    return true;
  if (error)
    *error = QStringLiteral("Could not sync %1: %2").arg(description, QString::fromLocal8Bit(strerror(errno)));
  return false;
}


bool entryLess(const BookmarkOutbox::Entry &left, const BookmarkOutbox::Entry &right) {
  if (left.queuedAtMs != right.queuedAtMs)
    return left.queuedAtMs < right.queuedAtMs;
  if (left.originNodeId != right.originNodeId)
    return left.originNodeId < right.originNodeId;
  return left.operation.operationId < right.operation.operationId;
}

std::optional<CommonUi::FileLock> acquireLocalJournalLock(const QString &journalDirectory,
                                                          const QString &nodeId,
                                                          QString *error) {
  QString lockDirectory = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
  if (lockDirectory.isEmpty())
    lockDirectory = QDir::tempPath();
  lockDirectory = QDir(lockDirectory).filePath(QStringLiteral("mymedia-bookmark-journal-locks"));
  if (!QDir().mkpath(lockDirectory)) {
    if (error)
      *error = QStringLiteral("Could not create the local bookmark journal lock directory.");
    return std::nullopt;
  }
  const QByteArray lockKey = QCryptographicHash::hash(
                                 (QDir::cleanPath(journalDirectory) + QChar(0x1f) + nodeId).toUtf8(),
                                 QCryptographicHash::Sha256)
                                 .toHex();
  const QString lockPath =
      QDir(lockDirectory).filePath(QString::fromLatin1(lockKey) + QStringLiteral(".lock"));
  CommonUi::FileLock lock(lockPath, false);
  QElapsedTimer lockWait;
  lockWait.start();
  while (!lock.held() && lockWait.elapsed() < 5000) {
    QThread::msleep(25);
    lock = CommonUi::FileLock(lockPath, false);
  }
  if (!lock.held()) {
    if (error)
      *error = QStringLiteral("Could not lock the local bookmark journal: another MyMedia "
                              "process is writing");
    return std::nullopt;
  }
  return std::optional<CommonUi::FileLock>(std::move(lock));
}

} // namespace BookmarkJournal
