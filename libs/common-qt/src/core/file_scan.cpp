#include "common-qt/file_scan.h"

#include <common-qt/prelude.h>

#include <array>
#include <cstddef>

namespace CommonUi::FileScan {

std::optional<quint64> countTextLines(const QString &path, quint64 sizeBytes,
                                      quint64 maxSizeBytes) {
  if (sizeBytes > maxSizeBytes) {
    return std::nullopt;
  }

  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return std::nullopt;
  }

  std::array<char, 1024> checkBuf{};
  const qint64 firstBlock =
      file.read(checkBuf.data(), static_cast<qint64>(checkBuf.size()));
  if (firstBlock < 0) {
    return std::nullopt;
  }
  for (qint64 i = 0; i < firstBlock; ++i) {
    if (checkBuf[static_cast<std::size_t>(i)] == '\0') {
      return std::nullopt;
    }
  }

  file.seek(0);
  quint64 count = 0;
  std::array<char, 65536> buffer{};
  qint64 bytesRead = 0;
  while ((bytesRead = file.read(buffer.data(),
                                static_cast<qint64>(buffer.size()))) > 0) {
    for (qint64 i = 0; i < bytesRead; ++i) {
      if (buffer[static_cast<std::size_t>(i)] == '\n') {
        ++count;
      }
    }
  }
  return count;
}

QPair<quint64, quint64> directoryTotals(const QString &dirPath, int maxDirectories) {
  quint64 totalSize = 0;
  quint64 totalLines = 0;

  QList<QString> stack;
  stack.append(dirPath);
  int visited = 0;

  while (!stack.isEmpty()) {
    if (visited >= maxDirectories) {
      break;
    }
    ++visited;

    const QDir dir(stack.takeLast());
    const QFileInfoList entries =
        dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot);

    for (const QFileInfo &entry : entries) {
      const QString name = entry.fileName();
      if (name.startsWith('.') || name == QStringLiteral("target") ||
          name == QStringLiteral("node_modules") || name == QStringLiteral("build")) {
        continue;
      }

      if (entry.isDir()) {
        stack.append(entry.absoluteFilePath());
      } else if (entry.isFile()) {
        const auto size = static_cast<quint64>(entry.size());
        totalSize += size;
        if (const auto lines = countTextLines(entry.absoluteFilePath(), size)) {
          totalLines += *lines;
        }
      }
    }
  }

  return {totalSize, totalLines};
}

}
