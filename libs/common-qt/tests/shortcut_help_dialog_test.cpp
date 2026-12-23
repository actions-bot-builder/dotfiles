#include <common-qt/shortcut_help_dialog.h>
#include <common-qt/shortcut_map.h>

#include <QLabel>
#include <QPushButton>
#include <QtTest>

class ShortcutHelpDialogTest : public QObject {
  Q_OBJECT

private slots:
  void showsOnlyDescribedEntries();
  void mapBuildsSheetFromRegistrations();
  void keyLabelFollowsNativeText();
};

void ShortcutHelpDialogTest::showsOnlyDescribedEntries() {
  CommonUi::ShortcutHelpDialog dialog(
      {{QKeySequence(QStringLiteral("Ctrl+F")), QStringLiteral("Focus search")},
       {QKeySequence(QStringLiteral("Ctrl+R")), QString()},
       {QKeySequence(QStringLiteral("F5")), QStringLiteral("Reload")}});

  QCOMPARE(dialog.entryCount(), 2);
  QVERIFY(dialog.keyLabelAt(0));
  QCOMPARE(dialog.keyLabelAt(0)->text(), QStringLiteral("Ctrl+F"));
  QCOMPARE(dialog.keyLabelAt(1)->text(), QStringLiteral("F5"));
  QVERIFY(!dialog.keyLabelAt(2));
}

void ShortcutHelpDialogTest::mapBuildsSheetFromRegistrations() {
  QWidget window;
  CommonUi::ShortcutMap shortcuts(&window);
  shortcuts.add(QKeySequence(QStringLiteral("Ctrl+F")), []() {}, QStringLiteral("Focus search"));
  shortcuts.add(QKeySequence(QStringLiteral("Ctrl+Q")), []() {}, QStringLiteral("Quit"));
  shortcuts.add(QKeySequence(QStringLiteral("Ctrl+X")), []() {});

  auto *dialog = shortcuts.showHelpDialog(&window, QStringLiteral("Keys"));
  QVERIFY(dialog);
  QCOMPARE(dialog->windowTitle(), QStringLiteral("Keys"));
  QCOMPARE(dialog->entryCount(), 2);
  auto *close = dialog->findChild<QPushButton *>();
  QVERIFY(close);
  QVERIFY(!close->text().isEmpty());
  delete dialog;
}

void ShortcutHelpDialogTest::keyLabelFollowsNativeText() {
  QCOMPARE(CommonUi::ShortcutMap::keyLabel(QKeySequence(QStringLiteral("Ctrl+F"))),
           QKeySequence(QStringLiteral("Ctrl+F")).toString(QKeySequence::NativeText));
}

QTEST_MAIN(ShortcutHelpDialogTest)
#include "shortcut_help_dialog_test.moc"
