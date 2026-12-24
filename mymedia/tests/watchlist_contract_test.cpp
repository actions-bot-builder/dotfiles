#include "media/playback/foldermanager.h"
#include "support/contract_fixtures.h"

#include <common-qt/prelude.h>
#include <QtTest>

using ContractFixtures::describeDifference;
using ContractFixtures::read;

class WatchlistContractTest : public QObject {
  Q_OBJECT

private slots:
  void markedFoldersFileRewrittenByteForByte();
};

/// The daemon reads marked_folders.json to resolve local paths and gate LAN
/// serving, and this client is its only writer. A bare JSON array of absolute,
/// cleaned paths is the whole contract, so writing the fixture back has to
/// reproduce it byte for byte.
void WatchlistContractTest::markedFoldersFileRewrittenByteForByte() {
  const QByteArray fixture = read(QStringLiteral("marked_folders.json"));
  QVERIFY2(!fixture.isEmpty(),
           qPrintable(ContractFixtures::path(QStringLiteral("marked_folders.json"))));

  QTemporaryDir configDir;
  QVERIFY(configDir.isValid());
  // FolderManager writes under XDG_CONFIG_HOME; point it at the temp dir before
  // anything asks for the path, and check, so a test run can never rewrite the
  // real ~/.config/mymedia/marked_folders.json.
  const QByteArray previous = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", configDir.path().toUtf8());
  const auto restoreEnvironment = qScopeGuard([previous]() {
    if (previous.isEmpty()) {
      qunsetenv("XDG_CONFIG_HOME");
    } else {
      qputenv("XDG_CONFIG_HOME", previous);
    }
  });

  const QString path = FolderManager::stateFilePath();
  QVERIFY2(path.startsWith(configDir.path()), qPrintable(path));
  QDir().mkpath(QFileInfo(path).absolutePath());
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(fixture), static_cast<qint64>(fixture.size()));
  }

  FolderManager manager;
  QVERIFY2(!manager.allFolders().isEmpty(), "the fixture must list media roots");
  QVERIFY(manager.save());

  QFile rewritten(path);
  QVERIFY(rewritten.open(QIODevice::ReadOnly));
  const QByteArray saved = rewritten.readAll();
  const QString difference = describeDifference(fixture, saved);
  QVERIFY2(difference.isEmpty(), qPrintable(difference));
}


QTEST_MAIN(WatchlistContractTest)
#include "watchlist_contract_test.moc"
