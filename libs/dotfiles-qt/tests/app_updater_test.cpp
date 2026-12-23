#include <dotfiles-qt/app_updater.h>
#include <dotfiles-qt/update_log_dialog.h>
#include <test_environment.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QtTest>

using namespace DotfilesQt;

namespace {

QString stubScript(int exitCode) {
  return QStringLiteral(
             "#!/usr/bin/env bash\n"
             "set -u\n"
             "exec >>\"$3\" 2>&1\n"
             "printf 'app=%s\\n' \"$1\"\n"
             "printf 'ppid=%s\\n' \"$(ps -o ppid= -p $$ | tr -d ' ')\"\n"
             "printf 'updater output\\n'\n"
             "printf '%s\\n' %1 > \"$3.status\"\n"
             "exit %1\n")
      .arg(exitCode);
}

QString readAll(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return QString::fromUtf8(file.readAll());
}

} // namespace

/// The update chip hands the build to a process the app neither owns nor waits
/// for: the install target stops the app, so the run has to outlive it and its
/// output has to be readable afterwards.
class AppUpdaterTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void startsARunTheAppDoesNotOwn();
  void startsFromAFlattenedCheckout();
  void reportsAMissingCheckout();
  void detectsAFlattenedOrNestedUpdaterCheckout();
  void theLogDialogShowsTheOutputAndClearsThePendingRun();

private:
  QString makeCheckout(const QString &name, int exitCode,
                       bool flattened = false);

  TestEnvironment m_env;
  QTemporaryDir m_root;
};

void AppUpdaterTest::initTestCase() { QVERIFY(m_root.isValid()); }

QString AppUpdaterTest::makeCheckout(const QString &name, int exitCode,
                                     bool flattened) {
  QString repo = m_root.filePath(name);
  const QString scriptDirectory =
      flattened ? QStringLiteral("/scripts") : QStringLiteral("/apps/scripts");
  if (!QDir().mkpath(repo + scriptDirectory)) {
    return {};
  }
  const QString script =
      repo + scriptDirectory + QStringLiteral("/app-update.sh");
  QFile file(script);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return {};
  }
  file.write(stubScript(exitCode).toUtf8());
  file.close();
  file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
  return repo;
}

void AppUpdaterTest::startsARunTheAppDoesNotOwn() {
  const QString repo = makeCheckout(QStringLiteral("checkout"), 3);
  QVERIFY(!repo.isEmpty());

  AppUpdateRequest request;
  request.appName = QStringLiteral("updater-demo");
  request.appDir = QStringLiteral("demo");
  request.repoRoot = repo;
  request.relaunchBinary = QStringLiteral("/bin/true");

  const AppUpdateStart start = startAppUpdate(request);
  QVERIFY2(start.started, qPrintable(start.error));
  QCOMPARE(start.logPath, appUpdateLogPath(request.appName));

  // The run reports its own exit status; that is what the dialog reads.
  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(appUpdateStatusPath(request.appName)),
                           10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      readAll(start.logPath).contains(QStringLiteral("updater output")), 10000);
  QCOMPARE(readAll(appUpdateStatusPath(request.appName)).trimmed(),
           QStringLiteral("3"));

  const QString log = readAll(start.logPath);
  QVERIFY(log.contains(QStringLiteral("app=demo")));
  // Not a child of this process: killing the app cannot kill the build.
  const QString parent = log.section(QStringLiteral("ppid="), 1, 1)
                             .section(QLatin1Char('\n'), 0, 0);
  QVERIFY2(!parent.trimmed().isEmpty(), qPrintable(log));
  QVERIFY2(parent.trimmed().toLongLong() != QCoreApplication::applicationPid(),
           qPrintable(log));
}

void AppUpdaterTest::startsFromAFlattenedCheckout() {
  const QString repo =
      makeCheckout(QStringLiteral("flattened-checkout"), 0, true);
  QVERIFY(!repo.isEmpty());

  AppUpdateRequest request;
  request.appName = QStringLiteral("updater-flattened");
  request.appDir = QStringLiteral("demo");
  request.repoRoot = repo;
  request.relaunchBinary = QStringLiteral("/bin/true");

  const AppUpdateStart start = startAppUpdate(request);
  QVERIFY2(start.started, qPrintable(start.error));
  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(appUpdateStatusPath(request.appName)),
                           10000);
  QCOMPARE(readAll(appUpdateStatusPath(request.appName)).trimmed(),
           QStringLiteral("0"));
  QVERIFY(readAll(start.logPath).contains(QStringLiteral("app=demo")));
}

void AppUpdaterTest::reportsAMissingCheckout() {
  AppUpdateRequest request;
  request.appName = QStringLiteral("updater-missing");
  request.repoRoot = m_root.filePath(QStringLiteral("no-such-checkout"));

  const AppUpdateStart start = startAppUpdate(request);
  QVERIFY(!start.started);
  QVERIFY(!start.error.isEmpty());
}

void AppUpdaterTest::detectsAFlattenedOrNestedUpdaterCheckout() {
  const QString nested = makeCheckout(QStringLiteral("nested-detection"), 0);
  const QString flattened =
      makeCheckout(QStringLiteral("flat-detection"), 0, true);
  QVERIFY(!nested.isEmpty());
  QVERIFY(!flattened.isEmpty());
  QVERIFY(appUpdateCheckoutAvailable(nested));
  QVERIFY(appUpdateCheckoutAvailable(flattened));
  QVERIFY(!appUpdateCheckoutAvailable(
      m_root.filePath(QStringLiteral("missing-detection"))));
}

void AppUpdaterTest::theLogDialogShowsTheOutputAndClearsThePendingRun() {
  const QString appName = QStringLiteral("updater-dialog");
  const QString logPath = appUpdateLogPath(appName);
  QVERIFY(QDir().mkpath(QFileInfo(logPath).absolutePath()));
  QFile log(logPath);
  QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::Truncate));
  log.write("git pull\nmake install\n");
  log.close();
  QFile status(appUpdateStatusPath(appName));
  QVERIFY(status.open(QIODevice::WriteOnly | QIODevice::Truncate));
  status.write("0\n");
  status.close();

  markAppUpdatePending(appName);
  QVERIFY(appUpdatePending(appName));

  UpdateLogDialog dialog(appName);
  dialog.showFinished(logPath);

  auto *output = dialog.findChild<QPlainTextEdit *>();
  QVERIFY(output);
  QCOMPARE(output->toPlainText(), QStringLiteral("git pull\nmake install\n"));
  auto *summary = dialog.findChild<QLabel *>(QStringLiteral("updateSummary"));
  QVERIFY(summary);
  QVERIFY2(summary->text().contains(QStringLiteral("finished")),
           qPrintable(summary->text()));

  dialog.close();
  // Shown once: the run must not be replayed on every later start.
  QVERIFY(!appUpdatePending(appName));
}

QTEST_MAIN(AppUpdaterTest)
#include "app_updater_test.moc"
