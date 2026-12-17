#include "fuzz_input.h"

#include <common-qt/color_utils.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  CommonQtFuzz::ensureApplication();
  Q_UNUSED(CommonUi::ColorUtils::parseHexColor(CommonQtFuzz::text(data, size)));
  return 0;
}
