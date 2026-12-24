#pragma once

#include "bookmarks/sync/bookmarkoutbox.h"

#include <common-qt/file_lock.h>

#include <optional>

/// Serialization, validation and file-locking helpers for the shared bookmark
/// event journal. Kept separate from BookmarkOutbox's materialized store so the
/// on-disk format rules live in one place.
namespace BookmarkJournal {

bool readNonNegativeInteger(const QJsonValue &value, qint64 *out);
/// Index of the entry with this operation id, or -1 when it is absent.
inline qsizetype entryIndexById(const QList<BookmarkOutbox::Entry> &entries,
                                const QString &operationId) {
  for (qsizetype i = 0; i < entries.size(); ++i) {
    if (entries.at(i).operation.operationId == operationId) {
      return i;
    }
  }
  return -1;
}
QJsonObject bookmarkToJson(const CommonUi::BookmarkItem &bookmark,
                           const QJsonObject &futureFields = {});
bool terminalStatus(BookmarkBridge::Status status);
QJsonObject entryToJson(const BookmarkOutbox::Entry &entry);
bool parseEntry(const QJsonObject &object, const QString &originNodeId, bool legacySchema,
                BookmarkOutbox::Entry *entry, QString *error);
bool validNodeId(const QString &nodeId);
bool entryPayloadEqual(const BookmarkOutbox::Entry &left, const BookmarkOutbox::Entry &right);
bool operationIsValidForStatus(const BookmarkOutbox::Entry &entry, QString *error);
bool transitionAllowed(const BookmarkOutbox::Entry &previous, const BookmarkOutbox::Entry &next);
bool entryLess(const BookmarkOutbox::Entry &left, const BookmarkOutbox::Entry &right);
bool syncFile(int fileDescriptor, QString *error, const QString &description);
std::optional<CommonUi::FileLock> acquireLocalJournalLock(const QString &journalDirectory,
                                                          const QString &nodeId,
                                                          QString *error);

} // namespace BookmarkJournal
