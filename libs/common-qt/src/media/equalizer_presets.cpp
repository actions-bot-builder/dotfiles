#include "common-qt/equalizer_presets.h"

#include "common-qt/json_store.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>
#include <QtMath>

#include <utility>

namespace CommonUi {

namespace {

QString normalizedName(const QString &name) { return name.trimmed().toCaseFolded(); }

QString downloadStatePath(const QString &appId) {
  return JsonStore::cacheDir(appId) + QLatin1Char('/') +
         JsonStore::hostName() + QStringLiteral("_download.json");
}

constexpr int kExportStateDataRevision = 1;

QJsonArray gainsToJson(const QList<double> &gains) {
  QJsonArray array;
  for (const double gain : gains) {
    array.append(gain);
  }
  return array;
}

bool readPreset(const QJsonObject &object, EqualizerPreset *preset) {
  if (!preset) {
    return false;
  }
  EqualizerPreset candidate;
  candidate.name = object.value(QStringLiteral("name")).toString().trimmed();
  candidate.preampDb = object.value(QStringLiteral("preamp")).toDouble();
  const QJsonArray gains = object.value(QStringLiteral("gains")).toArray();
  for (const QJsonValue value : gains) {
    if (!value.isDouble() || !qIsFinite(value.toDouble())) {
      return false;
    }
    candidate.gains.append(value.toDouble());
  }
  if (candidate.name.isEmpty() || candidate.gains.size() != equalizerBands().size() ||
      !qIsFinite(candidate.preampDb)) {
    return false;
  }
  *preset = std::move(candidate);
  return true;
}

} // namespace

namespace EqualizerPresets {

QString defaultAppId() {
  const QString name = QCoreApplication::applicationName().trimmed();
  return name.isEmpty() ? QStringLiteral("commonui") : name;
}

QList<EqualizerPreset> builtIn() {
  return {
      {QStringLiteral("Default"), 0.0, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
      {QStringLiteral("Classic"), 0.0, {0, 0, 0, 0, 0, 0, -2, -2, -2, -4}},
      {QStringLiteral("Dance"), 0.0, {5, 7, 6, 0, 0, -5, -5, 0, 5, 5}},
      {QStringLiteral("Club"), 0.0, {0, 0, 8, 5, 5, 5, 3, 0, 0, 0}},
      {QStringLiteral("Full bass"), 0.0, {10, 10, 10, 6, 4, 0, -2, -4, -6, -8}},
      {QStringLiteral("Full bass treble"), 0.0, {6, 6, 6, 3, 0, -3, -3, 0, 4, 6}},
      {QStringLiteral("Full treble"), 0.0, {-8, -7, -6, -3, 0, 3, 6, 8, 9, 10}},
      {QStringLiteral("Laptop speakers"), 0.0, {4, 4, 4, 2, 0, -2, -2, -1, 2, 4}},
      {QStringLiteral("Large hall"), 0.0, {6, 6, 4, 2, -2, -2, -2, 2, 4, 4}},
      {QStringLiteral("Live"), 0.0, {-2, 0, 2, 3, 3, 3, 2, 1, 1, 1}},
      {QStringLiteral("Party Pop"), 0.0, {4, 5, 5, 3, 0, -2, -2, -1, 2, 3}},
      {QStringLiteral("Reggae"), 0.0, {0, 0, 4, 4, 0, 0, -4, -4, 0, 0}},
      {QStringLiteral("Rock"), 0.0, {6, 5, 3, -1, -2, 2, 5, 6, 6, 6}},
      {QStringLiteral("Ska"), 0.0, {-3, -4, -4, -2, 2, 3, 5, 5, 5, 3}},
      {QStringLiteral("Soft"), 0.0, {2, 1, 0, -1, 0, 2, 4, 5, 5, 5}},
      {QStringLiteral("Soft rock"), 0.0, {2, 2, 1, 0, -1, 0, 3, 4, 4, 4}},
      {QStringLiteral("Techno rock"), 0.0, {5, 4, 0, -2, -2, 0, 3, 5, 4, 5}},
  };
}

QString configPath(const QString &appId) {
  return JsonStore::configPath(appId, QStringLiteral("equalizer_presets.json"));
}

QList<EqualizerPreset> custom(const QString &appId) {
  return customFromFile(configPath(appId));
}

QList<EqualizerPreset> customFromFile(const QString &path) {
  QString error;
  const QJsonObject root = JsonStore::readObject(path, &error);
  QList<EqualizerPreset> presets;
  if (!error.isEmpty()) {
    return presets;
  }
  const QJsonArray array = root.value(QStringLiteral("presets")).toArray();
  for (const QJsonValue value : array) {
    EqualizerPreset preset;
    if (value.isObject() && readPreset(value.toObject(), &preset)) {
      presets.append(preset);
    }
  }
  return presets;
}

QList<EqualizerPreset> all(const QString &appId) {
  return allFromFile(configPath(appId));
}

QList<EqualizerPreset> allFromFile(const QString &path) {
  const QList<EqualizerPreset> customs = customFromFile(path);
  QList<EqualizerPreset> presets;
  for (const EqualizerPreset &preset : builtIn()) {
    bool shadowed = false;
    for (const EqualizerPreset &customPreset : customs) {
      if (normalizedName(customPreset.name) == normalizedName(preset.name)) {
        shadowed = true;
        break;
      }
    }
    if (!shadowed) {
      presets.append(preset);
    }
  }
  presets.append(customs);
  return presets;
}

bool contains(const QString &name, const QString &appId) {
  return containsInFile(name, configPath(appId));
}

bool containsInFile(const QString &name, const QString &path) {
  const QString wanted = normalizedName(name);
  if (wanted.isEmpty()) {
    return false;
  }
  for (const EqualizerPreset &preset : allFromFile(path)) {
    if (normalizedName(preset.name) == wanted) {
      return true;
    }
  }
  return false;
}

bool save(const EqualizerPreset &preset, const QString &appId) {
  return saveToFile(preset, configPath(appId));
}

bool saveToFile(const EqualizerPreset &preset, const QString &path) {
  const QString name = preset.name.trimmed();
  if (name.isEmpty() || normalizedName(name) == QLatin1String("default") ||
      preset.gains.size() != equalizerBands().size() || !qIsFinite(preset.preampDb)) {
    return false;
  }
  for (const double gain : preset.gains) {
    if (!qIsFinite(gain)) {
      return false;
    }
  }

  return JsonStore::updateIf(path, [&preset, &name](QJsonObject &root) {
    if (JsonStore::dataRevision(root) > kDataRevision) {
      return false;
    }

    QJsonArray array = root.value(QStringLiteral("presets")).toArray();
    bool replaced = false;
    for (qsizetype index = 0; index < array.size(); ++index) {
      if (!array.at(index).isObject()) {
        continue;
      }
      QJsonObject object = array.at(index).toObject();
      EqualizerPreset existing;
      if (!readPreset(object, &existing) ||
          normalizedName(existing.name) != normalizedName(name)) {
        continue;
      }
      object.insert(QStringLiteral("name"), name);
      object.insert(QStringLiteral("preamp"), preset.preampDb);
      object.insert(QStringLiteral("gains"), gainsToJson(preset.gains));
      array.replace(index, object);
      replaced = true;
      break;
    }
    if (!replaced) {
      QJsonObject object;
      object.insert(QStringLiteral("name"), name);
      object.insert(QStringLiteral("preamp"), preset.preampDb);
      object.insert(QStringLiteral("gains"), gainsToJson(preset.gains));
      array.append(object);
    }
    root.insert(QStringLiteral("presets"), array);
    root.insert(QLatin1String(JsonStore::kDataRevisionKey), kDataRevision);
    return true;
  });
}

QString exportStatePath(const QString &appId) { return downloadStatePath(appId); }

QString exportDir(const QString &appId, const QString &fallbackDirectory) {
  QString error;
  const QJsonObject state = JsonStore::readObject(downloadStatePath(appId), &error);
  QString stored = error.isEmpty()
                       ? state.value(QStringLiteral("export_dir")).toString()
                       : QString();
  if (!stored.isEmpty()) {
    return stored;
  }
  if (!fallbackDirectory.isEmpty()) {
    return fallbackDirectory;
  }
  const QString music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
  return music.isEmpty() ? QDir::homePath() : music;
}

bool setExportDir(const QString &dir, const QString &appId) {
  if (dir.isEmpty()) {
    return false;
  }
  return JsonStore::updateIf(downloadStatePath(appId), [&dir](QJsonObject &root) {
    if (JsonStore::dataRevision(root) > kExportStateDataRevision) {
      return false;
    }
    root.insert(QStringLiteral("export_dir"), dir);
    root.insert(QLatin1String(JsonStore::kDataRevisionKey), kExportStateDataRevision);
    return true;
  });
}

} // namespace EqualizerPresets

} // namespace CommonUi
