#pragma once

#include <common-qt/audio_metadata.h>

// Audio tag metadata read/write helpers.

using TrackMetadata = CommonUi::AudioMetadata;

namespace TagMetadata {

TrackMetadata read(const QString &filePath);
bool write(const QString &filePath, const TrackMetadata &metadata);

} // namespace TagMetadata
