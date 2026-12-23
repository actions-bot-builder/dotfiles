#include <common-qt/audio_metadata_io.h>

#include <QString>

int main() {
  CommonUi::AudioMetadataIo::silenceTagLibWarnings();
  QString error;
  const CommonUi::AudioMetadata metadata =
      CommonUi::AudioMetadataIo::read(QStringLiteral("/missing/commonqt-smoke.flac"),
                                      static_cast<bool *>(nullptr), &error);
  return metadata.isEmpty() && !error.isEmpty() ? 0 : 1;
}
