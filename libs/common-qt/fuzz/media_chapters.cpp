#include "fuzz_input.h"

#include <common-qt/media_cli_utils.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  CommonQtFuzz::ensureApplication();
  Q_UNUSED(CommonUi::MediaCli::parseChaptersJson(CommonQtFuzz::bytes(data, size)));
  return 0;
}
