#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

/// Shared process-level isolation for native C++ test executables.
///
/// The CTest launcher sets these variables before the process starts. This
/// bootstrap is also compiled into test binaries so running one directly keeps
/// the same isolation guarantee.
namespace CommonQtTest {

namespace detail {

[[noreturn]] inline void isolationFailure(const char *message) {
  std::fprintf(stderr, "CommonQt test isolation: %s\n", message);
  std::abort();
}

inline QString temporaryRoot() {
  QByteArray override = qgetenv("COMMON_QT_TEST_TMPDIR");
  if (!override.isEmpty()) {
    const QFileInfo path(QString::fromUtf8(override));
    if (!path.isDir() || !path.isWritable()) {
      isolationFailure("COMMON_QT_TEST_TMPDIR must be a writable directory");
    }
    const QString root = QDir::cleanPath(path.canonicalFilePath());
    const QString home = QDir::cleanPath(QFileInfo(QDir::homePath()).canonicalFilePath());
    if (!home.isEmpty() && (root == home || root.startsWith(home + QDir::separator()))) {
      isolationFailure("COMMON_QT_TEST_TMPDIR must not be inside HOME");
    }
    for (const char *name : {"XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME",
                             "XDG_STATE_HOME"}) {
      const QByteArray value = qgetenv(name);
      if (value.isEmpty()) {
        continue;
      }
      const QFileInfo xdgPath(QString::fromUtf8(value));
      const QString canonicalPath = xdgPath.canonicalFilePath();
      const QString xdgRoot = QDir::cleanPath(canonicalPath.isEmpty()
                                                  ? xdgPath.absoluteFilePath()
                                                  : canonicalPath);
      if (root == xdgRoot || root.startsWith(xdgRoot + QDir::separator())) {
        isolationFailure("COMMON_QT_TEST_TMPDIR must not be inside an XDG data directory");
      }
    }
    return root;
  }

  const QFileInfo sharedMemory(QStringLiteral("/dev/shm"));
  if (sharedMemory.isDir() && sharedMemory.isWritable()) {
    return sharedMemory.absoluteFilePath();
  }

  const QFileInfo systemTemp(QStringLiteral("/tmp"));
  if (systemTemp.isDir() && systemTemp.isWritable()) {
    return systemTemp.absoluteFilePath();
  }

  isolationFailure("neither /dev/shm nor /tmp is writable");
}

inline QString canonicalPath(const QString &path) {
  const QFileInfo info(path);
  const QString canonical = info.canonicalFilePath();
  return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

inline bool isWithin(const QString &path, const QString &parent) {
  const QString canonicalParent = canonicalPath(parent);
  return path == canonicalParent || path.startsWith(canonicalParent + QDir::separator());
}

inline bool hasActiveSandbox() {
  if (!qEnvironmentVariableIsSet("COMMON_QT_TEST_SANDBOX_ACTIVE")) {
    return false;
  }
  QByteArray rootValue = qgetenv("COMMON_QT_TEST_SANDBOX_ROOT");
  if (rootValue.isEmpty()) {
    return false;
  }
  const QString root = canonicalPath(QString::fromUtf8(rootValue));
  if (!isWithin(root, QStringLiteral("/dev/shm")) &&
      !isWithin(root, QStringLiteral("/tmp"))) {
    return false;
  }

  for (const char *name : {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME",
                           "XDG_STATE_HOME", "XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) {
    const QByteArray value = qgetenv(name);
    if (value.isEmpty() || !isWithin(canonicalPath(QString::fromUtf8(value)), root)) {
      return false;
    }
  }
  return true;
}

} // namespace detail

inline void isolateProcess() {
  static const bool isolated = [] {
    if (detail::hasActiveSandbox()) {
      QStandardPaths::setTestModeEnabled(true);
      return true;
    }

    static QTemporaryDir sandbox(
        QDir(detail::temporaryRoot()).filePath(QStringLiteral("commonqt-cpp-test-XXXXXX")));
    if (!sandbox.isValid()) {
      detail::isolationFailure("could not create a temporary sandbox");
    }

    const QString root = sandbox.path();
    const std::array<QString, 6> directories = {
        QStringLiteral("home"), QStringLiteral("config"), QStringLiteral("cache"),
        QStringLiteral("data"), QStringLiteral("state"), QStringLiteral("runtime"),
    };
    for (const QString &directory : directories) {
      if (!QDir().mkpath(QDir(root).filePath(directory))) {
        detail::isolationFailure("could not create a sandbox directory");
      }
    }

    const QString home = QDir(root).filePath(QStringLiteral("home"));
    qputenv("HOME", home.toUtf8());
    qputenv("XDG_CONFIG_HOME", QDir(root).filePath(QStringLiteral("config")).toUtf8());
    qputenv("XDG_CACHE_HOME", QDir(root).filePath(QStringLiteral("cache")).toUtf8());
    qputenv("XDG_DATA_HOME", QDir(root).filePath(QStringLiteral("data")).toUtf8());
    qputenv("XDG_STATE_HOME", QDir(root).filePath(QStringLiteral("state")).toUtf8());
    qputenv("XDG_RUNTIME_DIR", QDir(root).filePath(QStringLiteral("runtime")).toUtf8());
    qputenv("TMPDIR", root.toUtf8());
    qputenv("TMP", root.toUtf8());
    qputenv("TEMP", root.toUtf8());
    qputenv("COMMON_QT_TEST_TMPDIR", root.toUtf8());
    qputenv("COMMON_QT_TEST_SANDBOX_ROOT", root.toUtf8());
    qputenv("COMMON_QT_TEST_SANDBOX_ACTIVE", "1");
    if (!QFile::setPermissions(QDir(root).filePath(QStringLiteral("runtime")),
                               QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                   QFileDevice::ExeOwner)) {
      detail::isolationFailure("could not secure XDG_RUNTIME_DIR permissions");
    }
    QStandardPaths::setTestModeEnabled(true);
    return true;
  }();
  Q_UNUSED(isolated);
}

} // namespace CommonQtTest
