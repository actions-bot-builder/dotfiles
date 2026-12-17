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
  const QJsonObject root = JsonStore::read(configPath(appId));
  QList<EqualizerPreset> presets;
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
  const QList<EqualizerPreset> customs = custom(appId);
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
  const QString wanted = normalizedName(name);
  if (wanted.isEmpty()) {
    return false;
  }
  for (const EqualizerPreset &preset : all(appId)) {
    if (normalizedName(preset.name) == wanted) {
      return true;
    }
  }
  return false;
}

bool save(const EqualizerPreset &preset, const QString &appId) {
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

  QList<EqualizerPreset> presets = custom(appId);
  bool replaced = false;
  for (EqualizerPreset &existing : presets) {
    if (normalizedName(existing.name) == normalizedName(name)) {
      existing = preset;
      existing.name = name;
      replaced = true;
      break;
    }
  }
  if (!replaced) {
    EqualizerPreset stored = preset;
    stored.name = name;
    presets.append(stored);
  }

  QJsonArray array;
  for (const EqualizerPreset &stored : presets) {
    QJsonObject object;
    object.insert(QStringLiteral("name"), stored.name);
    object.insert(QStringLiteral("preamp"), stored.preampDb);
    object.insert(QStringLiteral("gains"), gainsToJson(stored.gains));
    array.append(object);
  }
  QJsonObject root;
  root.insert(QStringLiteral("presets"), array);
  return JsonStore::write(configPath(appId), root);
}

QString exportStatePath(const QString &appId) { return downloadStatePath(appId); }

QString exportDir(const QString &appId) {
  QString stored =
      JsonStore::read(downloadStatePath(appId)).value(QStringLiteral("export_dir")).toString();
  if (!stored.isEmpty()) {
    return stored;
  }
  const QString music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
  return music.isEmpty() ? QDir::homePath() : music;
}

void setExportDir(const QString &dir, const QString &appId) {
  if (dir.isEmpty()) {
    return;
  }
  QJsonObject root;
  root.insert(QStringLiteral("export_dir"), dir);
  JsonStore::write(downloadStatePath(appId), root);
}

} // namespace EqualizerPresets

} // namespace CommonUi
