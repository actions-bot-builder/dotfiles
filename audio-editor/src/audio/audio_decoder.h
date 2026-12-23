#pragma once

#include "audio_source.h"

#include <QObject>
#include <QString>

#include <functional>
#include <memory>

// Decode result type and ffmpeg-backed audio decoding API.

struct DecodeResult {
  bool ok = false;
  QString error;
  std::shared_ptr<AudioSource> source;
};

namespace AudioDecoder {

/// Supported extensions for file dialogs.
QString fileDialogFilter();

/// Blocking decode into stereo float32 PCM at `targetSampleRate` via ffmpeg.
DecodeResult decodeFileSync(const QString &filePath, int targetSampleRate = 48000);

/// Asynchronous decode on a worker thread; `done` runs on `context`'s thread.
void decodeFileAsync(QObject *context, const QString &filePath, int targetSampleRate,
                     std::function<void(DecodeResult)> done);

} // namespace AudioDecoder
