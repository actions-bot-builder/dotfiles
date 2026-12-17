#include "library/bookmarkoutbox.h"

#include <common-qt/json_store.h>

#include <QDateTime>
#include <QCryptographicHash>
#include <QDir>
#include <QHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonParseError>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QStandardPaths>
#include <QSet>
#include <QUuid>

#include <fcntl.h>
#include <cmath>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <unistd.h>
#include <utility>

namespace {

bool readNonNegativeInteger(const QJsonValue &value, qint64 *out) {
  if (!value.isDouble())
    return false;
  const double number = value.toDouble();
  if (!std::isfinite(number) || number < 0 || number > 9.0e15 || std::floor(number) != number)
    return false;
  *out = static_cast<qint64>(number);
  return true;
}

QJsonObject bookmarkToJson(const CommonUi::BookmarkItem &bookmark) {
  return {{QStringLiteral("id"), bookmark.id},
          {QStringLiteral("parent_id"), bookmark.parentId},
          {QStringLiteral("profile_id"), bookmark.profileId},
          {QStringLiteral("title"), bookmark.title},
          {QStringLiteral("url"), bookmark.url},
          {QStringLiteral("folder_path"), bookmark.folderPath},
          {QStringLiteral("date_added_ms"), static_cast<double>(bookmark.dateAdded)},
          {QStringLiteral("date_last_used_ms"), static_cast<double>(bookmark.dateLastUsed)},
          {QStringLiteral("syncing"), bookmark.syncingKnown ? QJsonValue(bookmark.syncing)
                                                             : QJsonValue(QJsonValue::Null)},
          {QStringLiteral("unmodifiable"),
           bookmark.unmodifiableKnown ? QJsonValue(bookmark.unmodifiable)
                                      : QJsonValue(QJsonValue::Null)},
          {QStringLiteral("folder_type"), bookmark.folderType}};
}

CommonUi::BookmarkItem bookmarkFromJson(const QJsonObject &object) {
  CommonUi::BookmarkItem bookmark;
  bookmark.id = object.value(QStringLiteral("id")).toString();
  bookmark.parentId = object.value(QStringLiteral("parent_id")).toString();
  bookmark.profileId = object.value(QStringLiteral("profile_id")).toString();
  bookmark.title = object.value(QStringLiteral("title")).toString();
  bookmark.url = object.value(QStringLiteral("url")).toString();
  bookmark.folderPath = object.value(QStringLiteral("folder_path")).toString();
  bookmark.titleLower = bookmark.title.toCaseFolded();
  bookmark.urlLower = bookmark.url.toCaseFolded();
  bookmark.folderLower = bookmark.folderPath.toCaseFolded();
  bookmark.dateAdded = static_cast<qint64>(object.value(QStringLiteral("date_added_ms")).toDouble());
  bookmark.dateLastUsed =
      static_cast<qint64>(object.value(QStringLiteral("date_last_used_ms")).toDouble());
  const QJsonValue syncing = object.value(QStringLiteral("syncing"));
  bookmark.syncingKnown = syncing.isBool();
  bookmark.syncing = syncing.toBool();
  const QJsonValue unmodifiable = object.value(QStringLiteral("unmodifiable"));
  bookmark.unmodifiableKnown = unmodifiable.isBool();
  bookmark.unmodifiable = unmodifiable.toBool();
  bookmark.folderType = object.value(QStringLiteral("folder_type")).toString();
  return bookmark;
}

bool validateBookmarkObject(const QJsonObject &object, QString *error) {
  static const QSet<QString> allowedFields{
      QStringLiteral("id"),          QStringLiteral("parent_id"),
      QStringLiteral("profile_id"),  QStringLiteral("title"),
      QStringLiteral("url"),         QStringLiteral("folder_path"),
      QStringLiteral("date_added_ms"), QStringLiteral("date_last_used_ms"),
      QStringLiteral("syncing"),     QStringLiteral("unmodifiable"),
      QStringLiteral("folder_type")};
  for (auto it = object.cbegin(); it != object.cend(); ++it) {
    if (!allowedFields.contains(it.key())) {
      if (error)
        *error = QStringLiteral("Unknown result bookmark field '%1'.").arg(it.key());
      return false;
    }
  }
  for (const QString &field : {QStringLiteral("id"), QStringLiteral("parent_id"),
                               QStringLiteral("profile_id"), QStringLiteral("title"),
                               QStringLiteral("url"), QStringLiteral("folder_path"),
                               QStringLiteral("folder_type")}) {
    if (object.contains(field) && !object.value(field).isString()) {
      if (error)
        *error = QStringLiteral("Result bookmark field '%1' must be a string.").arg(field);
      return false;
    }
  }
  if (object.value(QStringLiteral("id")).toString().isEmpty() ||
      object.value(QStringLiteral("parent_id")).toString().isEmpty() ||
      object.value(QStringLiteral("profile_id")).toString().isEmpty() ||
      object.value(QStringLiteral("url")).toString().isEmpty()) {
    if (error)
      *error = QStringLiteral("Result bookmark is missing its Chrome identity.");
    return false;
  }
  for (const QString &field : {QStringLiteral("date_added_ms"),
                               QStringLiteral("date_last_used_ms")}) {
    if (object.contains(field)) {
      qint64 timestamp = 0;
      if (!readNonNegativeInteger(object.value(field), &timestamp)) {
        if (error)
          *error = QStringLiteral("Result bookmark timestamp '%1' is invalid.").arg(field);
        return false;
      }
    }
  }
  for (const QString &field : {QStringLiteral("syncing"), QStringLiteral("unmodifiable")}) {
    const QJsonValue value = object.value(field);
    if (!value.isUndefined() && !value.isNull() && !value.isBool()) {
      if (error)
        *error = QStringLiteral("Result bookmark metadata '%1' is invalid.").arg(field);
      return false;
    }
  }
  return true;
}

bool terminalStatus(BookmarkBridge::Status status) {
  return status == BookmarkBridge::Status::Applied ||
         status == BookmarkBridge::Status::AppliedMissing ||
         status == BookmarkBridge::Status::NotFound ||
         status == BookmarkBridge::Status::Cancelled;
}

QJsonObject entryToJson(const BookmarkOutbox::Entry &entry) {
  QJsonObject object{{QStringLiteral("operation"), entry.operation.toJson()},
                     {QStringLiteral("status"), BookmarkBridge::statusName(entry.status)},
                     {QStringLiteral("error"), entry.error},
                     {QStringLiteral("queued_at_ms"), static_cast<double>(entry.queuedAtMs)},
                     {QStringLiteral("completed_at_ms"), static_cast<double>(entry.completedAtMs)},
                     {QStringLiteral("result_snapshot_revision"),
                      static_cast<double>(entry.resultSnapshotRevision)},
                     {QStringLiteral("snapshot_reconciled"), entry.snapshotReconciled}};
  if (entry.resultBookmark)
    object.insert(QStringLiteral("result_bookmark"), bookmarkToJson(*entry.resultBookmark));
  return object;
}

bool parseEntry(const QJsonObject &object, const QString &originNodeId, bool legacySchema,
                BookmarkOutbox::Entry *entry, QString *error) {
  static const QSet<QString> allowedEntryFields{
      QStringLiteral("operation"), QStringLiteral("status"),
      QStringLiteral("error"), QStringLiteral("queued_at_ms"),
      QStringLiteral("completed_at_ms"), QStringLiteral("result_snapshot_revision"),
      QStringLiteral("result_bookmark"), QStringLiteral("snapshot_reconciled")};
  for (auto it = object.cbegin(); it != object.cend(); ++it) {
    if (!allowedEntryFields.contains(it.key())) {
      if (error)
        *error = QStringLiteral("Bookmark event entry contains an unknown field '%1'.")
                     .arg(it.key());
      return false;
    }
  }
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
      operationValue.toObject(), &operationError, allowMissingProfile, legacySchema);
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
  if (object.value(QStringLiteral("result_bookmark")).isObject()) {
    const QJsonObject bookmarkObject = object.value(QStringLiteral("result_bookmark")).toObject();
    QString bookmarkError;
    if (!validateBookmarkObject(bookmarkObject, &bookmarkError)) {
      if (error)
        *error = QStringLiteral("Invalid result bookmark: %1").arg(bookmarkError);
      return false;
    }
    parsed.resultBookmark = bookmarkFromJson(bookmarkObject);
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

} // namespace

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

bool BookmarkOutbox::reload(bool *changed) {
  if (changed)
    *changed = false;
  if (m_writeFailureSticky) {
    m_usable = false;
    return false;
  }
  const QList<Entry> before = m_entries;
  QList<Entry> loaded;
  quint64 localSequence = 0;
  quint64 maxLamport = 0;
  QString error;
  if (!readJournal(&loaded, &localSequence, &maxLamport, &error)) {
    m_lastError = error;
    m_usable = false;
    return false;
  }
  Q_UNUSED(localSequence);
  Q_UNUSED(maxLamport);
  m_entries = std::move(loaded);
  m_usable = true;
  m_lastError.clear();

  const QString localJournalPath =
      QDir(m_journalDirectory).filePath(m_nodeId + QStringLiteral(".jsonl"));
  if (!QFileInfo::exists(localJournalPath) && !m_path.isEmpty() && QFileInfo::exists(m_path)) {
    QList<Entry> legacyEntries;
    if (!loadLegacyEntries(&legacyEntries, &error)) {
      m_lastError = error;
      m_usable = false;
      return false;
    }
    if (!legacyEntries.isEmpty()) {
      QHash<QString, Entry> current;
      for (const Entry &entry : m_entries)
        current.insert(entry.operation.operationId, entry);
      QList<Entry> staged = m_entries;
      for (Entry entry : legacyEntries) {
        entry.originNodeId = m_nodeId;
        const auto existing = current.constFind(entry.operation.operationId);
        if (existing != current.cend()) {
          if (existing->operation != entry.operation) {
            m_lastError = QStringLiteral("Legacy bookmark operation ID conflicts with a shared "
                                         "journal entry.");
            m_usable = false;
            return false;
          }
          continue;
        }
        staged.append(std::move(entry));
      }
      if (!commit(std::move(staged), &error)) {
        m_lastError = QStringLiteral("Could not migrate the local bookmark outbox to JSONL: %1")
                          .arg(error);
        m_usable = false;
        return false;
      }
    }
  }
  if (changed) {
    if (before.size() != m_entries.size()) {
      *changed = true;
    } else {
      for (qsizetype i = 0; i < before.size(); ++i) {
        if (!entryPayloadEqual(before.at(i), m_entries.at(i))) {
          *changed = true;
          break;
        }
      }
    }
  }
  return true;
}

bool BookmarkOutbox::loadLegacyEntries(QList<Entry> *entries, QString *error) const {
  entries->clear();
  QString readError;
  const QJsonObject root = CommonUi::JsonStore::readObject(m_path, &readError);
  if (!readError.isEmpty()) {
    if (error)
      *error = QStringLiteral("Could not read the legacy bookmark outbox: %1").arg(readError);
    return false;
  }
  const QJsonValue versionValue = root.value(QStringLiteral("version"));
  qint64 version = 0;
  if (!readNonNegativeInteger(versionValue, &version) || (version != 1 && version != 2)) {
    if (error)
      *error = QStringLiteral("Legacy bookmark outbox has an unsupported schema version.");
    return false;
  }
  const QJsonValue operationsValue = root.value(QStringLiteral("operations"));
  if (!operationsValue.isArray()) {
    if (error)
      *error = QStringLiteral("Legacy bookmark outbox operations are malformed.");
    return false;
  }
  for (auto it = root.cbegin(); it != root.cend(); ++it) {
    if (it.key() != QLatin1String("version") && it.key() != QLatin1String("operations")) {
      if (error)
        *error = QStringLiteral("Legacy bookmark outbox contains an unknown top-level field.");
      return false;
    }
  }
  QSet<QString> ids;
  for (const QJsonValue &value : operationsValue.toArray()) {
    if (!value.isObject()) {
      if (error)
        *error = QStringLiteral("Legacy bookmark outbox contains a non-object operation.");
      return false;
    }
    Entry entry;
    QString parseError;
    if (!parseEntry(value.toObject(), m_nodeId, version == 1, &entry, &parseError)) {
      if (error)
        *error = parseError;
      return false;
    }
    if (ids.contains(entry.operation.operationId)) {
      if (error)
        *error = QStringLiteral("Legacy bookmark outbox contains duplicate operation IDs.");
      return false;
    }
    ids.insert(entry.operation.operationId);
    entries->append(std::move(entry));
  }
  return true;
}

bool BookmarkOutbox::readJournal(QList<Entry> *entries, quint64 *localSequence,
                                 quint64 *maxLamport, QString *error) const {
  entries->clear();
  *localSequence = 0;
  *maxLamport = 0;
  const QDir directory(m_journalDirectory);
  if (!directory.exists())
    return true;
  if (!directory.isReadable()) {
    if (error)
      *error = QStringLiteral("Bookmark journal directory is not readable: %1")
                   .arg(m_journalDirectory);
    return false;
  }
  const QFileInfoList files = directory.entryInfoList({QStringLiteral("*.jsonl")},
                                                       QDir::Files, QDir::Name);
  QHash<QString, Entry> latest;
  QHash<QString, QJsonObject> eventReceipts;
  QHash<QString, quint64> lastSequences;
  QHash<QString, quint64> lastLamports;
  for (const QFileInfo &info : files) {
    const QString fileName = info.fileName();
    const QString nodeId = fileName.left(fileName.size() - QStringLiteral(".jsonl").size());
    if (!validNodeId(nodeId))
      continue;
    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
      if (error)
        *error = QStringLiteral("Could not read bookmark journal %1: %2")
                     .arg(info.absoluteFilePath(), file.errorString());
      return false;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
      if (error)
        *error = QStringLiteral("Could not read bookmark journal %1: %2")
                     .arg(info.absoluteFilePath(), file.errorString());
      return false;
    }
    qsizetype start = 0;
    while (start < bytes.size()) {
      const qsizetype newline = bytes.indexOf('\n', start);
      const bool completeLine = newline >= 0;
      const qsizetype end = completeLine ? newline : bytes.size();
      const QByteArray line = bytes.mid(start, end - start).trimmed();
      start = completeLine ? end + 1 : bytes.size();
      if (line.isEmpty())
        continue;

      QJsonParseError parseError;
      const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
      if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (!completeLine)
          break; // A crash may leave only the final JSONL fragment incomplete.
        if (error)
          *error = QStringLiteral("Malformed bookmark event in %1: %2")
                       .arg(info.absoluteFilePath(), parseError.errorString());
        return false;
      }
      const QJsonObject event = document.object();
      const auto schemaFields = QSet<QString>{QStringLiteral("schema_version"),
                                               QStringLiteral("event_id"),
                                               QStringLiteral("node_id"),
                                               QStringLiteral("sequence"),
                                               QStringLiteral("lamport"),
                                               QStringLiteral("timestamp_ms"),
                                               QStringLiteral("entries")};
      for (auto it = event.cbegin(); it != event.cend(); ++it) {
        if (!schemaFields.contains(it.key())) {
          if (error)
            *error = QStringLiteral("Bookmark event has an unknown field '%1'.").arg(it.key());
          return false;
        }
      }
      qint64 schemaVersion = 0;
      qint64 sequence = 0;
      qint64 lamport = 0;
      qint64 timestamp = 0;
      const QString eventId = event.value(QStringLiteral("event_id")).toString();
      const QJsonValue eventEntriesValue = event.value(QStringLiteral("entries"));
      if (!readNonNegativeInteger(event.value(QStringLiteral("schema_version")), &schemaVersion) ||
          schemaVersion != 1 || eventId.isEmpty() ||
          event.value(QStringLiteral("node_id")).toString() != nodeId ||
          !readNonNegativeInteger(event.value(QStringLiteral("sequence")), &sequence) ||
          sequence <= 0 || !readNonNegativeInteger(event.value(QStringLiteral("lamport")), &lamport) ||
          lamport <= 0 || !readNonNegativeInteger(event.value(QStringLiteral("timestamp_ms")),
                                                  &timestamp) ||
          !eventEntriesValue.isArray() || eventEntriesValue.toArray().isEmpty()) {
        if (error)
          *error = QStringLiteral("Bookmark event identity, clocks or entries are invalid in %1.")
                       .arg(info.absoluteFilePath());
        return false;
      }
      const auto priorEvent = eventReceipts.constFind(eventId);
      if (priorEvent != eventReceipts.cend()) {
        if (*priorEvent != event) {
          if (error)
            *error = QStringLiteral("Bookmark event ID is reused with different contents.");
          return false;
        }
        continue;
      }
      if (static_cast<quint64>(sequence) != lastSequences.value(nodeId) + 1 ||
          static_cast<quint64>(lamport) <= lastLamports.value(nodeId)) {
        if (error)
          *error = QStringLiteral("Bookmark journal sequence or Lamport clock is not monotonic "
                                  "in %1.")
                       .arg(info.absoluteFilePath());
        return false;
      }
      eventReceipts.insert(eventId, event);
      lastSequences.insert(nodeId, static_cast<quint64>(sequence));
      lastLamports.insert(nodeId, static_cast<quint64>(lamport));
      *maxLamport = std::max(*maxLamport, static_cast<quint64>(lamport));
      if (nodeId == m_nodeId)
        *localSequence = static_cast<quint64>(sequence);

      QSet<QString> eventOperationIds;
      for (const QJsonValue &entryValue : eventEntriesValue.toArray()) {
        if (!entryValue.isObject()) {
          if (error)
            *error = QStringLiteral("Bookmark event contains a non-object operation entry.");
          return false;
        }
        Entry entry;
        QString entryError;
        if (!parseEntry(entryValue.toObject(), nodeId, false, &entry, &entryError) ||
            !operationIsValidForStatus(entry, &entryError)) {
          if (error)
            *error = QStringLiteral("Invalid bookmark event entry in %1: %2")
                         .arg(info.absoluteFilePath(), entryError);
          return false;
        }
        const QString operationId = entry.operation.operationId;
        if (eventOperationIds.contains(operationId)) {
          if (error)
            *error = QStringLiteral("Bookmark event repeats operation ID '%1'.").arg(operationId);
          return false;
        }
        eventOperationIds.insert(operationId);
        const auto previous = latest.constFind(operationId);
        if (previous != latest.cend()) {
          if (previous->originNodeId != nodeId || previous->operation != entry.operation ||
              !transitionAllowed(*previous, entry)) {
            if (error)
              *error = QStringLiteral("Bookmark event conflicts with the earlier history for "
                                      "operation '%1'.")
                           .arg(operationId);
            return false;
          }
        }
        latest.insert(operationId, std::move(entry));
      }
    }
  }
  entries->reserve(latest.size());
  for (auto it = latest.cbegin(); it != latest.cend(); ++it)
    entries->append(it.value());
  std::sort(entries->begin(), entries->end(), [](const Entry &left, const Entry &right) {
    if (left.queuedAtMs != right.queuedAtMs)
      return left.queuedAtMs < right.queuedAtMs;
    if (left.originNodeId != right.originNodeId)
      return left.originNodeId < right.originNodeId;
    return left.operation.operationId < right.operation.operationId;
  });
  return true;
}

bool BookmarkOutbox::recoverLocalInFlight(QString *error) {
  QList<Entry> staged = m_entries;
  bool changed = false;
  for (Entry &entry : staged) {
    if (entry.originNodeId != m_nodeId || entry.status != BookmarkBridge::Status::Applying)
      continue;
    if (entry.operation.action == BookmarkBridge::Action::Create) {
      entry.status = BookmarkBridge::Status::OutcomeUnknown;
      entry.error = QStringLiteral("The application stopped after dispatch began. Chrome may "
                                   "have created this bookmark; automatic replay is unsafe.");
    } else {
      entry.status = BookmarkBridge::Status::Pending;
      entry.error = QStringLiteral("The application stopped during deletion. The exact Chrome "
                                   "bookmark identity will be checked again before retrying.");
    }
    changed = true;
  }
  return !changed || commit(std::move(staged), error);
}

bool BookmarkOutbox::appendEvent(const QList<Entry> &entries, QString *error) {
  if (entries.isEmpty())
    return true;
  if (!validNodeId(m_nodeId)) {
    if (error)
      *error = QStringLiteral("Bookmark journal has an invalid local machine ID.");
    return false;
  }
  for (const Entry &entry : entries) {
    if (!isLocalEntry(entry)) {
      if (error)
        *error = QStringLiteral("A machine cannot append another machine's bookmark event.");
      return false;
    }
  }
  if (!QDir().mkpath(m_journalDirectory)) {
    if (error)
      *error = QStringLiteral("Could not create bookmark journal directory: %1")
                   .arg(m_journalDirectory);
    return false;
  }

  QString lockDirectory = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
  if (lockDirectory.isEmpty())
    lockDirectory = QDir::tempPath();
  lockDirectory = QDir(lockDirectory).filePath(QStringLiteral("mymedia-bookmark-journal-locks"));
  if (!QDir().mkpath(lockDirectory)) {
    if (error)
      *error = QStringLiteral("Could not create the local bookmark journal lock directory.");
    return false;
  }
  const QByteArray lockKey = QCryptographicHash::hash(
                                 (QDir::cleanPath(m_journalDirectory) + QChar(0x1f) + m_nodeId)
                                     .toUtf8(),
                                 QCryptographicHash::Sha256)
                                 .toHex();
  QLockFile lock(QDir(lockDirectory).filePath(QString::fromLatin1(lockKey) +
                                               QStringLiteral(".lock")));
  if (!lock.tryLock(5000)) {
    if (error)
      *error = QStringLiteral("Could not lock the local bookmark journal: %1")
                   .arg(lock.error() == QLockFile::LockFailedError
                            ? QStringLiteral("another MyMedia process is writing")
                            : QStringLiteral("lock wait timed out"));
    return false;
  }

  QList<Entry> current;
  quint64 localSequence = 0;
  quint64 maxLamport = 0;
  QString journalError;
  if (!readJournal(&current, &localSequence, &maxLamport, &journalError)) {
    if (error)
      *error = journalError;
    return false;
  }
  QHash<QString, Entry> currentById;
  QHash<QString, Entry> memoryById;
  for (const Entry &entry : current)
    currentById.insert(entry.operation.operationId, entry);
  for (const Entry &entry : m_entries)
    memoryById.insert(entry.operation.operationId, entry);

  QList<Entry> toWrite;
  QSet<QString> seen;
  for (const Entry &entry : entries) {
    const QString id = entry.operation.operationId;
    if (seen.contains(id)) {
      if (error)
        *error = QStringLiteral("Bookmark event batch contains duplicate operation IDs.");
      return false;
    }
    seen.insert(id);
    QString validationError;
    if (!operationIsValidForStatus(entry, &validationError)) {
      if (error)
        *error = validationError;
      return false;
    }
    const auto persisted = currentById.constFind(id);
    if (persisted != currentById.cend()) {
      if (entryPayloadEqual(*persisted, entry))
        continue;
      const auto baseline = memoryById.constFind(id);
      if (baseline == memoryById.cend() || !entryPayloadEqual(*persisted, *baseline) ||
          !transitionAllowed(*persisted, entry)) {
        if (error)
          *error = QStringLiteral("Bookmark operation changed in another MyMedia process; "
                                  "reload and review the current event.");
        return false;
      }
    } else if (memoryById.contains(id)) {
      if (error)
        *error = QStringLiteral("Bookmark operation disappeared from its local event journal.");
      return false;
    }
    toWrite.append(entry);
  }
  if (toWrite.isEmpty())
    return true;
  if (localSequence >= 9'000'000'000'000'000ULL ||
      maxLamport >= 9'000'000'000'000'000ULL) {
    if (error)
      *error = QStringLiteral("Bookmark event journal clock is exhausted.");
    return false;
  }

  QJsonArray serializedEntries;
  for (const Entry &entry : toWrite)
    serializedEntries.append(entryToJson(entry));
  const QString eventId = QUuid::createUuid().toString(QUuid::WithoutBraces);
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const QJsonObject event{{QStringLiteral("schema_version"), 1},
                          {QStringLiteral("event_id"), eventId},
                          {QStringLiteral("node_id"), m_nodeId},
                          {QStringLiteral("sequence"), static_cast<double>(localSequence + 1)},
                          {QStringLiteral("lamport"), static_cast<double>(maxLamport + 1)},
                          {QStringLiteral("timestamp_ms"), static_cast<double>(now)},
                          {QStringLiteral("entries"), serializedEntries}};
  QByteArray line = QJsonDocument(event).toJson(QJsonDocument::Compact);
  if (line.size() > 16 * 1024 * 1024) {
    if (error)
      *error = QStringLiteral("Bookmark event exceeds the 16 MiB journal limit.");
    return false;
  }
  line.append('\n');

  const QString journalPath =
      QDir(m_journalDirectory).filePath(m_nodeId + QStringLiteral(".jsonl"));
  const bool newJournal = !QFileInfo::exists(journalPath);
  if (!newJournal) {
    QFile tailFile(journalPath);
    if (!tailFile.open(QIODevice::ReadWrite)) {
      if (error)
        *error = QStringLiteral("Could not inspect local bookmark journal: %1")
                     .arg(tailFile.errorString());
      return false;
    }
    const QByteArray existing = tailFile.readAll();
    if (tailFile.error() != QFileDevice::NoError) {
      if (error)
        *error = QStringLiteral("Could not inspect local bookmark journal: %1")
                     .arg(tailFile.errorString());
      return false;
    }
    if (!existing.isEmpty() && !existing.endsWith('\n')) {
      const qsizetype lastNewline = existing.lastIndexOf('\n');
      const qsizetype tailStart = lastNewline + 1;
      const QByteArray trailing = existing.mid(tailStart);
      QJsonParseError tailError;
      const QJsonDocument trailingDocument = QJsonDocument::fromJson(trailing, &tailError);
      if (tailError.error == QJsonParseError::NoError && trailingDocument.isObject()) {
        tailFile.close();
        QFile appendFile(journalPath);
        if (!appendFile.open(QIODevice::WriteOnly | QIODevice::Append) ||
            appendFile.write("\n", 1) != 1 || !appendFile.flush() ||
            !syncFile(appendFile.handle(), error, QStringLiteral("bookmark journal"))) {
          if (error && error->isEmpty())
            *error = QStringLiteral("Could not finish the last bookmark journal line.");
          return false;
        }
      } else {
        const QString backupPath = journalPath + QStringLiteral(".torn-") + eventId;
        QFile backup(backupPath);
        if (!backup.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
            backup.write(trailing) != trailing.size() || !backup.flush() ||
            !syncFile(backup.handle(), error, QStringLiteral("bookmark journal recovery copy"))) {
          if (error && error->isEmpty())
            *error = QStringLiteral("Could not preserve the incomplete bookmark journal tail.");
          return false;
        }
        backup.close();
        if (!tailFile.resize(tailStart) || !tailFile.flush() ||
            !syncFile(tailFile.handle(), error, QStringLiteral("bookmark journal repair"))) {
          if (error && error->isEmpty())
            *error = QStringLiteral("Could not isolate the incomplete bookmark journal tail.");
          return false;
        }
        tailFile.close();
      }
    } else {
      tailFile.close();
    }
  }

  QFile journal(journalPath);
  if (!journal.open(QIODevice::WriteOnly | QIODevice::Append)) {
    if (error)
      *error = QStringLiteral("Could not open bookmark journal for append: %1")
                   .arg(journal.errorString());
    return false;
  }
  const qint64 written = journal.write(line);
  if (written != line.size() || !journal.flush()) {
    if (error)
      *error = QStringLiteral("Could not append bookmark event: %1").arg(journal.errorString());
    return false;
  }
  if (!syncFile(journal.handle(), error, QStringLiteral("bookmark event journal")))
    return false;
  journal.close();
  if (newJournal) {
    const QByteArray encodedDirectory = QFile::encodeName(m_journalDirectory);
    const int directoryFd = ::open(encodedDirectory.constData(), O_RDONLY | O_DIRECTORY);
    if (directoryFd < 0 || !syncFile(directoryFd, error, QStringLiteral("bookmark journal directory"))) {
      if (directoryFd >= 0)
        ::close(directoryFd);
      return false;
    }
    ::close(directoryFd);
  }
  return true;
}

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
  QList<Entry> staged = m_entries;
  QHash<QString, Entry> known;
  for (const Entry &entry : staged)
    known.insert(entry.operation.operationId, entry);
  bool changed = false;
  for (const BookmarkBridge::Operation &operation : operations) {
    QString validationError;
    if (!operation.isValid(&validationError)) {
      if (error)
        *error = validationError;
      return false;
    }
    const auto existing = known.constFind(operation.operationId);
    if (existing != known.cend()) {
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
    staged.append(entry);
    known.insert(operation.operationId, entry);
    changed = true;
  }
  return !changed || commit(std::move(staged), error);
}

bool BookmarkOutbox::markApplying(const QStringList &operationIds, QString *error) {
  if (!m_usable)
    return false;
  const QSet<QString> ids(operationIds.begin(), operationIds.end());
  if (ids.isEmpty())
    return true;
  QList<Entry> staged = m_entries;
  QSet<QString> found;
  for (Entry &entry : staged) {
    if (!ids.contains(entry.operation.operationId))
      continue;
    if (!isLocalEntry(entry) || entry.status != BookmarkBridge::Status::Pending) {
      if (error)
        *error = QStringLiteral("Only pending bookmark operations can be dispatched.");
      return false;
    }
    entry.status = BookmarkBridge::Status::Applying;
    found.insert(entry.operation.operationId);
  }
  if (found != ids) {
    if (error)
      *error = QStringLiteral("The bookmark batch no longer matches the durable queue.");
    return false;
  }
  return commit(std::move(staged), error);
}

bool BookmarkOutbox::markUnanswered(const QStringList &operationIds, const QString &errorText,
                                    QString *error) {
  if (!m_usable)
    return false;
  const QSet<QString> ids(operationIds.begin(), operationIds.end());
  QList<Entry> staged = m_entries;
  bool changed = false;
  for (Entry &entry : staged) {
    if (!isLocalEntry(entry) || !ids.contains(entry.operation.operationId) ||
        entry.status != BookmarkBridge::Status::Applying)
      continue;
    if (entry.operation.action == BookmarkBridge::Action::Create) {
      entry.status = BookmarkBridge::Status::OutcomeUnknown;
    } else {
      // Replaying an identity-validated delete is safe: the extension receipt
      // and the full node identity prevent it from targeting a replacement.
      entry.status = BookmarkBridge::Status::Pending;
    }
    entry.error = errorText;
    changed = true;
  }
  return !changed || commit(std::move(staged), error);
}

bool BookmarkOutbox::retry(const QString &operationId, QString *error) {
  if (!m_usable)
    return false;
  QList<Entry> staged = m_entries;
  bool found = false;
  for (Entry &entry : staged) {
    if (!isLocalEntry(entry) || entry.operation.operationId != operationId)
      continue;
    if (entry.status != BookmarkBridge::Status::RetryableFailure) {
      if (error)
        *error = QStringLiteral("Only retryable bookmark failures can be retried automatically.");
      return false;
    }
    entry.status = BookmarkBridge::Status::Pending;
    entry.error.clear();
    found = true;
    break;
  }
  if (!found) {
    if (error)
      *error = QStringLiteral("Bookmark operation was not found.");
    return false;
  }
  return commit(std::move(staged), error);
}

bool BookmarkOutbox::resumeProfileMismatches(const QString &profileId, QString *error) {
  if (!m_usable || profileId.isEmpty())
    return false;
  QList<Entry> staged = m_entries;
  bool changed = false;
  for (Entry &entry : staged) {
    if (isLocalEntry(entry) && entry.status == BookmarkBridge::Status::ProfileMismatch &&
        entry.operation.profileId == profileId) {
      entry.status = BookmarkBridge::Status::Pending;
      entry.error.clear();
      changed = true;
    }
  }
  return !changed || commit(std::move(staged), error);
}

bool BookmarkOutbox::resumeRetryableFailures(const QString &profileId, QString *error) {
  if (!m_usable || profileId.isEmpty())
    return false;
  QList<Entry> staged = m_entries;
  bool changed = false;
  for (Entry &entry : staged) {
    if (isLocalEntry(entry) && entry.status == BookmarkBridge::Status::RetryableFailure &&
        entry.operation.profileId == profileId) {
      entry.status = BookmarkBridge::Status::Pending;
      entry.error.clear();
      changed = true;
    }
  }
  return !changed || commit(std::move(staged), error);
}

bool BookmarkOutbox::dismissUnresolved(const QString &operationId, QString *error) {
  if (!m_usable)
    return false;
  QList<Entry> staged = m_entries;
  bool found = false;
  for (Entry &entry : staged) {
    if (!isLocalEntry(entry) || entry.operation.operationId != operationId)
      continue;
    if (!isUnresolved(entry.status) || entry.status == BookmarkBridge::Status::Applying) {
      if (error)
        *error = QStringLiteral("This bookmark operation cannot be dismissed in its current state.");
      return false;
    }
    entry.status = BookmarkBridge::Status::Cancelled;
    entry.completedAtMs = QDateTime::currentMSecsSinceEpoch();
    entry.error = QStringLiteral("Dismissed by the user; this does not undo a Chrome mutation.");
    found = true;
    break;
  }
  if (!found) {
    if (error)
      *error = QStringLiteral("Bookmark operation was not found.");
    return false;
  }
  return commit(std::move(staged), error);
}

bool BookmarkOutbox::cancelUnsent(const QString &operationId, QString *error) {
  if (!m_usable)
    return false;
  QList<Entry> staged = m_entries;
  bool found = false;
  for (Entry &entry : staged) {
    if (!isLocalEntry(entry) || entry.operation.operationId != operationId)
      continue;
    if (entry.status != BookmarkBridge::Status::Pending) {
      if (error)
        *error = QStringLiteral("Only an operation that has not been dispatched can be cancelled.");
      return false;
    }
    entry.status = BookmarkBridge::Status::Cancelled;
    entry.completedAtMs = QDateTime::currentMSecsSinceEpoch();
    found = true;
    break;
  }
  if (!found) {
    if (error)
      *error = QStringLiteral("Bookmark operation was not found.");
    return false;
  }
  return commit(std::move(staged), error);
}

bool BookmarkOutbox::applyResult(const BookmarkBridge::Result &result,
                                 quint64 snapshotRevision, QString *error) {
  if (!m_usable)
    return false;
  QList<Entry> staged = m_entries;
  for (Entry &entry : staged) {
    if (!isLocalEntry(entry) || entry.operation.operationId != result.operationId)
      continue;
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
    return commit(std::move(staged), error);
  }
  return true;
}

bool BookmarkOutbox::reconcileSnapshot(const QString &profileId, quint64 revision,
                                        const QStringList &bookmarkIds, QString *error) {
  if (!m_usable || profileId.isEmpty())
    return false;
  const QSet<QString> present(bookmarkIds.begin(), bookmarkIds.end());
  QList<Entry> staged;
  staged.reserve(m_entries.size());
  bool changed = false;
  for (const Entry &entry : m_entries) {
    if (!isLocalEntry(entry) || entry.snapshotReconciled ||
        entry.operation.profileId != profileId || revision < entry.resultSnapshotRevision) {
      staged.append(entry);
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
      staged.append(std::move(conflict));
      changed = true;
      continue;
    }
    if (confirmedDelete || reconciledCreate ||
        (entry.status == BookmarkBridge::Status::AppliedMissing &&
         entry.operation.action == BookmarkBridge::Action::Create)) {
      Entry reconciled = entry;
      reconciled.snapshotReconciled = true;
      staged.append(std::move(reconciled));
      changed = true;
      continue;
    }
    staged.append(entry);
  }
  return !changed || commit(std::move(staged), error);
}

bool BookmarkOutbox::commit(QList<Entry> staged, QString *error) {
  if (!m_usable) {
    if (error)
      *error = m_lastError.isEmpty() ? QStringLiteral("Bookmark outbox is unavailable.")
                                     : m_lastError;
    return false;
  }
  QHash<QString, Entry> previous;
  QHash<QString, Entry> proposed;
  for (const Entry &entry : m_entries)
    previous.insert(entry.operation.operationId, entry);
  for (const Entry &entry : staged)
    proposed.insert(entry.operation.operationId, entry);
  if (proposed.size() != staged.size() || proposed.size() < previous.size()) {
    if (error)
      *error = QStringLiteral("Bookmark journal state cannot remove or duplicate operation IDs.");
    return false;
  }

  QList<Entry> changedEntries;
  for (const Entry &entry : staged) {
    const auto old = previous.constFind(entry.operation.operationId);
    if (old != previous.cend() && entryPayloadEqual(*old, entry))
      continue;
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
    if (old != previous.cend() && !transitionAllowed(*old, entry)) {
      if (error)
        *error = QStringLiteral("Bookmark operation state cannot move backward or change its "
                                "identity.");
      return false;
    }
    changedEntries.append(entry);
  }
  for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
    if (!proposed.contains(it.key())) {
      if (error)
        *error = QStringLiteral("Bookmark journal history is append-only; operation records "
                                "cannot be removed.");
      return false;
    }
  }

  QString writeError;
  if (!changedEntries.isEmpty() && !appendEvent(changedEntries, &writeError)) {
    m_lastError = writeError;
    m_usable = false;
    m_writeFailureSticky = true;
    if (error)
      *error = writeError;
    return false;
  }
  QList<Entry> refreshed;
  quint64 localSequence = 0;
  quint64 maxLamport = 0;
  if (!readJournal(&refreshed, &localSequence, &maxLamport, &writeError)) {
    m_lastError = writeError;
    m_usable = false;
    m_writeFailureSticky = true;
    if (error)
      *error = writeError;
    return false;
  }
  Q_UNUSED(localSequence);
  Q_UNUSED(maxLamport);
  QHash<QString, Entry> persisted;
  for (const Entry &entry : refreshed)
    persisted.insert(entry.operation.operationId, entry);
  for (const Entry &entry : changedEntries) {
    const auto current = persisted.constFind(entry.operation.operationId);
    if (current == persisted.cend() || !entryPayloadEqual(*current, entry)) {
      m_lastError = QStringLiteral("Bookmark event was appended but could not be verified.");
      m_usable = false;
      m_writeFailureSticky = true;
      if (error)
        *error = m_lastError;
      return false;
    }
  }
  m_entries = std::move(refreshed);
  m_lastError.clear();
  return true;
}
