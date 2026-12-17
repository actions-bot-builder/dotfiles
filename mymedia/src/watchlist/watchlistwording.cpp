#include "watchlist/watchlistwording.h"

#include "core/config.h"

#include <common-qt/json_store.h>
#include <common-qt/prelude.h>
#include <QFileInfo>

namespace WatchlistWording {
namespace {

// Bump when the stored keys change: older builds then leave the file alone.
constexpr int kWordingRevision = 1;

QList<Mapping> s_reading;
QString s_filePath;
QList<Mapping> s_savedReading;
QString s_savedFilePath;
bool s_savedFileExists = false;
bool s_loaded = false;

QList<Mapping> parseMappings(const QJsonArray &array) {
  QList<Mapping> mappings;
  for (const auto &entry : array) {
    const QJsonObject object = entry.toObject();
    const QString from = object.value(QStringLiteral("from")).toString();
    const QString to = object.value(QStringLiteral("to")).toString();
    // An empty `from` would match everywhere, so it is ignored rather than
    // rewriting every badge.
    if (!from.isEmpty()) {
      mappings.append(Mapping{from, to});
    }
  }
  return mappings;
}

bool readEditableMappings(const QJsonObject &root, QList<Mapping> *mappings) {
  const QJsonValue readingValue = root.value(QStringLiteral("reading"));
  if (!readingValue.isArray()) {
    return false;
  }

  QList<Mapping> parsed;
  for (const auto &entry : readingValue.toArray()) {
    if (!entry.isObject()) {
      return false;
    }
    const QJsonObject object = entry.toObject();
    if (object.size() != 2 || !object.contains(QStringLiteral("from")) ||
        !object.contains(QStringLiteral("to")) ||
        !object.value(QStringLiteral("from")).isString() ||
        !object.value(QStringLiteral("to")).isString()) {
      return false;
    }
    const QString from = object.value(QStringLiteral("from")).toString();
    if (from.isEmpty()) {
      return false;
    }
    parsed.append({from, object.value(QStringLiteral("to")).toString()});
  }
  *mappings = std::move(parsed);
  return true;
}

QJsonArray toJsonArray(const QList<Mapping> &mappings) {
  QJsonArray array;
  for (const Mapping &mapping : mappings) {
    QJsonObject object;
    object.insert(QStringLiteral("from"), mapping.from);
    object.insert(QStringLiteral("to"), mapping.to);
    array.append(object);
  }
  return array;
}

bool persistMappings(const QList<Mapping> &mappings, const QString &filePath,
                     bool explicitReset) {
  const QString target = filePath.isEmpty() ? s_filePath : filePath;
  if (target.isEmpty()) {
    return false;
  }

  const bool sameLoadedPath = target == s_savedFilePath;
  if (!explicitReset && sameLoadedPath && s_savedFileExists && mappings == s_savedReading) {
    const QFileInfo info(target);
    if (!info.exists() && !info.isSymLink()) {
      return false;
    }
    QString error;
    const QJsonObject current = CommonUi::JsonStore::readObject(target, &error);
    return error.isEmpty() && CommonUi::JsonStore::dataRevision(current) <= kWordingRevision;
  }

  const QJsonArray array = toJsonArray(mappings);
  const bool saved = CommonUi::JsonStore::updateIf(
      target, [sameLoadedPath, explicitReset, &array](QJsonObject &root) {
        if (CommonUi::JsonStore::dataRevision(root) > kWordingRevision) {
          return false;
        }

        if (!explicitReset && !root.isEmpty()) {
          QList<Mapping> currentMappings;
          if (!readEditableMappings(root, &currentMappings)) {
            return false;
          }
          if (sameLoadedPath && s_savedFileExists && currentMappings != s_savedReading) {
            return false;
          }
        } else if (!explicitReset && sameLoadedPath && s_savedFileExists) {
          // A concurrent delete is not permission to recreate the stale file.
          return false;
        }

        root.insert(QStringLiteral("reading"), array);
        root.insert(QString::fromLatin1(CommonUi::JsonStore::kDataRevisionKey),
                    kWordingRevision);
        return true;
      });
  if (!saved) {
    return false;
  }

  s_savedReading = mappings;
  s_savedFilePath = target;
  s_savedFileExists = true;
  return true;
}

void ensureLoaded() {
  if (s_loaded) {
    return;
  }
  s_loaded = true;
  s_reading = defaultReadingMappings();
  s_filePath = defaultWordingFilePath();

  QFile file(s_filePath);
  s_savedFileExists = file.exists();
  s_savedFilePath = s_filePath;
  s_savedReading = s_reading;
  if (!file.exists()) {
    // Written out so the defaults can be edited, and so an upgrade that changes
    // them is visible rather than silently applied.
    save();
    return;
  }
  if (!file.open(QIODevice::ReadOnly)) {
    return;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  file.close();
  if (!doc.isObject()) {
    return;
  }
  const QJsonValue reading = doc.object().value(QStringLiteral("reading"));
  if (reading.isArray()) {
    s_reading = parseMappings(reading.toArray());
    s_savedReading = s_reading;
  }
}

}
QString defaultWordingFilePath() {
  return Config::defaultDataDir() + QStringLiteral("/watchlist_wording.json");
}

QList<Mapping> defaultReadingMappings() {
  // Order matters: each entry runs in turn, so the phrase that contains another
  // goes first ("Watched S{watched}" before any bare "Watched").
  return {
      {QStringLiteral("Watched S{watched}"), QStringLiteral("Read {watched} pages")},
      {QStringLiteral("S{latest} Aired"), QStringLiteral("{latest} pages total")},
      {QStringLiteral("Latest S{latest}"), QStringLiteral("{latest} pages total")},
      {QStringLiteral("WATCHING"), QStringLiteral("READING")},
      {QStringLiteral("REWATCH"), QStringLiteral("REREAD")},
      {QStringLiteral("Watching"), QStringLiteral("Reading")},
  };
}

QList<Mapping> readingMappings() {
  ensureLoaded();
  return s_reading;
}

bool load(const QString &filePath) {
  s_loaded = true;
  s_reading = defaultReadingMappings();
  if (!filePath.isEmpty()) {
    s_filePath = filePath;
  }
  if (s_filePath.isEmpty()) {
    s_filePath = defaultWordingFilePath();
  }

  QFile file(s_filePath);
  s_savedFileExists = file.exists();
  s_savedFilePath = s_filePath;
  s_savedReading = s_reading;
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  file.close();
  if (!doc.isObject()) {
    return false;
  }
  const QJsonValue reading = doc.object().value(QStringLiteral("reading"));
  if (!reading.isArray()) {
    return false;
  }
  s_reading = parseMappings(reading.toArray());
  s_savedReading = s_reading;
  return true;
}

bool save(const QString &filePath) {
  return persistMappings(s_reading, filePath, false);
}

bool resetToDefaults() {
  if (s_filePath.isEmpty()) {
    s_filePath = defaultWordingFilePath();
  }
  const QList<Mapping> defaults = defaultReadingMappings();
  if (!persistMappings(defaults, QString(), true)) {
    return false;
  }
  s_loaded = true;
  s_reading = defaults;
  return true;
}

bool isReadingMedia(const MediaItem &item) {
  return item.isReading();
}

QString applyToReading(const QString &text) {
  if (text.isEmpty()) {
    return text;
  }
  ensureLoaded();
  QString result = text;
  for (const Mapping &mapping : s_reading) {
    result.replace(mapping.from, mapping.to);
  }
  return result;
}

QString apply(const MediaItem &item, const QString &text) {
  if (!isReadingMedia(item)) {
    return text;
  }
  return applyToReading(text);
}

}
