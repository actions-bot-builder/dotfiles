#include "widget_debug_dialog.h"
#include "widget_properties_dialog.h"

#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QtTest>

class WidgetDebugDialogTest : public QObject {
  Q_OBJECT

private slots:
  void listsWidgetsAndOutlinesTheSelectedOne();
  void filtersTheTreeAndNamesUnnamedWidgets();
  void doubleClickOpensLiveRuntimePropertiesPopup();
  void componentPickerSelectsClickedWidgetWithoutActivatingIt();
  void selectedTreeRowKeepsTextVisibleInAllColumns();
};

void WidgetDebugDialogTest::listsWidgetsAndOutlinesTheSelectedOne() {
  QFrame target;
  target.setObjectName(QStringLiteral("inspectedFrame"));
  target.setFrameShape(QFrame::NoFrame);
  target.setStyleSheet(QStringLiteral("background-color: #202020;"));
  target.setFixedSize(120, 60);
  target.show();
  QVERIFY(QTest::qWaitForWindowExposed(&target));

  WidgetDebugDialog dialog;
  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("widgetDebugTree"));
  QVERIFY(tree);

  // Every widget of the running application is listed, by object name.
  const QList<QTreeWidgetItem *> found =
      tree->findItems(QStringLiteral("inspectedFrame"), Qt::MatchExactly | Qt::MatchRecursive);
  QCOMPARE(found.size(), 1);
  QCOMPARE(found.first()->text(1), QStringLiteral("QFrame"));

  // Selecting a row outlines that widget and nothing else.
  QVERIFY(!dialog.highlightedWidget());
  tree->setCurrentItem(found.first());
  QCOMPARE(dialog.highlightedWidget(), &target);
  const auto *overlay = target.findChild<QWidget *>(WidgetDebugDialog::overlayObjectName());
  QVERIFY(overlay);
  QCOMPARE(overlay->geometry(), target.rect());

  // The outline is one #F0A0A4 border around the widget; the fill underneath
  // stays the widget's own.
  const QImage shot = target.grab().toImage();
  const QColor border = WidgetDebugDialog::highlightColor();
  const int right = shot.width() - 1;
  const int bottom = shot.height() - 1;
  struct Probe {
    QPoint point;
    bool isBorder;
  } probes[] = {
      {{0, 0}, true},
      {{0, bottom}, true},
      {{right, shot.height() / 2}, true},
      {{shot.width() / 2, bottom}, true},
      {{right, bottom}, true},
      {{shot.width() / 2, shot.height() / 2}, false},
  };
  for (const Probe &probe : probes) {
    QCOMPARE(QColor(shot.pixel(probe.point)) == border, probe.isBorder);
  }

  // A resized widget moves its outline with it.
  target.resize(160, 80);
  QCoreApplication::processEvents();
  QCOMPARE(overlay->geometry(), target.rect());

  // Selecting another row, or nothing, drops the outline again.
  tree->setCurrentItem(nullptr);
  QVERIFY(!dialog.highlightedWidget());
  QVERIFY(!target.findChild<QWidget *>(WidgetDebugDialog::overlayObjectName()));
}

void WidgetDebugDialogTest::filtersTheTreeAndNamesUnnamedWidgets() {
  QFrame host;
  host.setObjectName(QStringLiteral("filterHost"));
  auto *layout = new QVBoxLayout(&host);
  auto *caption = new QLabel(QStringLiteral("Pause playback"), &host);
  auto *skip = new QPushButton(QStringLiteral("Skip"), &host);
  skip->setObjectName(QStringLiteral("skipButton"));
  layout->addWidget(caption);
  layout->addWidget(skip);
  host.resize(240, 120);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  WidgetDebugDialog dialog;
  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("widgetDebugTree"));
  QVERIFY(tree);

  // A widget without an object name is not just "(unnamed)": it is listed by
  // class and by the text it shows, so it can be searched for.
  const QList<QTreeWidgetItem *> labelled =
      tree->findItems(QStringLiteral("Pause playback"), Qt::MatchContains | Qt::MatchRecursive);
  QCOMPARE(labelled.size(), 1);
  QCOMPARE(labelled.first()->text(0), QStringLiteral("QLabel — Pause playback"));
  QCOMPARE(labelled.first()->text(1), QStringLiteral("QLabel"));

  const QList<QTreeWidgetItem *> named =
      tree->findItems(QStringLiteral("skipButton"), Qt::MatchExactly | Qt::MatchRecursive);
  QCOMPARE(named.size(), 1);

  auto *filter = dialog.findChild<QLineEdit *>(QStringLiteral("widgetDebugFilter"));
  QVERIFY(filter);
  filter->setText(QStringLiteral("skipButton"));

  QVERIFY(!named.first()->isHidden());
  QVERIFY(labelled.first()->isHidden());
  // The host row stays: it leads to the match.
  QTreeWidgetItem *hostItem = named.first()->parent();
  QVERIFY(hostItem);
  QVERIFY(!hostItem->isHidden());

  // Searching by text finds the unnamed label again, and clearing shows all.
  filter->setText(QStringLiteral("Pause"));
  QVERIFY(!labelled.first()->isHidden());
  QVERIFY(named.first()->isHidden());
  filter->clear();
  QVERIFY(!labelled.first()->isHidden());
  QVERIFY(!named.first()->isHidden());
}

void WidgetDebugDialogTest::doubleClickOpensLiveRuntimePropertiesPopup() {
  QPushButton target(QStringLiteral("Inspect Me"));
  target.setObjectName(QStringLiteral("inspectedButton"));
  target.resize(110, 34);
  target.show();
  QVERIFY(QTest::qWaitForWindowExposed(&target));

  WidgetDebugDialog dialog;
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("widgetDebugTree"));
  QVERIFY(tree);
  const QList<QTreeWidgetItem *> found =
      tree->findItems(QStringLiteral("inspectedButton"), Qt::MatchExactly | Qt::MatchRecursive);
  QCOMPARE(found.size(), 1);

  tree->scrollToItem(found.first());
  QApplication::processEvents();
  const QRect rect = tree->visualItemRect(found.first());
  QVERIFY(rect.isValid());
  const QPointF localPos = rect.center().toPointF();
  const QPointF globalPos = tree->viewport()->mapToGlobal(rect.center()).toPointF();
  QMouseEvent press1(QEvent::MouseButtonPress, localPos, globalPos, Qt::LeftButton,
                     Qt::LeftButton, Qt::NoModifier);
  QMouseEvent release1(QEvent::MouseButtonRelease, localPos, globalPos, Qt::LeftButton,
                       Qt::NoButton, Qt::NoModifier);
  QMouseEvent dblClick(QEvent::MouseButtonDblClick, localPos, globalPos, Qt::LeftButton,
                       Qt::LeftButton, Qt::NoModifier);
  QMouseEvent release2(QEvent::MouseButtonRelease, localPos, globalPos, Qt::LeftButton,
                       Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(tree->viewport(), &press1);
  QApplication::sendEvent(tree->viewport(), &release1);
  QApplication::sendEvent(tree->viewport(), &dblClick);
  QApplication::sendEvent(tree->viewport(), &release2);

  auto *props =
      dialog.findChild<WidgetPropertiesDialog *>(WidgetPropertiesDialog::dialogObjectName());
  QVERIFY(props);
  QTRY_VERIFY(props->isVisible());
  QCOMPARE(props->inspectedWidget(), &target);
  QVERIFY(props->tree()->topLevelItemCount() > 0);

  // The properties tree is the readable one: it takes the theme's body size
  // rather than the dense tree size, through the shared text-style contract.
  QCOMPARE(props->tree()->property(CommonUi::StyleProperties::FontScale).toInt(), 0);
  QCOMPARE(props->tree()->font().pixelSize(), CommonUi::themeFontPixelSize());

  target.resize(155, 48);
  props->refreshValues();
  const QList<QTreeWidgetItem *> geomRows = props->tree()->findItems(
      QStringLiteral("geometry"), Qt::MatchExactly | Qt::MatchRecursive);
  QCOMPARE(geomRows.size(), 1);
  QVERIFY(geomRows.first()->text(1).contains(QStringLiteral("155×48")));
}

void WidgetDebugDialogTest::componentPickerSelectsClickedWidgetWithoutActivatingIt() {
  int clicks = 0;
  QPushButton target(QStringLiteral("Do Not Fire"));
  target.setObjectName(QStringLiteral("pickTarget"));
  QObject::connect(&target, &QPushButton::clicked, [&clicks]() { ++clicks; });
  target.resize(120, 40);
  target.show();
  QVERIFY(QTest::qWaitForWindowExposed(&target));

  WidgetDebugDialog dialog;
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *picker = dialog.findChild<QPushButton *>(QStringLiteral("widgetDebugPicker"));
  QVERIFY(picker);

  picker->click();
  QVERIFY(dialog.isPicking());
  QTest::keyClick(&dialog, Qt::Key_Escape);
  QVERIFY(!dialog.isPicking());

  picker->click();
  QVERIFY(dialog.isPicking());
  QTest::mouseClick(&target, Qt::LeftButton);
  QCOMPARE(clicks, 0);
  QVERIFY(!dialog.isPicking());
  QCOMPARE(dialog.highlightedWidget(), &target);
}

void WidgetDebugDialogTest::selectedTreeRowKeepsTextVisibleInAllColumns() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::applyTheme(qApp);

  QFrame target;
  target.setObjectName(QStringLiteral("rowColorTarget"));
  target.resize(100, 40);
  target.show();
  QVERIFY(QTest::qWaitForWindowExposed(&target));

  WidgetDebugDialog dialog;
  dialog.resize(720, 400);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("widgetDebugTree"));
  QVERIFY(tree);
  const QList<QTreeWidgetItem *> found =
      tree->findItems(QStringLiteral("rowColorTarget"), Qt::MatchExactly | Qt::MatchRecursive);
  QCOMPARE(found.size(), 1);

  tree->scrollToItem(found.first());
  tree->setCurrentItem(found.first());
  QCoreApplication::processEvents();

  const QImage shot = tree->viewport()->grab().toImage();
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  const QModelIndex rowCol0 = tree->currentIndex();
  QVERIFY(rowCol0.isValid());
  for (int col = 0; col < 3; ++col) {
    const QRect cell = tree->visualRect(rowCol0.siblingAtColumn(col));
    bool hasTextPixel = false;
    for (int y = cell.top() + 2; y <= cell.bottom() - 2 && !hasTextPixel; ++y) {
      for (int x = cell.left() + 2; x <= cell.right() - 2 && !hasTextPixel; ++x) {
        if (QColor(shot.pixel(x, y)) != selection) {
          hasTextPixel = true;
        }
      }
    }
    QVERIFY2(hasTextPixel, qPrintable(QStringLiteral("column %1 text was erased").arg(col)));
  }
}

QTEST_MAIN(WidgetDebugDialogTest)
#include "widget_debug_dialog_test.moc"
