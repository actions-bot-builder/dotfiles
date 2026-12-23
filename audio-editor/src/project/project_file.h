#pragma once

#include "../audio/timeline_state.h"

#include <common-qt/audio_metadata.h>

#include <QHash>
#include <QString>
#include <QStringList>

#include <memory>

/// Everything a saved project holds: the shared timeline rate, the id counters
/// that keep new clips unique after a reload, and the document itself.
struct ProjectData {
  int sampleRate = 48000;
  quint64 nextTrackId = 1;
  quint64 nextClipId = 1;
  QString primarySourcePath;
  QString metadataSourcePath;
  CommonUi::AudioMetadata metadataSnapshot;
  bool hasMetadataSnapshot = false;
  bool hasMetadataPicturesSnapshot = false;
  bool hasExportSettings = false;
  int clippingPolicy = 0;
  int exportBitDepth = 0;
  /// Stored in the manifest inside a .mue archive.
  bool embeddedAudio = false;
  TimelineState state;
};

/// Maps in-memory source paths to the names written in the manifest.
struct ProjectWriteOptions {
  QHash<QString, QString> sourcePathOverrides;
};

/// The manifest inside a .mue archive. Crash journals use the same text form
/// internally; users never open or save it directly.
namespace ProjectFile {

constexpr int kFormatVersion = 1;

QString fileDialogFilter();
/// True for a .mue path (any case), even when the file is missing.
bool isProjectFilePath(const QString &filePath);

/// True for a safe archive-relative audio/... source name.
bool isSafeEmbeddedSourcePath(const QString &path);

QString serialize(const ProjectData &data, const ProjectWriteOptions &options = {});
bool readText(const QString &text, ProjectData *out, QString *error = nullptr);
bool write(const QString &filePath, const ProjectData &data, QString *error = nullptr);
bool write(const QString &filePath, const ProjectData &data, const ProjectWriteOptions &options,
           QString *error = nullptr);
bool read(const QString &filePath, ProjectData *out, QString *error = nullptr);

/// Unique source file paths referenced by `state`, in first-use order.
QStringList sourcePaths(const TimelineState &state);

/// Swaps the placeholder sources created by read() for the decoded audio.
/// Fails when a clip has no path or no audio was decoded for it.
bool bindSources(TimelineState *state,
                 const QHash<QString, std::shared_ptr<const AudioSource>> &sources,
                 QString *error = nullptr);

} // namespace ProjectFile
