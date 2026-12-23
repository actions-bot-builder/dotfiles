#pragma once

#include "audio_effects.h"

#include <QList>
#include <QString>

namespace CommonUi {

/// One named equalizer setting. Pitch and tempo are live performance controls,
/// not part of a preset.
struct EqualizerPreset {
  QString name;
  double preampDb = 0.0;
  QList<double> gains;
};

namespace EqualizerPresets {

inline constexpr int kDataRevision = 1;

/// Config/cache scope used when a caller does not name one: the running
/// application's name, so an app that does not override it still reads and
/// writes its own `~/.config/<app>/equalizer_presets.json`.
QString defaultAppId();

/// The presets every install ships, in menu order. "Default" is the flat one.
QList<EqualizerPreset> builtIn();

/// Presets saved by the user in this machine's config, in save order.
QList<EqualizerPreset> custom(const QString &appId = defaultAppId());

/// File-scoped forms keep hosts and tests on the same validated storage path.
QList<EqualizerPreset> customFromFile(const QString &path);

/// Built-ins followed by the user's presets.
QList<EqualizerPreset> all(const QString &appId = defaultAppId());
QList<EqualizerPreset> allFromFile(const QString &path);

/// True when `name` is a built-in name or an existing custom preset (the two
/// cases where saving would shadow or replace something).
bool contains(const QString &name, const QString &appId = defaultAppId());
bool containsInFile(const QString &name, const QString &path);

/// Stores `preset` under its name, replacing a custom preset of that name.
/// False when the preset is malformed or the file cannot be written.
bool save(const EqualizerPreset &preset, const QString &appId = defaultAppId());
bool saveToFile(const EqualizerPreset &preset, const QString &path);

/// `equalizer_presets.json` under `appId`'s config directory.
QString configPath(const QString &appId = defaultAppId());

/// Folder the last download was saved to, remembered per machine under the
/// cache (this is not shared across devices).
QString exportDir(const QString &appId = defaultAppId(),
                  const QString &fallbackDirectory = {});
bool setExportDir(const QString &dir, const QString &appId = defaultAppId());
/// The cache file behind exportDir(), for diagnostics and tests.
QString exportStatePath(const QString &appId = defaultAppId());

} // namespace EqualizerPresets

} // namespace CommonUi
