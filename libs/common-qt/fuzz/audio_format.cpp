#include "fuzz_input.h"

#include <common-qt/audio_format_info.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  CommonQtFuzz::ensureApplication();
  Q_UNUSED(CommonUi::AudioFormat::parseFfprobeJson(CommonQtFuzz::bytes(data, size)));
  return 0;
}
