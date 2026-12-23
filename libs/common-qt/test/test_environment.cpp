#include "test_environment.h"
#include "process_sandbox.h"

#include <QDir>
#include <QFileInfo>

namespace CommonQtTest::Temp {

QString root() {
  QByteArray override = qgetenv("COMMON_QT_TEST_TMPDIR");
  if (!override.isEmpty()) {
    const QFileInfo path(QString::fromUtf8(override));
    if (path.isDir() && path.isWritable()) {
      return path.absoluteFilePath();
    }
  }
  // tmpfs, so every cache write a suite makes never reaches the SSD.
  const QFileInfo shm(QStringLiteral("/dev/shm"));
  if (shm.isDir() && shm.isWritable()) {
    return shm.absoluteFilePath();
  }
  const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
  if (!runtime.isEmpty()) {
    const QFileInfo runtimeInfo(QString::fromUtf8(runtime));
    if (runtimeInfo.isDir() && runtimeInfo.isWritable()) {
      return runtimeInfo.absoluteFilePath();
    }
  }
  return QDir::tempPath();
}

QString templatePath(const QString &prefix) {
  return QDir(root()).filePath(prefix + QStringLiteral("-XXXXXX"));
}

} // namespace CommonQtTest::Temp

TestEnvironment::TestEnvironment() { apply(); }

TestEnvironment::~TestEnvironment() { restore(); }

void TestEnvironment::isolateProcess() {
  CommonQtTest::isolateProcess();
}

void TestEnvironment::setEnv(const char *name, const QString &value) {
  if (!value.isEmpty()) {
    if (qEnvironmentVariableIsSet(name)) {
      m_previous.append({QByteArray(name), qgetenv(name)});
    } else {
      m_unset.append(QByteArray(name));
    }
    qputenv(name, value.toUtf8());
  }
}

void TestEnvironment::apply() {
  if (m_applied) {
    return;
  }

  // Without a valid temp dir, leave the real environment untouched.
  if (!configHome.isValid() || !cacheHome.isValid() || !dataHome.isValid() ||
      !home.isValid()) {
    return;
  }

  setEnv("XDG_CONFIG_HOME", configHome.path());
  setEnv("XDG_CACHE_HOME", cacheHome.path());
  setEnv("XDG_DATA_HOME", dataHome.path());
  setEnv("HOME", home.path());
  // Individual QTemporaryDir instances in a test body are created after this
  // fixture was constructed, so they follow TMPDIR into the RAM-backed tree.
  if (tmpDir.isValid()) {
    setEnv("TMPDIR", tmpDir.path());
  }

  QStandardPaths::setTestModeEnabled(true);
  m_applied = true;
}

void TestEnvironment::prependToPath(const QString &mockBinDir) {
  if (mockBinDir.isEmpty()) {
    return;
  }
  if (qEnvironmentVariableIsSet("PATH")) {
    m_previous.append({QByteArray("PATH"), qgetenv("PATH")});
  } else {
    m_unset.append(QByteArray("PATH"));
  }
  const QByteArray current = qgetenv("PATH");
  const QByteArray combined =
      current.isEmpty() ? mockBinDir.toUtf8()
                        : (mockBinDir.toUtf8() + QByteArray(":") + current);
  qputenv("PATH", combined);
}

void TestEnvironment::restore() {
  if (!m_applied) {
    return;
  }
  for (const QByteArray &name : m_unset) {
    qunsetenv(name.constData());
  }
  // Restore in reverse so a repeated PATH change unwinds in order.
  for (int i = m_previous.size() - 1; i >= 0; --i) {
    qputenv(m_previous.at(i).first.constData(), m_previous.at(i).second);
  }
  m_previous.clear();
  m_unset.clear();
  m_applied = false;
}
