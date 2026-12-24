#include "streaming/core/torrenthistory.h"
#include <common-qt/prelude.h>

#include <common-qt/json_store.h>

namespace {

constexpr int kMaxEntries = 100;
constexpr qint64 kCurrentHistoryVersion = 1;

QJsonObject fileToJson(const TorrentHistoryFile &file) {
  return QJsonObject{{QStringLiteral("id"), file.id},
                     {QStringLiteral("path"), file.path},
                     {QStringLiteral("length"), file.length}};
}

bool hasSupportedHistoryVersion(const QJsonObject &root) {
  const QJsonValue version = root.value(QStringLiteral("version"));
  if (version.isUndefined()) {
    return true;
  }
  if (!version.isDouble()) {
    return false;
  }
  const qint64 number = version.toInteger(-1);
  return number >= 0 && number <= kCurrentHistoryVersion;
}

bool isHistoryEntry(const QJsonValue &value) {
  return value.isObject() &&
         !value.toObject().value(QStringLiteral("hash")).toString().trimmed().isEmpty();
}

QList<TorrentHistoryEntry> historyEntriesFromRoot(const QJsonObject &root) {
  QList<TorrentHistoryEntry> entries;
  const QJsonArray rawEntries = root.value(QStringLiteral("entries")).toArray();
  for (const auto &value : rawEntries) {
    if (!value.isObject()) {
      continue;
    }
    TorrentHistoryEntry entry = TorrentHistory::fromJson(value.toObject());
    if (!entry.hash.isEmpty()) {
      entries.append(entry);
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const TorrentHistoryEntry &left, const TorrentHistoryEntry &right) {
              return left.lastUsed > right.lastUsed;
            });
  return entries;
}

bool hasMatchingHistoryHash(const QJsonObject &object, const QString &hash) {
  return object.value(QStringLiteral("hash")).toString().trimmed().compare(
             hash, Qt::CaseInsensitive) == 0;
}

bool mergeHistoryEntryFields(QJsonObject existing, const TorrentHistoryEntry &entry,
                             QJsonObject *merged) {
  const QJsonValue rawFiles = existing.value(QStringLiteral("files"));
  if (!rawFiles.isUndefined() && !rawFiles.isArray()) {
    return false;
  }

  QJsonArray files = rawFiles.toArray();
  for (const TorrentHistoryFile &file : entry.files) {
    bool matched = false;
    for (qsizetype index = 0; index < files.size(); ++index) {
      const QJsonValue value = files.at(index);
      if (!value.isObject() || value.toObject().value(QStringLiteral("id")).toInt() != file.id) {
        continue;
      }
      QJsonObject fileObject = value.toObject();
      const QJsonObject encoded = fileToJson(file);
      for (auto it = encoded.constBegin(); it != encoded.constEnd(); ++it) {
        fileObject.insert(it.key(), it.value());
      }
      files.replace(index, fileObject);
      matched = true;
      break;
    }
    if (!matched) {
      files.append(fileToJson(file));
    }
  }

  QJsonObject encoded = TorrentHistory::toJson(entry);
  encoded.insert(QStringLiteral("files"), files);
  existing.remove(QStringLiteral("last_position"));
  for (auto it = encoded.constBegin(); it != encoded.constEnd(); ++it) {
    existing.insert(it.key(), it.value());
  }
  *merged = std::move(existing);
  return true;
}

QJsonArray boundedHistoryEntries(const QJsonArray &entries) {
  QJsonArray bounded;
  int knownEntryCount = 0;
  for (const auto &value : entries) {
    if (isHistoryEntry(value)) {
      if (knownEntryCount == kMaxEntries) {
        continue;
      }
      ++knownEntryCount;
    }
    bounded.append(value);
  }
  return bounded;
}

}

TorrentHistory::TorrentHistory(QString filePath) : m_path(std::move(filePath)) {
  reload();
}

void TorrentHistory::reload() {
  const QFileInfo info(m_path);
  if (!info.exists() && !info.isSymLink()) {
    m_entries.clear();
    return;
  }
  QString error;
  const QJsonObject root = CommonUi::JsonStore::readObject(m_path, &error);
  if (!error.isEmpty()) {
    qWarning().noquote() << error;
    return;
  }
  const QJsonValue rawEntries = root.value(QStringLiteral("entries"));
  if (!rawEntries.isUndefined() && !rawEntries.isArray()) {
    qWarning().noquote() << "Invalid torrent history entries in" << m_path;
    return;
  }
  m_entries = historyEntriesFromRoot(root);
}

bool TorrentHistory::remember(const TorrentHistoryEntry &entry) {
  if (entry.hash.trimmed().isEmpty()) {
    return false;
  }
  TorrentHistoryEntry stored = entry;
  stored.hash = stored.hash.trimmed().toLower();
  if (!stored.lastUsed.isValid()) {
    stored.lastUsed = QDateTime::currentDateTimeUtc();
  }
  QJsonObject committedRoot;
  bool canMergeEntry = true;
  const bool committed = CommonUi::JsonStore::updateIf(
      m_path, [&stored, &committedRoot, &canMergeEntry](QJsonObject &root) {
        if (!hasSupportedHistoryVersion(root)) {
          return false;
        }
        const QJsonValue rawEntries = root.value(QStringLiteral("entries"));
        if (!rawEntries.isUndefined() && !rawEntries.isArray()) {
          return false;
        }

        QJsonObject preservedFields;
        QJsonArray combinedFileRows;
        bool hadFileRows = false;
        bool matched = false;
        QJsonArray entries;
        for (const auto &value : rawEntries.toArray()) {
          if (value.isObject() && hasMatchingHistoryHash(value.toObject(), stored.hash)) {
            const QJsonObject existing = value.toObject();
            for (auto it = existing.constBegin(); it != existing.constEnd(); ++it) {
              if (it.key() == QStringLiteral("files")) {
                if (!it.value().isArray()) {
                  canMergeEntry = false;
                  return false;
                }
                hadFileRows = true;
                for (const auto &file : it.value().toArray()) {
                  combinedFileRows.append(file);
                }
              } else if (!preservedFields.contains(it.key())) {
                preservedFields.insert(it.key(), it.value());
              }
            }
            matched = true;
          } else {
            entries.append(value);
          }
        }
        if (hadFileRows) {
          preservedFields.insert(QStringLiteral("files"), combinedFileRows);
        }
        QJsonObject merged;
        if (matched && !mergeHistoryEntryFields(preservedFields, stored, &merged)) {
          canMergeEntry = false;
          return false;
        }
        if (!matched) {
          merged = toJson(stored);
        }
        entries.prepend(merged);
        root.insert(QStringLiteral("version"), kCurrentHistoryVersion);
        root.insert(QStringLiteral("entries"), boundedHistoryEntries(entries));
        committedRoot = root;
        return true;
      });
  if (!committed) {
    qWarning().noquote() << (canMergeEntry ? "Could not save torrent history in"
                                           : "Could not preserve malformed torrent history in")
                        << m_path;
    return false;
  }
  m_entries = historyEntriesFromRoot(committedRoot);
  return true;
}

bool TorrentHistory::remove(const QString &hash) {
  const QString wanted = hash.trimmed();
  if (wanted.isEmpty()) {
    return false;
  }
  const QFileInfo info(m_path);
  if (!info.exists() && !info.isSymLink()) {
    m_entries.clear();
    return true;
  }
  QJsonObject committedRoot;
  const bool committed = CommonUi::JsonStore::updateIf(
      m_path, [&wanted, &committedRoot](QJsonObject &root) {
        if (!hasSupportedHistoryVersion(root)) {
          return false;
        }
        const QJsonValue rawEntries = root.value(QStringLiteral("entries"));
        if (!rawEntries.isUndefined() && !rawEntries.isArray()) {
          return false;
        }
        QJsonArray entries;
        for (const auto &value : rawEntries.toArray()) {
          if (value.isObject() && hasMatchingHistoryHash(value.toObject(), wanted)) {
            continue;
          }
          entries.append(value);
        }
        root.insert(QStringLiteral("version"), kCurrentHistoryVersion);
        root.insert(QStringLiteral("entries"), entries);
        committedRoot = root;
        return true;
      });
  if (!committed) {
    qWarning().noquote() << "Could not remove torrent history entry from" << m_path;
    return false;
  }
  m_entries = historyEntriesFromRoot(committedRoot);
  return true;
}

bool TorrentHistory::clear() {
  const QFileInfo info(m_path);
  if (!info.exists() && !info.isSymLink()) {
    m_entries.clear();
    return true;
  }
  const bool committed = CommonUi::JsonStore::updateIf(
      m_path, [](QJsonObject &root) {
        if (!hasSupportedHistoryVersion(root)) {
          return false;
        }
        const QJsonValue rawEntries = root.value(QStringLiteral("entries"));
        if (!rawEntries.isUndefined() && !rawEntries.isArray()) {
          return false;
        }
        root.insert(QStringLiteral("version"), kCurrentHistoryVersion);
        root.insert(QStringLiteral("entries"), QJsonArray{});
        return true;
      });
  if (!committed) {
    qWarning().noquote() << "Could not clear torrent history in" << m_path;
    return false;
  }
  m_entries.clear();
  return true;
}
