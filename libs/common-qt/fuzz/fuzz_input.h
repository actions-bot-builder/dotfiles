#pragma once

#include <QCoreApplication>
#include <QTemporaryDir>

#include <cstddef>
#include <cstdint>

namespace CommonQtFuzz {

inline constexpr std::size_t kMaxInputBytes = 1024 * 1024;

inline void ensureApplication() {
  if (QCoreApplication::instance()) {
    return;
  }
  static int argc = 1;
  static char name[] = "common-qt-fuzzer";
  static char *argv[] = {name, nullptr};
  static QCoreApplication application(argc, argv);
  Q_UNUSED(application);
}

inline QByteArray bytes(const std::uint8_t *data, std::size_t size) {
  if (size > kMaxInputBytes) {
    return {};
  }
  return QByteArray(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
}

inline QString text(const std::uint8_t *data, std::size_t size) {
  if (size > kMaxInputBytes) {
    return {};
  }
  return QString::fromUtf8(reinterpret_cast<const char *>(data),
                           static_cast<qsizetype>(size));
}

inline QTemporaryDir &temporaryDirectory() {
  static QTemporaryDir directory;
  return directory;
}

} // namespace CommonQtFuzz
