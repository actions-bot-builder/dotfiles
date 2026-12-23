#include <common-qt/shell_actions.h>

#include <QApplication>
#include <QClipboard>
#include <QtTest>

class ShellActionsTest : public QObject {
  Q_OBJECT

private slots:
  void quotesForPosixShells();
  void copiesPathsOnePerLine();
  void copiesShellQuotedArguments();
  void reportsTrashFailures();
};

void ShellActionsTest::quotesForPosixShells() {
  QCOMPARE(CommonUi::ShellActions::shellQuote(QStringLiteral("/tmp/a b")),
           QStringLiteral("'/tmp/a b'"));
  QCOMPARE(CommonUi::ShellActions::shellQuote(QStringLiteral("/tmp/it's")),
           QStringLiteral("'/tmp/it'\\''s'"));
  QCOMPARE(CommonUi::ShellActions::shellQuote(QString()), QStringLiteral("''"));
}

void ShellActionsTest::copiesPathsOnePerLine() {
  QApplication::clipboard()->clear();
  CommonUi::ShellActions::copyFilePaths(
      {QStringLiteral("/tmp/a"), QStringLiteral("/tmp/b c")});
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("/tmp/a\n/tmp/b c"));
}

void ShellActionsTest::copiesShellQuotedArguments() {
  QApplication::clipboard()->clear();
  CommonUi::ShellActions::copyShellQuoted({QStringLiteral("/tmp/a b"), QStringLiteral("/tmp/c")});
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("'/tmp/a b'\n'/tmp/c'"));
}

void ShellActionsTest::reportsTrashFailures() {
  const CommonUi::ShellActions::TrashResult result = CommonUi::ShellActions::moveToTrash(
      {QStringLiteral("/nonexistent/common-qt-trash-test")});
  QVERIFY(!result.allSucceeded());
  QVERIFY(result.trashed.isEmpty());
  QVERIFY(!result.failures.isEmpty());
  QVERIFY(result.failures.first().contains(QStringLiteral("common-qt-trash-test")));
}

QTEST_MAIN(ShellActionsTest)
#include "shell_actions_test.moc"
