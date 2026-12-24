#include "streaming/core/streamassignments.h"
#include <common-qt/prelude.h>

#include "core/models.h"
#include "watchorder/watchordermodels.h"

#include <common-qt/json_store.h>



// IMPORTANT:not worth moving into watchlistd.

namespace {

constexpr qint64 kCurrentAssignmentsVersion = 1;

QString normalizeFolder(QString folder) {
  folder = QDir::fromNativeSeparators(folder.trimmed());
  while (folder.startsWith(QLatin1Char('/'))) {
    folder.remove(0, 1);
  }
  while (folder.endsWith(QLatin1Char('/'))) {
    folder.chop(1);
  }
  return folder == QStringLiteral(".") ? QString() : folder;
}

bool hasSupportedAssignmentsVersion(const QJsonObject &root) {
  const QJsonValue version = root.value(QStringLiteral("version"));
  if (version.isUndefined()) {
    return true;
  }
  if (!version.isDouble()) {
    return false;
  }
  const qint64 number = version.toInteger(-1);
  return number >= 0 && number <= kCurrentAssignmentsVersion;
}

QList<StreamAssignment> assignmentsFromRoot(const QJsonObject &root) {
  QList<StreamAssignment> assignments;
  const QJsonArray entries = root.value(QStringLiteral("entries")).toArray();
  for (const QJsonValue &value : entries) {
    if (!value.isObject()) {
      continue;
    }
    const StreamAssignment assignment = StreamAssignmentStore::fromJson(value.toObject());
    if (assignment.isValid()) {
      assignments.append(assignment);
    }
  }
  std::sort(assignments.begin(), assignments.end(),
            [](const StreamAssignment &left, const StreamAssignment &right) {
              return left.updatedAt > right.updatedAt;
            });
  return assignments;
}

bool sameAssignmentKey(const QJsonObject &object, const StreamAssignment &assignment) {
  return object.value(QStringLiteral("item_id")).toString().trimmed().compare(
             assignment.itemID, Qt::CaseInsensitive) == 0 &&
         object.value(QStringLiteral("target")).toString().trimmed() == assignment.targetKey;
}

QJsonObject overlayKnownAssignmentFields(QJsonObject object,
                                         const StreamAssignment &assignment) {
  const QJsonObject encoded = StreamAssignmentStore::toJson(assignment);
  for (auto it = encoded.constBegin(); it != encoded.constEnd(); ++it) {
    object.insert(it.key(), it.value());
  }
  return object;
}

bool isSpecialFormat(const QString &format) {
  return format == QStringLiteral("MOVIE") || format == QStringLiteral("SPECIAL") ||
         format == QStringLiteral("OVA");
}

QString specialFormatLabel(const QString &format) {
  if (format == QStringLiteral("MOVIE")) {
    return QStringLiteral("Movie");
  }
  if (format == QStringLiteral("OVA")) {
    return QStringLiteral("OVA");
  }
  return QStringLiteral("Special");
}

}
bool StreamAssignment::isValid() const {
  return !itemID.trimmed().isEmpty() && !targetKey.trimmed().isEmpty() &&
         (!source.trimmed().isEmpty() || !hash.trimmed().isEmpty());
}

QString StreamAssignment::displayFolder() const {
  return folder.trimmed().isEmpty() ? QStringLiteral("whole torrent") : folder;
}

QString StreamAssignmentStore::defaultFilePath() {
  return CommonUi::JsonStore::hostConfigPath(QStringLiteral("mymedia"),
                                             QStringLiteral("stream_assignments.json"));
}

StreamAssignmentStore::StreamAssignmentStore(QString filePath) : m_path(std::move(filePath)) {
  reload();
}

void StreamAssignmentStore::reload() {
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
    qWarning().noquote() << "Invalid stream assignments entries in" << m_path;
    return;
  }
  m_entries = assignmentsFromRoot(root);
}

QList<StreamAssignment> StreamAssignmentStore::forItem(const QString &itemID) const {
  const QString wanted = itemID.trimmed();
  QList<StreamAssignment> matches;
  for (const StreamAssignment &assignment : m_entries) {
    if (assignment.itemID.compare(wanted, Qt::CaseInsensitive) == 0) {
      matches.append(assignment);
    }
  }
  return matches;
}

const StreamAssignment *StreamAssignmentStore::find(const QString &itemID,
                                                    const QString &targetKey) const {
  for (const StreamAssignment &assignment : m_entries) {
    if (assignment.itemID.compare(itemID.trimmed(), Qt::CaseInsensitive) == 0 &&
        assignment.targetKey == targetKey) {
      return &assignment;
    }
  }
  return nullptr;
}

bool StreamAssignmentStore::save(const StreamAssignment &assignment) {
  if (!assignment.isValid()) {
    return false;
  }
  StreamAssignment stored = assignment;
  stored.itemID = stored.itemID.trimmed();
  stored.targetKey = stored.targetKey.trimmed();
  stored.folder = normalizeFolder(stored.folder);
  stored.updatedAt = QDateTime::currentDateTimeUtc();
  QJsonObject committedRoot;
  const bool committed = CommonUi::JsonStore::updateIf(
      m_path, [&stored, &committedRoot](QJsonObject &root) {
        if (!hasSupportedAssignmentsVersion(root)) {
          return false;
        }
        const QJsonValue rawEntries = root.value(QStringLiteral("entries"));
        if (!rawEntries.isUndefined() && !rawEntries.isArray()) {
          return false;
        }

        QJsonObject preservedFields;
        QJsonArray entries;
        for (const QJsonValue &value : rawEntries.toArray()) {
          if (value.isObject() && sameAssignmentKey(value.toObject(), stored)) {
            const QJsonObject existing = value.toObject();
            for (auto it = existing.constBegin(); it != existing.constEnd(); ++it) {
              if (!preservedFields.contains(it.key())) {
                preservedFields.insert(it.key(), it.value());
              }
            }
          } else {
            entries.append(value);
          }
        }
        entries.prepend(overlayKnownAssignmentFields(preservedFields, stored));
        root.insert(QStringLiteral("version"), kCurrentAssignmentsVersion);
        root.insert(QStringLiteral("entries"), entries);
        committedRoot = root;
        return true;
      });
  if (!committed) {
    qWarning().noquote() << "Could not save stream assignments in" << m_path;
    return false;
  }
  m_entries = assignmentsFromRoot(committedRoot);
  return true;
}

bool StreamAssignmentStore::remove(const QString &itemID, const QString &targetKey) {
  const QString wantedItem = itemID.trimmed();
  const QString wantedTarget = targetKey.trimmed();
  if (wantedItem.isEmpty() || wantedTarget.isEmpty()) {
    return false;
  }
  QJsonObject committedRoot;
  const bool committed = CommonUi::JsonStore::updateIf(
      m_path, [&wantedItem, &wantedTarget, &committedRoot](QJsonObject &root) {
        if (!hasSupportedAssignmentsVersion(root)) {
          return false;
        }
        const QJsonValue rawEntries = root.value(QStringLiteral("entries"));
        if (!rawEntries.isUndefined() && !rawEntries.isArray()) {
          return false;
        }

        QJsonArray entries;
        for (const QJsonValue &value : rawEntries.toArray()) {
          const QJsonObject object = value.toObject();
          const bool matches = value.isObject() &&
                               object.value(QStringLiteral("item_id")).toString().trimmed().compare(
                                   wantedItem, Qt::CaseInsensitive) == 0 &&
                               object.value(QStringLiteral("target")).toString().trimmed() ==
                                   wantedTarget;
          if (!matches) {
            entries.append(value);
          }
        }
        root.insert(QStringLiteral("version"), kCurrentAssignmentsVersion);
        root.insert(QStringLiteral("entries"), entries);
        committedRoot = root;
        return true;
      });
  if (!committed) {
    qWarning().noquote() << "Could not remove stream assignment from" << m_path;
    return false;
  }
  m_entries = assignmentsFromRoot(committedRoot);
  return true;
}

QJsonObject StreamAssignmentStore::toJson(const StreamAssignment &assignment) {
  return QJsonObject{
      {QStringLiteral("item_id"), assignment.itemID},
      {QStringLiteral("target"), assignment.targetKey},
      {QStringLiteral("label"), assignment.label},
      {QStringLiteral("source"), assignment.source},
      {QStringLiteral("hash"), assignment.hash},
      {QStringLiteral("title"), assignment.title},
      {QStringLiteral("folder"), assignment.folder},
      {QStringLiteral("file_id"), assignment.fileID},
      {QStringLiteral("file_name"), assignment.fileName},
      {QStringLiteral("total_size"), assignment.totalSize},
      {QStringLiteral("updated_at"), assignment.updatedAt.toUTC().toString(Qt::ISODate)},
  };
}

StreamAssignment StreamAssignmentStore::fromJson(const QJsonObject &object) {
  StreamAssignment assignment;
  assignment.itemID = object.value(QStringLiteral("item_id")).toString().trimmed();
  assignment.targetKey = object.value(QStringLiteral("target")).toString().trimmed();
  assignment.label = object.value(QStringLiteral("label")).toString();
  assignment.source = object.value(QStringLiteral("source")).toString();
  assignment.hash = object.value(QStringLiteral("hash")).toString();
  assignment.title = object.value(QStringLiteral("title")).toString();
  assignment.folder = normalizeFolder(object.value(QStringLiteral("folder")).toString());
  assignment.fileID = object.value(QStringLiteral("file_id")).toInt();
  assignment.fileName = object.value(QStringLiteral("file_name")).toString();
  assignment.totalSize = object.value(QStringLiteral("total_size")).toInteger();
  assignment.updatedAt = QDateTime::fromString(
      object.value(QStringLiteral("updated_at")).toString(), Qt::ISODate);
  return assignment;
}

QString streamAssignmentSeasonKey(int season) {
  return QStringLiteral("season:%1").arg(season);
}

QString streamAssignmentAniListKey(quint64 anilistId) {
  return QStringLiteral("anilist:%1").arg(anilistId);
}

QList<StreamAssignmentTarget> streamAssignmentTargets(const MediaItem &item,
                                                      const WatchOrderRecord &record) {
  QList<StreamAssignmentTarget> targets;
  if (item.isTV()) {
    int seasons = std::max({static_cast<int>(item.totalUnits.value_or(0)),
                            static_cast<int>(item.progress.value_or(0)),
                            static_cast<int>(item.nextReleaseUnit.value_or(0)),
                            static_cast<int>(item.premiereStartedSeason.value_or(0)), 1});
    for (const WatchOrderStoredEntry &entry : record.entries) {
      seasons = std::max(seasons, entry.season);
    }
    targets.reserve(seasons + record.entries.size());
    for (int season = 1; season <= seasons; ++season) {
      targets.append(StreamAssignmentTarget{streamAssignmentSeasonKey(season),
                                            QStringLiteral("Season %1").arg(season), season,
                                            0, false});
    }

    QSet<quint64> seen;
    for (const WatchOrderStoredEntry &entry : record.entries) {
      if (entry.ignored || entry.node.id == 0 || !isSpecialFormat(entry.node.format) ||
          seen.contains(entry.node.id)) {
        continue;
      }
      seen.insert(entry.node.id);
      const QString title = entry.node.displayTitle();
      if (title.isEmpty()) {
        continue;
      }
      targets.append(StreamAssignmentTarget{
          streamAssignmentAniListKey(entry.node.id),
          QStringLiteral("%1 — %2").arg(specialFormatLabel(entry.node.format), title), 0,
          entry.node.id, true});
    }
  } else if (item.isMovie()) {
    targets.append(StreamAssignmentTarget{QStringLiteral("movie"), QStringLiteral("Movie"), 0,
                                          0, true});
  }
  return targets;
}

QString streamAssignmentFolderForFile(const QString &filePath) {
  const QString path = QDir::fromNativeSeparators(filePath);
  const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
  if (slash < 0) {
    return {};
  }
  return normalizeFolder(path.left(slash));
}

bool streamAssignmentFolderContains(const QString &folder, const QString &filePath) {
  const QString parent = normalizeFolder(folder);
  const QString path = QDir::fromNativeSeparators(filePath);
  if (parent.isEmpty()) {
    return true;
  }
  return path == parent || path.startsWith(parent + QLatin1Char('/'));
}

QStringList streamAssignmentFolders(const QList<TorrentFileInfo> &files) {
  QStringList folders;
  QSet<QString> seen;
  for (const TorrentFileInfo &file : files) {
    if (!TorrentStreamClient::isVideoFile(file.path)) {
      continue;
    }
    const QString folder = streamAssignmentFolderForFile(file.path);
    if (!seen.contains(folder)) {
      seen.insert(folder);
      folders.append(folder);
    }
  }
  std::sort(folders.begin(), folders.end(),
            [](const QString &left, const QString &right) {
              if (left.isEmpty() != right.isEmpty()) {
                return left.isEmpty();
              }
              return left.compare(right, Qt::CaseInsensitive) < 0;
            });
  return folders;
}

StreamAssignment streamAssignmentFromFolder(const QString &itemID,
                                            const StreamAssignmentTarget &target,
                                            const QString &source, const QString &hash,
                                            const QString &title, const QString &folder,
                                            const QList<TorrentFileInfo> &files) {
  StreamAssignment assignment;
  assignment.itemID = itemID.trimmed();
  assignment.targetKey = target.key.trimmed();
  assignment.label = target.label;
  assignment.source = source.trimmed();
  assignment.hash = hash.trimmed();
  assignment.title = title.trimmed();
  assignment.folder = normalizeFolder(folder);
  assignment.updatedAt = QDateTime::currentDateTimeUtc();
  if (assignment.itemID.isEmpty() || assignment.targetKey.isEmpty() ||
      (assignment.source.isEmpty() && assignment.hash.isEmpty())) {
    return {};
  }

  QList<TorrentFileInfo> videos;
  qint64 total = 0;
  for (const TorrentFileInfo &file : files) {
    if (!streamAssignmentFolderContains(assignment.folder, file.path)) {
      continue;
    }
    total += file.length;
    if (TorrentStreamClient::isVideoFile(file.path)) {
      videos.append(file);
    }
  }
  if (videos.isEmpty()) {
    return {};
  }
  assignment.totalSize = total;
  if (videos.size() == 1) {
    assignment.fileID = videos.first().id;
    assignment.fileName = videos.first().path;
  }
  return assignment;
}

QList<TorrentFileInfo> streamAssignmentFiles(const QString &folder,
                                             const QList<TorrentFileInfo> &files) {
  QList<TorrentFileInfo> matches;
  for (const TorrentFileInfo &file : files) {
    if (TorrentStreamClient::isVideoFile(file.path) &&
        streamAssignmentFolderContains(folder, file.path)) {
      matches.append(file);
    }
  }
  std::sort(matches.begin(), matches.end(),
            [](const TorrentFileInfo &left, const TorrentFileInfo &right) {
              return left.path.compare(right.path, Qt::CaseInsensitive) < 0;
            });
  return matches;
}

StreamAssignment streamAssignmentFromFile(const QString &itemID,
                                          const StreamAssignmentTarget &target,
                                          const QString &source, const QString &hash,
                                          const QString &title, const QString &folder,
                                          int fileID, const QList<TorrentFileInfo> &files) {
  StreamAssignment assignment;
  assignment.itemID = itemID.trimmed();
  assignment.targetKey = target.key.trimmed();
  assignment.label = target.label;
  assignment.source = source.trimmed();
  assignment.hash = hash.trimmed();
  assignment.title = title.trimmed();
  assignment.folder = normalizeFolder(folder);
  assignment.updatedAt = QDateTime::currentDateTimeUtc();
  if (assignment.itemID.isEmpty() || assignment.targetKey.isEmpty() ||
      (assignment.source.isEmpty() && assignment.hash.isEmpty()) || fileID <= 0) {
    return {};
  }

  for (const TorrentFileInfo &file : files) {
    if (file.id != fileID) {
      continue;
    }
    if (!TorrentStreamClient::isVideoFile(file.path) ||
        !streamAssignmentFolderContains(assignment.folder, file.path)) {
      return {};
    }
    assignment.fileID = file.id;
    assignment.fileName = file.path;
    assignment.totalSize = file.length;
    return assignment;
  }
  return {};
}
