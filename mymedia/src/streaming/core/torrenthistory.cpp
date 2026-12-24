#include "streaming/core/torrenthistory.h"
#include <common-qt/prelude.h>

#include <common-qt/json_store.h>

namespace {

QJsonObject fileToJson(const TorrentHistoryFile &file) {
  return QJsonObject{{QStringLiteral("id"), file.id},
                     {QStringLiteral("path"), file.path},
                     {QStringLiteral("length"), file.length}};
}

TorrentHistoryFile fileFromJson(const QJsonObject &object) {
  TorrentHistoryFile file;
  file.id = object.value(QStringLiteral("id")).toInt();
  file.path = object.value(QStringLiteral("path")).toString();
  file.length = object.value(QStringLiteral("length")).toInteger();
  return file;
}

bool sourceIsLocalFile(const QString &source) {
  if (source.startsWith(QStringLiteral("magnet:"), Qt::CaseInsensitive)) {
    return false;
  }
  return source.contains(QLatin1Char('/')) || source.endsWith(QStringLiteral(".torrent"),
                                                              Qt::CaseInsensitive);
}

}
bool TorrentHistoryEntry::isPlayable() const {
  if (hash.trimmed().isEmpty()) {
    return false;
  }
  if (source.trimmed().isEmpty() || !sourceIsLocalFile(source)) {
    return true;
  }
  return QFileInfo(source).isFile();
}

QString TorrentHistoryEntry::displayTitle() const {
  QString name = title.trimmed();
  if (!name.isEmpty()) {
    return name;
  }
  return hash;
}

QString TorrentHistory::defaultFilePath() {
  return CommonUi::JsonStore::hostConfigPath(QStringLiteral("mymedia"),
                                             QStringLiteral("torrent_history.json"));
}

QJsonObject TorrentHistory::toJson(const TorrentHistoryEntry &entry) {
  QJsonArray files;
  for (const TorrentHistoryFile &file : entry.files) {
    files.append(fileToJson(file));
  }
  QJsonObject object{
      {QStringLiteral("hash"), entry.hash},
      {QStringLiteral("title"), entry.title},
      {QStringLiteral("source"), entry.source},
      {QStringLiteral("item_id"), entry.itemID},
      {QStringLiteral("last_used"), entry.lastUsed.toUTC().toString(Qt::ISODate)},
      {QStringLiteral("total_size"), entry.totalSize},
      {QStringLiteral("last_file_id"), entry.lastFileID},
      {QStringLiteral("last_file_name"), entry.lastFileName},
      {QStringLiteral("last_season"), entry.lastSeason},
      {QStringLiteral("last_episode"), entry.lastEpisode},
      {QStringLiteral("files"), files},
  };
  if (entry.lastPosition.has_value()) {
    object.insert(QStringLiteral("last_position"), *entry.lastPosition);
  }
  return object;
}

TorrentHistoryEntry TorrentHistory::fromJson(const QJsonObject &object) {
  TorrentHistoryEntry entry;
  entry.hash = object.value(QStringLiteral("hash")).toString().trimmed();
  entry.title = object.value(QStringLiteral("title")).toString();
  entry.source = object.value(QStringLiteral("source")).toString();
  entry.itemID = object.value(QStringLiteral("item_id")).toString();
  entry.lastUsed = QDateTime::fromString(object.value(QStringLiteral("last_used")).toString(),
                                         Qt::ISODate);
  entry.totalSize = object.value(QStringLiteral("total_size")).toInteger();
  entry.lastFileID = object.value(QStringLiteral("last_file_id")).toInt();
  entry.lastFileName = object.value(QStringLiteral("last_file_name")).toString();
  entry.lastSeason = object.value(QStringLiteral("last_season")).toInt();
  entry.lastEpisode = object.value(QStringLiteral("last_episode")).toInt();
  const QJsonValue lastPosition = object.value(QStringLiteral("last_position"));
  if (lastPosition.isDouble()) {
    entry.lastPosition = lastPosition.toDouble();
  }
  const QJsonArray files = object.value(QStringLiteral("files")).toArray();
  for (const auto &value : files) {
    const TorrentHistoryFile file = fileFromJson(value.toObject());
    if (file.id > 0 && !file.path.isEmpty()) {
      entry.files.append(file);
    }
  }
  return entry;
}
