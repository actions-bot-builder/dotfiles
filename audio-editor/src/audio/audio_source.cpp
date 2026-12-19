#include "audio_source.h"

#include <QFileInfo>

#include <algorithm>
#include <cmath>

std::shared_ptr<AudioSource> AudioSource::fromInterleaved(
    const QString &filePath, const QString &displayName, int sampleRate,
    std::vector<float> interleavedStereo, TrackMetadata metadata,
    CommonUi::AudioFormatInfo originalFormat) {
  auto source = std::make_shared<AudioSource>();
  source->filePath = filePath;
  source->displayName =
      displayName.isEmpty() ? QFileInfo(filePath).fileName() : displayName;
  const QFileInfo fileInfo(filePath);
  if (fileInfo.exists()) {
    source->sourceFileSize = fileInfo.size();
    source->sourceFileMtimeMs = fileInfo.lastModified().toMSecsSinceEpoch();
  }
  source->sampleRate = std::max(8000, sampleRate);
  if (interleavedStereo.size() % kChannels != 0) {
    interleavedStereo.pop_back();
  }
  source->samples = std::move(interleavedStereo);
  // Accumulate the file-wide peak during pyramid construction, avoiding a
  // second full memory-bandwidth pass over long source buffers.
  source->peaks.build(source->samples.data(), source->totalFrames(),
                      &source->peakAmplitude);
  source->metadata = std::move(metadata);
  source->originalFormat = std::move(originalFormat);
  return source;
}
