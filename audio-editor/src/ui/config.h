#pragma once

#include <common-qt/app_config.h>

#include <QString>
#include <tuple>

// Persisted audio-editor configuration values.

class EditorConfig : public CommonUi::AppConfigBase<EditorConfig> {
public:
  static constexpr int kDataRevision = 2;

  static QString path();
  static EditorConfig defaults();
  static EditorConfig load();
  bool save();

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{
        field("sample_rate", &EditorConfig::sampleRate, false),
        field("automatic_sample_rate", &EditorConfig::automaticSampleRate),
        field("normalize_target_db", &EditorConfig::normalizeTargetDb, false),
        field("clipping_policy", &EditorConfig::clippingPolicy),
        field("clipping_warning", &EditorConfig::clippingWarning, false),
        field("embed_audio_in_project", &EditorConfig::embedAudioInProject, false),
        field("volume_percent", &EditorConfig::volumePercent, false),
        field("last_open_dir", &EditorConfig::lastOpenDir),
        field("last_export_dir", &EditorConfig::lastExportDir),
        field("last_project_dir", &EditorConfig::lastProjectDir),
    };
    return fields;
  }

  int sampleRate = 48000;
  bool automaticSampleRate = true;
  double normalizeTargetDb = -1.0;
  int clippingPolicy = 0;
  /// Status-bar CLIPPING peak meter, toggled from the View menu.
  bool clippingWarning = true;
  /// When saving a .mue project, embed the referenced audio files inside the
  /// archive. When off, the manifest stores relative paths to the source files.
  bool embedAudioInProject = true;
  int volumePercent = 100;
  QString lastOpenDir;
  QString lastExportDir;
  QString lastProjectDir;
};
