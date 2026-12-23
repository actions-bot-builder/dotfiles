#include "fuzz_input.h"

#include <common-qt/chromium_bookmarks.h>

#include <QFile>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  CommonQtFuzz::ensureApplication();
  QTemporaryDir &directory = CommonQtFuzz::temporaryDirectory();
  if (!directory.isValid() || size > CommonQtFuzz::kMaxInputBytes) {
    return 0;
  }
  const QString path = directory.filePath(QStringLiteral("bookmarks.json"));
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return 0;
  }
  const QByteArray input = CommonQtFuzz::bytes(data, size);
  if (file.write(input) != input.size()) {
    return 0;
  }
  file.close();
  Q_UNUSED(CommonUi::ChromiumBookmarks::load(path));
  return 0;
}
