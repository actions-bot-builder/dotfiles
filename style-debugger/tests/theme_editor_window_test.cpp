#include "theme_editor_window.h"

#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QDoubleSpinBox>
#include <QtTest>

/// The editor is the only place the shared theme file is edited, so these tests
/// pin the two behaviours that used to be buttons: edits preview immediately,
/// and every preview step can be undone and redone.
class ThemeEditorWindowTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void init();
  void cleanup();
  void editsApplyImmediately();
  void undoAndRedoRestoreEverySetting();
  void saveIsDisabledWithoutChanges();
  void saveShowsDiffAndWritesOnlyOnConfirm();
  void scoreColorsCanBeAddedEditedRemovedAndSaved();

private:
  QTemporaryDir m_configHome;
};

void ThemeEditorWindowTest::initTestCase() {
  QVERIFY(m_configHome.isValid());
  qputenv("XDG_CONFIG_HOME", m_configHome.path().toUtf8());
}

void ThemeEditorWindowTest::init() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  QFile::remove(CommonUi::themeConfigPath());
}

void ThemeEditorWindowTest::cleanup() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  QFile::remove(CommonUi::themeConfigPath());
}

void ThemeEditorWindowTest::editsApplyImmediately() {
  ThemeEditorWindow window;
  window.show();

  auto *radius = window.findChild<QSpinBox *>(QStringLiteral("themeCornerRadius"));
  auto *tableRow = window.findChild<QSpinBox *>(QStringLiteral("themeTableRowHeight"));
  QVERIFY(radius);
  QVERIFY(tableRow);

  QCOMPARE(radius->value(), CommonUi::defaultThemeConfig().cornerRadiusPx);
  radius->setValue(9);
  // No apply button: the value is live the moment the spin box changes.
  QCOMPARE(CommonUi::currentThemeConfig().cornerRadiusPx, 9);
  // The style reads the radius directly, so a caller-supplied snippet is the
  // only place it can be observed in a stylesheet.
  QVERIFY(CommonUi::getApplicationStylesheet(
              QStringLiteral("QWidget { border-radius: @radius; }"))
              .contains(QStringLiteral("border-radius: 9px")));

  tableRow->setValue(24);
  QCOMPARE(CommonUi::currentThemeConfig().tableRowHeightPx, 24);
}

void ThemeEditorWindowTest::undoAndRedoRestoreEverySetting() {
  ThemeEditorWindow window;
  window.show();
  QVERIFY(window.undoStack());

  auto *radius = window.findChild<QSpinBox *>(QStringLiteral("themeCornerRadius"));
  auto *codeFont = window.findChild<QSpinBox *>(QStringLiteral("themeCodeFontSize"));
  QVERIFY(radius);
  QVERIFY(codeFont);

  radius->setValue(8);
  codeFont->setValue(16);
  QCOMPARE(CommonUi::currentThemeConfig().cornerRadiusPx, 8);
  QCOMPARE(CommonUi::currentThemeConfig().codeFontPx, 16);
  QCOMPARE(window.undoStack()->count(), 2);

  window.undoStack()->undo();
  QCOMPARE(CommonUi::currentThemeConfig().codeFontPx, CommonUi::defaultThemeConfig().codeFontPx);
  QCOMPARE(codeFont->value(), CommonUi::defaultThemeConfig().codeFontPx);
  QCOMPARE(CommonUi::currentThemeConfig().cornerRadiusPx, 8);

  window.undoStack()->undo();
  QCOMPARE(CommonUi::currentThemeConfig().cornerRadiusPx,
           CommonUi::defaultThemeConfig().cornerRadiusPx);
  QCOMPARE(radius->value(), CommonUi::defaultThemeConfig().cornerRadiusPx);

  window.undoStack()->redo();
  window.undoStack()->redo();
  QCOMPARE(CommonUi::currentThemeConfig().cornerRadiusPx, 8);
  QCOMPARE(CommonUi::currentThemeConfig().codeFontPx, 16);
  QCOMPARE(radius->value(), 8);
  QCOMPARE(codeFont->value(), 16);
}

void ThemeEditorWindowTest::saveIsDisabledWithoutChanges() {
  ThemeEditorWindow window;
  window.show();
  auto *save = window.findChild<QPushButton *>(QStringLiteral("themeSaveButton"));
  QVERIFY(save);
  QVERIFY(!save->isEnabled());
  QCOMPARE(save->text(), QStringLiteral("No changes"));

  auto *radius = window.findChild<QSpinBox *>(QStringLiteral("themeCornerRadius"));
  QVERIFY(radius);
  radius->setValue(7);
  QVERIFY(save->isEnabled());
  QCOMPARE(save->text(), QStringLiteral("Save theme…"));

  // Undoing back to the saved theme disables saving again.
  window.undoStack()->undo();
  QVERIFY(!save->isEnabled());
}

void ThemeEditorWindowTest::saveShowsDiffAndWritesOnlyOnConfirm() {
  ThemeEditorWindow window;
  window.show();

  auto *radius = window.findChild<QSpinBox *>(QStringLiteral("themeCornerRadius"));
  QVERIFY(radius);
  radius->setValue(7);

  // Cancelling the diff leaves the file untouched.
  bool sawCancelDialog = false;
  QTimer::singleShot(0, qApp, [&sawCancelDialog]() {
    QWidget *modal = QApplication::activeModalWidget();
    if (!modal) {
      return;
    }
    sawCancelDialog = modal->objectName() == QStringLiteral("themeDiffDialog") &&
                      modal->findChild<QPushButton *>(QStringLiteral("themeDiffCancel")) != nullptr;
    if (auto *cancel = modal->findChild<QPushButton *>(QStringLiteral("themeDiffCancel"))) {
      cancel->click();
    }
  });
  window.saveToFile();
  QVERIFY(sawCancelDialog);
  QVERIFY(!QFile::exists(CommonUi::themeConfigPath()));

  // Confirming writes exactly the previewed configuration.
  bool sawConfirmDialog = false;
  QTimer::singleShot(0, qApp, [&sawConfirmDialog]() {
    QWidget *modal = QApplication::activeModalWidget();
    if (!modal) {
      return;
    }
    sawConfirmDialog =
        modal->objectName() == QStringLiteral("themeDiffDialog") &&
        modal->findChild<QPushButton *>(QStringLiteral("themeDiffConfirm")) != nullptr;
    if (auto *confirm = modal->findChild<QPushButton *>(QStringLiteral("themeDiffConfirm"))) {
      confirm->click();
    }
  });
  window.saveToFile();
  QVERIFY(sawConfirmDialog);
  QVERIFY(QFile::exists(CommonUi::themeConfigPath()));
  QCOMPARE(CommonUi::loadThemeConfig().cornerRadiusPx, 7);

  // With the saved theme in effect there is nothing to diff.
  window.saveToFile();
  QCOMPARE(CommonUi::loadThemeConfig().cornerRadiusPx, 7);
}

void ThemeEditorWindowTest::scoreColorsCanBeAddedEditedRemovedAndSaved() {
  ThemeEditorWindow window;
  window.show();

  const int initialCount = CommonUi::defaultThemeConfig().scoreColors.size();
  QCOMPARE(window.findChildren<QWidget *>(QStringLiteral("themeScoreRow")).size(), initialCount);

  auto *addButton = window.findChild<QPushButton *>(QStringLiteral("themeAddScoreColor"));
  QVERIFY(addButton);
  addButton->click();
  QCOMPARE(window.findChildren<QWidget *>(QStringLiteral("themeScoreRow")).size(),
           initialCount + 1);
  QCOMPARE(CommonUi::currentThemeConfig().scoreColors.size(), initialCount + 1);

  const auto spins = window.findChildren<QDoubleSpinBox *>();
  QDoubleSpinBox *lastSpin = nullptr;
  for (QDoubleSpinBox *spin : spins) {
    if (spin->objectName().startsWith(QStringLiteral("themeScoreThreshold_"))) {
      lastSpin = spin;
    }
  }
  QVERIFY(lastSpin);
  lastSpin->setValue(8.75);
  QVERIFY(CommonUi::currentThemeConfig().scoreColors.contains(8.75));

  window.undoStack()->undo();
  QVERIFY(!CommonUi::currentThemeConfig().scoreColors.contains(8.75));
  window.undoStack()->redo();
  QVERIFY(CommonUi::currentThemeConfig().scoreColors.contains(8.75));

  QPushButton *removeButton = nullptr;
  for (QPushButton *button : window.findChildren<QPushButton *>()) {
    if (button->objectName().startsWith(QStringLiteral("themeScoreRemove_"))) {
      removeButton = button;
      break;
    }
  }
  QVERIFY(removeButton);
  removeButton->click();
  QCOMPARE(window.findChildren<QWidget *>(QStringLiteral("themeScoreRow")).size(), initialCount);

  QTimer::singleShot(0, qApp, []() {
    QWidget *modal = QApplication::activeModalWidget();
    if (!modal) {
      return;
    }
    if (auto *confirm = modal->findChild<QPushButton *>(QStringLiteral("themeDiffConfirm"))) {
      confirm->click();
    }
  });
  window.saveToFile();
  QCOMPARE(CommonUi::loadThemeConfig().scoreColors, CommonUi::currentThemeConfig().scoreColors);
  QVERIFY(CommonUi::loadThemeConfig().scoreColors.contains(8.75));
}

QTEST_MAIN(ThemeEditorWindowTest)
#include "theme_editor_window_test.moc"
