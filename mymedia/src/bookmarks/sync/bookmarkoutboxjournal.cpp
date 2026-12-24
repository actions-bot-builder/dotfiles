#include "bookmarks/sync/bookmarkoutbox.h"

#include "bookmarks/sync/bookmarkjournal.h"
#include <common-qt/json_store.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

using namespace BookmarkJournal;

QString BookmarkOutbox::localJournalPath() const {
  return QDir(m_journalDirectory).filePath(m_nodeId + QStringLiteral(".jsonl"));
}

QByteArray BookmarkOutbox::journalSignature() const {
  QByteArray signature;
  const QDir directory(m_journalDirectory);
  const QFileInfoList files = directory.entryInfoList({QStringLiteral("*.jsonl")}, QDir::Files,
                                                       QDir::Name);
  for (const QFileInfo &info : files) {
    signature += info.fileName().toUtf8();
    signature += '|';
    signature += QByteArray::number(info.size());
    signature += '|';
    signature += QByteArray::number(info.lastModified().toMSecsSinceEpoch());
    signature += '\n';
  }
  const bool localJournalExists = QFileInfo::exists(localJournalPath());
  if (!localJournalExists && !m_path.isEmpty() && QFileInfo::exists(m_path)) {
    const QFileInfo legacy(m_path);
    signature += "legacy|";
    signature += QByteArray::number(legacy.size());
    signature += '|';
    signature += QByteArray::number(legacy.lastModified().toMSecsSinceEpoch());
  } else {
    signature += localJournalExists ? "journal" : "nolegacy";
  }
  return signature;
}

bool BookmarkOutbox::reload(bool *changed) {
  if (changed)
    *changed = false;
  if (m_writeFailureSticky) {
    m_usable = false;
    return false;
  }
  const QByteArray signature = journalSignature();
  if (m_usable && m_signatureValid && signature == m_loadedSignature) {
    // The poll timer runs every two seconds; unchanged files must cost a few
    // stat calls, not a full replay of every history line.
    m_lastError.clear();
    return true;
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

  if (!QFileInfo::exists(localJournalPath()) && !m_path.isEmpty() && QFileInfo::exists(m_path)) {
    QList<Entry> legacyEntries;
    if (!loadLegacyEntries(&legacyEntries, &error)) {
      m_lastError = error;
      m_usable = false;
      return false;
    }
    if (!legacyEntries.isEmpty()) {
      QList<Entry> added;
      for (Entry entry : legacyEntries) {
        entry.originNodeId = m_nodeId;
        const qsizetype existingIndex =
            entryIndexById(m_entries, entry.operation.operationId);
        if (existingIndex >= 0) {
          if (m_entries.at(existingIndex).operation != entry.operation) {
            m_lastError = QStringLiteral("Legacy bookmark operation ID conflicts with a shared "
                                         "journal entry.");
            m_usable = false;
            return false;
          }
          continue;
        }
        added.append(std::move(entry));
      }
      if (!commit(std::move(added), &error)) {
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
  m_loadedSignature = journalSignature();
  m_signatureValid = true;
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
  QHash<QString, QByteArray> eventReceipts;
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
      // Keep only a digest of each receipt instead of the full historical
      // JSON event; the journal is replayed every poll, and the documents are
      // otherwise retained in RAM for the whole session.
      const QByteArray eventDigest = QCryptographicHash::hash(
          QJsonDocument(event).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
      const auto priorEvent = eventReceipts.constFind(eventId);
      if (priorEvent != eventReceipts.cend()) {
        if (*priorEvent != eventDigest) {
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
      eventReceipts.insert(eventId, eventDigest);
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
  std::sort(entries->begin(), entries->end(), entryLess);
  return true;
}

bool BookmarkOutbox::recoverLocalInFlight(QString *error) {
  QList<Entry> changed;
  for (const Entry &stored : std::as_const(m_entries)) {
    if (stored.originNodeId != m_nodeId || stored.status != BookmarkBridge::Status::Applying)
      continue;
    Entry entry = stored;
    if (entry.operation.action == BookmarkBridge::Action::Create) {
      entry.status = BookmarkBridge::Status::OutcomeUnknown;
      entry.error = QStringLiteral("The application stopped after dispatch began. Chrome may "
                                   "have created this bookmark; automatic replay is unsafe.");
    } else {
      entry.status = BookmarkBridge::Status::Pending;
      entry.error = QStringLiteral("The application stopped during deletion. The exact Chrome "
                                   "bookmark identity will be checked again before retrying.");
    }
    changed.append(std::move(entry));
  }
  return changed.isEmpty() || commit(std::move(changed), error);
}

bool BookmarkOutbox::appendEvent(const QList<Entry> &entries, QList<Entry> *refreshed,
                                 QString *error) {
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

  const auto lock = acquireLocalJournalLock(m_journalDirectory, m_nodeId, error);
  if (!lock)
    return false;

  QList<Entry> current;
  quint64 localSequence = 0;
  quint64 maxLamport = 0;
  QString journalError;
  if (!readJournal(&current, &localSequence, &maxLamport, &journalError)) {
    if (error)
      *error = journalError;
    return false;
  }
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
    const qsizetype persistedIndex = entryIndexById(current, id);
    if (persistedIndex >= 0) {
      const Entry &persisted = current.at(persistedIndex);
      if (entryPayloadEqual(persisted, entry))
        continue;
      const qsizetype baselineIndex = entryIndexById(m_entries, id);
      if (baselineIndex < 0 ||
          !entryPayloadEqual(persisted, m_entries.at(baselineIndex)) ||
          !transitionAllowed(persisted, entry)) {
        if (error)
          *error = QStringLiteral("Bookmark operation changed in another MyMedia process; "
                                  "reload and review the current event.");
        return false;
      }
    } else if (entryIndexById(m_entries, id) >= 0) {
      if (error)
        *error = QStringLiteral("Bookmark operation disappeared from its local event journal.");
      return false;
    }
    toWrite.append(entry);
  }
  if (toWrite.isEmpty()) {
    if (refreshed)
      *refreshed = current;
    return true;
  }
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

  const QString journalPath = localJournalPath();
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
  {
    QFile verify(journalPath);
    if (!verify.open(QIODevice::ReadOnly) || verify.size() < line.size()) {
      if (error)
        *error = QStringLiteral("Bookmark event was appended but could not be verified.");
      return false;
    }
    verify.seek(verify.size() - line.size());
    if (verify.readAll() != line) {
      if (error)
        *error = QStringLiteral("Bookmark event was appended but could not be verified.");
      return false;
    }
  }
  if (refreshed) {
    *refreshed = current;
    for (const Entry &entry : toWrite) {
      const qsizetype index = entryIndexById(*refreshed, entry.operation.operationId);
      if (index >= 0) {
        (*refreshed)[index] = entry;
      } else {
        refreshed->append(entry);
      }
    }
    std::sort(refreshed->begin(), refreshed->end(), entryLess);
  }
  return true;
}
