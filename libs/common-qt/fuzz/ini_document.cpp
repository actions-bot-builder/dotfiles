#include "fuzz_input.h"

#include <common-qt/ini_document.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  CommonQtFuzz::ensureApplication();
  const CommonUi::IniDocument document =
      CommonUi::IniDocument::parse(CommonQtFuzz::text(data, size));
  const QString serialized = document.serialize();
  Q_UNUSED(CommonUi::IniDocument::parse(serialized));
  return 0;
}
