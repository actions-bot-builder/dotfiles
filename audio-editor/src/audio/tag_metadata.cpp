#include "tag_metadata.h"

#include <common-qt/audio_metadata_io.h>

namespace TagMetadata {

TrackMetadata read(const QString &filePath) {
  return CommonUi::AudioMetadataIo::read(filePath);
}

bool write(const QString &filePath, const TrackMetadata &metadata) {
  const CommonUi::AudioMetadataWriteResult result =
      CommonUi::AudioMetadataIo::write(filePath, metadata);
  return result.allMetadataWritten();
}

} // namespace TagMetadata
