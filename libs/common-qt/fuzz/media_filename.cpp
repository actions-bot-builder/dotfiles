#include "fuzz_input.h"

#include <common-qt/media_filename_parser.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  CommonQtFuzz::ensureApplication();
  const QString input = CommonQtFuzz::text(data, size);
  Q_UNUSED(CommonUi::MediaFilenameParser::parseSeasonEpisode(input));
  Q_UNUSED(CommonUi::MediaFilenameParser::showTitle(input));
  return 0;
}
