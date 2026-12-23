#include "config.h"

#include <common-qt/json_store.h>

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

QString EditorConfig::path() {
  return CommonUi::JsonStore::configPath(QStringLiteral("audioeditor"),
                                         QStringLiteral("config.json"));
}

EditorConfig EditorConfig::defaults() {
  EditorConfig cfg;
  const QString music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
  cfg.lastOpenDir = music.isEmpty() ? QDir::homePath() : music;
  cfg.lastExportDir = cfg.lastOpenDir;
  cfg.lastProjectDir = cfg.lastOpenDir;
  return cfg;
}

EditorConfig EditorConfig::load() {
  const QString p = path();
  EditorConfig cfg = loadFrom(p);
  cfg.sampleRate = std::clamp(cfg.sampleRate, 8000, 192000);
  cfg.normalizeTargetDb = std::clamp(cfg.normalizeTargetDb, -24.0, 0.0);
  cfg.volumePercent = std::clamp(cfg.volumePercent, 0, 100);
  if (!QFileInfo::exists(p)) {
    cfg.save();
  }
  return cfg;
}

bool EditorConfig::save() {
  return saveTo(path());
}
