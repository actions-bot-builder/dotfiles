#include "fuzz_input.h"

#include <common-qt/text_file_codec.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  CommonQtFuzz::ensureApplication();
  const QByteArray input = CommonQtFuzz::bytes(data, size);
  CommonUi::TextFileCodec codec;
  QString error;
  if (CommonUi::TextFileCodec::decode(input, &codec, &error)) {
    const QByteArray encoded = codec.encode(codec.text());
    Q_UNUSED(encoded);
  }
  return 0;
}
