#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>

/// RAM-backed roots for test data.
///
/// A test suite creates, truncates and deletes files continuously: caches,
/// journals, playlist backups, poster downloads. Putting that tree in /dev/shm
/// (or the user's tmpfs runtime dir) keeps it off the SSD and out of the
/// developer's real HOME. `COMMON_QT_TEST_TMPDIR` pins a different root.
namespace CommonQtTest::Temp {

/// /dev/shm, then XDG_RUNTIME_DIR, then the system temp location.
QString root();

/// A `QTemporaryDir` template (ending in `XXXXXX`) under root().
QString templatePath(const QString &prefix);

} // namespace CommonQtTest::Temp

// Previous in-repository test suites used the unqualified namespace.
namespace TestTemp = CommonQtTest::Temp;

/// Isolated XDG config/cache/data homes, HOME and TMPDIR for tests. Points every
/// variable at a fresh temporary directory and restores the previous values on
/// destruction. Fixtures can inherit from it or call init() from initTestCase().
class TestEnvironment {
public:
  TestEnvironment();
  ~TestEnvironment();

  TestEnvironment(const TestEnvironment &) = delete;
  TestEnvironment &operator=(const TestEnvironment &) = delete;

  /// No-op, for fixtures that call it from initTestCase().
  void init() {}

  /// Process-wide sandbox for suites with no TestEnvironment fixture (and for
  /// the libFuzzer targets, which cannot build one). Safe to call repeatedly;
  /// every variable points into one QTemporaryDir under CommonQtTest::Temp::root().
  static void isolateProcess();

  /// Root of this test's temporary config home.
  QString configHomePath() const { return configHome.path(); }
  QString cacheHomePath() const { return cacheHome.path(); }
  QString dataHomePath() const { return dataHome.path(); }
  QString homePath() const { return home.path(); }
  QString tempPath() const { return tmpDir.path(); }

  /// Adds `mockBinDir` to the front of PATH. The original PATH is restored
  /// when the environment is destroyed, so tests may call it repeatedly.
  void prependToPath(const QString &mockBinDir);

  // Constructed before apply() runs, so every one of them already lives under
  // the RAM-backed root rather than on the SSD.
  QTemporaryDir configHome{CommonQtTest::Temp::templatePath(QStringLiteral("config"))};
  QTemporaryDir cacheHome{CommonQtTest::Temp::templatePath(QStringLiteral("cache"))};
  QTemporaryDir dataHome{CommonQtTest::Temp::templatePath(QStringLiteral("data"))};
  QTemporaryDir home{CommonQtTest::Temp::templatePath(QStringLiteral("home"))};
  QTemporaryDir tmpDir{CommonQtTest::Temp::templatePath(QStringLiteral("tmp"))};

private:
  void apply();
  void restore();
  void setEnv(const char *name, const QString &value);

  bool m_applied = false;
  QList<QPair<QByteArray, QByteArray>> m_previous;
  QList<QByteArray> m_unset;
};
