#include <common-qt/path_list_editor.h>
#include <common-qt/settings_dialog_base.h>

#include <common-qt/widgets.h>
#include <QSignalSpy>
#include <QtTest>

class SettingsDialogBaseTest : public QObject {
  Q_OBJECT

private slots:
  void guardCanBlockSave();
  void successfulSaveRunsHandlersOnce();
  void cancelButtonDoesNotSaveOrAccept();
  void guardBlocksReject();
  void guardBlocksClose();
  void pathListSplitterResizesTheDialog();
};

void SettingsDialogBaseTest::guardCanBlockSave() {
  CommonUi::SettingsDialogBase dialog(QStringLiteral("Test"));
  int handlerCalls = 0;
  dialog.addSaveHandler([&handlerCalls]() { ++handlerCalls; });
  dialog.setSaveGuard([]() { return false; });

  QSignalSpy saved(&dialog, &CommonUi::SettingsDialogBase::settingsSaved);
  QVERIFY(!dialog.saveNow());
  QCOMPARE(handlerCalls, 0);
  QCOMPARE(saved.count(), 0);

  dialog.setSaveGuard([]() { return true; });
  QVERIFY(dialog.saveNow());
  QCOMPARE(handlerCalls, 1);
  QCOMPARE(saved.count(), 1);
  QVERIFY(dialog.saveNow());
  QCOMPARE(handlerCalls, 1);
}

void SettingsDialogBaseTest::successfulSaveRunsHandlersOnce() {
  CommonUi::SettingsDialogBase dialog(QStringLiteral("Test"));
  int guardCalls = 0;
  int handlerCalls = 0;
  dialog.setSaveGuard([&guardCalls]() {
    ++guardCalls;
    return true;
  });
  dialog.addSaveHandler([&handlerCalls]() { ++handlerCalls; });

  QVERIFY(dialog.saveNow());
  QVERIFY(dialog.saveNow());
  QCOMPARE(guardCalls, 1);
  QCOMPARE(handlerCalls, 1);
}

void SettingsDialogBaseTest::cancelButtonDoesNotSaveOrAccept() {
  CommonUi::SettingsDialogBase dialog(QStringLiteral("Test"));
  dialog.setFooterLabels(QStringLiteral("Save"), QStringLiteral("Cancel"));
  int handlerCalls = 0;
  dialog.addSaveHandler([&handlerCalls]() { ++handlerCalls; });
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  QTest::mouseClick(dialog.cancelButton(), Qt::LeftButton);

  QCOMPARE(handlerCalls, 0);
  QCOMPARE(dialog.result(), static_cast<int>(QDialog::Rejected));
  QVERIFY(!dialog.isVisible());
}

void SettingsDialogBaseTest::guardBlocksReject() {
  CommonUi::SettingsDialogBase dialog(QStringLiteral("Test"));
  dialog.setFooterLabels(QStringLiteral("Save"), QStringLiteral("Cancel"));
  dialog.setSaveGuard([]() { return false; });
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  dialog.reject();
  QVERIFY(dialog.isVisible());

  dialog.setSaveGuard([]() { return true; });
  dialog.reject();
  QVERIFY(!dialog.isVisible());
}

void SettingsDialogBaseTest::guardBlocksClose() {
  CommonUi::SettingsDialogBase dialog(QStringLiteral("Test"));
  dialog.setSaveGuard([]() { return false; });
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  QVERIFY(!dialog.close());
  QVERIFY(dialog.isVisible());
}

// Music Player's settings dialog puts two path lists in one tab. Dragging a
// list's grip has to resize the whole dialog, not just the list pane.
void SettingsDialogBaseTest::pathListSplitterResizesTheDialog() {
  CommonUi::SettingsDialogBase dialog(QStringLiteral("Test"));
  QVBoxLayout *tab = dialog.addTab(QStringLiteral("Folders"));
  auto *first = new CommonUi::PathListEditor(QStringLiteral("Music"), QString(), &dialog);
  auto *second = new CommonUi::PathListEditor(QStringLiteral("Hidden"), QString(), &dialog);
  first->setResizeWindowWithView(true);
  second->setResizeWindowWithView(true);
  tab->addWidget(first, 1);
  tab->addWidget(second, 1);

  dialog.resize(700, 700);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  QApplication::processEvents();

  auto *splitter = first->findChild<QSplitter *>();
  QVERIFY(splitter);
  QWidget *handle = splitter->handle(1);
  QVERIFY(handle);

  const int initialHeight = dialog.height();
  const int initialListHeight = splitter->sizes().value(0);
  const QPoint startGlobal = handle->mapToGlobal(handle->rect().center());
  QMouseEvent press(QEvent::MouseButtonPress, handle->rect().center().toPointF(),
                    startGlobal.toPointF(), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &press);

  const QPoint growGlobal = startGlobal + QPoint(0, 36);
  QMouseEvent grow(QEvent::MouseMove, handle->mapFromGlobal(growGlobal).toPointF(),
                   growGlobal.toPointF(), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &grow);
  QApplication::processEvents();
  QCOMPARE(dialog.height(), initialHeight + 36);
  QCOMPARE(splitter->sizes().value(0), initialListHeight + 36);

  QMouseEvent release(QEvent::MouseButtonRelease, handle->mapFromGlobal(growGlobal).toPointF(),
                      growGlobal.toPointF(), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &release);
}

QTEST_MAIN(SettingsDialogBaseTest)
#include "settings_dialog_base_test.moc"
