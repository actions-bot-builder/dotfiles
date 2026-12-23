#include <common-qt/table_action_column.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QLayoutItem>
#include <QSpacerItem>
#include <QVBoxLayout>
#include <QtTest>

#include <algorithm>
#include <cmath>

namespace {

CommonUi::TableCellAction makeAction(const QString &text, const QString &objectName,
                                     std::function<void()> handler, bool enabled = true) {
  CommonUi::TableCellAction action;
  action.text = text;
  action.objectName = objectName;
  action.tooltip = text + QStringLiteral(" the row");
  action.enabled = enabled;
  action.handler = std::move(handler);
  return action;
}

} // namespace

class TableActionColumnTest : public QObject {
  Q_OBJECT

private slots:
  void buildsButtonsInOrder();
  void runsOnlyTheClickedHandler();
  void disabledActionIsInert();
  void cellObjectNameAndStretch();
  void styleVariantAndIconAreApplied();
  void buttonsPaintTheirLabelsInsideTheCell();
};

void TableActionColumnTest::buildsButtonsInOrder() {
  QWidget parent;
  const QList<CommonUi::TableCellAction> actions{
      makeAction(QStringLiteral("Open"), QStringLiteral("openButton"), []() {}),
      makeAction(QStringLiteral("Delete"), QStringLiteral("deleteButton"), []() {}),
  };

  QWidget *cell = CommonUi::buildTableActionCell(&parent, actions, QStringLiteral("rowActions"));
  QVERIFY(cell);
  QCOMPARE(cell->objectName(), QStringLiteral("rowActions"));
  // The style paints no background behind a cell widget, so the row shows
  // through without a per-cell stylesheet.
  QVERIFY(cell->styleSheet().isEmpty());
  QVERIFY(!cell->testAttribute(Qt::WA_StyledBackground));

  const QList<QPushButton *> buttons = cell->findChildren<QPushButton *>();
  QCOMPARE(buttons.size(), 2);

  QCOMPARE(buttons[0]->text(), QStringLiteral("Open"));
  QCOMPARE(buttons[0]->objectName(), QStringLiteral("openButton"));
  QCOMPARE(buttons[0]->toolTip(), QStringLiteral("Open the row"));
  QVERIFY(buttons[0]->property(CommonUi::StyleProperties::SmallButton).toBool());
  QVERIFY(buttons[0]->isEnabled());

  QCOMPARE(buttons[1]->text(), QStringLiteral("Delete"));
  QCOMPARE(buttons[1]->objectName(), QStringLiteral("deleteButton"));
  QCOMPARE(buttons[1]->toolTip(), QStringLiteral("Delete the row"));
}

void TableActionColumnTest::buttonsPaintTheirLabelsInsideTheCell() {
  QWidget parent;
  const QList<CommonUi::TableCellAction> actions{
      makeAction(QStringLiteral("Add"), QStringLiteral("addButton"), []() {}),
      makeAction(QStringLiteral("View"), QStringLiteral("viewButton"), []() {}),
  };
  QWidget *cell = CommonUi::buildTableActionCell(&parent, actions);
  // The watch-order rows are 26 px tall; the cell widget is stretched to it.
  auto *layout = new QVBoxLayout(&parent);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(cell);
  parent.resize(240, 26);
  parent.show();
  QVERIFY(QTest::qWaitForWindowExposed(&parent));
  QApplication::processEvents();

  const auto buttons = cell->findChildren<QPushButton *>();
  QCOMPARE(buttons.size(), 2);
  for (auto *button : buttons) {
    // Padding on both sides of the label, not a box the text touches.
    QVERIFY(button->width()
            >= button->fontMetrics().horizontalAdvance(button->text())
                + 2 * CommonUi::scalePx(8));
  }
  // Leading inset, with surplus space after the last button.
  QVERIFY(buttons.first()->geometry().left() > 0);
  QVERIFY(buttons.last()->geometry().right() < cell->width() - 1);
  QCOMPARE(buttons.at(1)->geometry().left() - buttons.at(0)->geometry().right() - 1,
           CommonUi::scalePx(4));
  // A little air above and below keeps the button borders off the row rules.
  QCOMPARE(buttons.first()->height(),
           std::max(CommonUi::scalePx(16), CommonUi::smallControlHeight() - CommonUi::scalePx(4)));
  QVERIFY(buttons.first()->geometry().top() >= CommonUi::scalePx(2));
  QVERIFY(cell->height() - (buttons.first()->geometry().top() + buttons.first()->height())
          >= CommonUi::scalePx(2));

  const QImage shot = cell->grab().toImage();
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::AccentText);
  int painted = 0;
  for (int y = 0; y < shot.height(); ++y) {
    for (int x = 0; x < shot.width(); ++x) {
      const QColor pixel = shot.pixelColor(x, y);
      if (std::abs(pixel.red() - ink.red()) < 60 && std::abs(pixel.green() - ink.green()) < 60
          && std::abs(pixel.blue() - ink.blue()) < 60) {
        ++painted;
      }
    }
  }
  QVERIFY2(painted > 40, "the cell's buttons do not paint their labels");
}

void TableActionColumnTest::runsOnlyTheClickedHandler() {
  QWidget parent;
  int openCalls = 0;
  int deleteCalls = 0;
  const QList<CommonUi::TableCellAction> actions{
      makeAction(QStringLiteral("Open"), QStringLiteral("openButton"),
                 [&openCalls]() { ++openCalls; }),
      makeAction(QStringLiteral("Delete"), QStringLiteral("deleteButton"),
                 [&deleteCalls]() { ++deleteCalls; }),
  };

  QWidget *cell = CommonUi::buildTableActionCell(&parent, actions);
  auto *openButton = cell->findChild<QPushButton *>(QStringLiteral("openButton"));
  auto *deleteButton = cell->findChild<QPushButton *>(QStringLiteral("deleteButton"));
  QVERIFY(openButton);
  QVERIFY(deleteButton);

  openButton->click();
  QCOMPARE(openCalls, 1);
  QCOMPARE(deleteCalls, 0);

  deleteButton->click();
  QCOMPARE(openCalls, 1);
  QCOMPARE(deleteCalls, 1);
}

void TableActionColumnTest::disabledActionIsInert() {
  QWidget parent;
  int calls = 0;
  const QList<CommonUi::TableCellAction> actions{
      makeAction(
          QStringLiteral("Remove"), QStringLiteral("removeButton"), [&calls]() { ++calls; }, false),
  };

  QWidget *cell = CommonUi::buildTableActionCell(&parent, actions);
  auto *button = cell->findChild<QPushButton *>(QStringLiteral("removeButton"));
  QVERIFY(button);
  QVERIFY(!button->isEnabled());

  button->click();
  QCOMPARE(calls, 0);
}

void TableActionColumnTest::cellObjectNameAndStretch() {
  QWidget parent;
  const QList<CommonUi::TableCellAction> actions{
      makeAction(QStringLiteral("Add"), QStringLiteral("addButton"), []() {}),
      makeAction(QStringLiteral("View"), QStringLiteral("viewButton"), []() {}),
  };

  QWidget *named = CommonUi::buildTableActionCell(&parent, actions, QStringLiteral("cell"));
  auto *namedLayout = qobject_cast<QHBoxLayout *>(named->layout());
  QVERIFY(namedLayout);
  // The buttons come first and the stretch last, so they hug the leading edge.
  QCOMPARE(namedLayout->count(), 3);
  QVERIFY(namedLayout->itemAt(2)->spacerItem());

  QWidget *unnamed = CommonUi::buildTableActionCell(&parent, QList<CommonUi::TableCellAction>());
  QVERIFY(unnamed->objectName().isEmpty());
  QVERIFY(unnamed->styleSheet().isEmpty());
  QVERIFY(!unnamed->testAttribute(Qt::WA_StyledBackground));
  QCOMPARE(unnamed->layout()->count(), 1);
}

void TableActionColumnTest::styleVariantAndIconAreApplied() {
  QWidget parent;
  QPixmap pixmap(4, 4);
  pixmap.fill(Qt::blue);

  CommonUi::TableCellAction styled =
      makeAction(QStringLiteral("Trash"), QStringLiteral("trashButton"), []() {});
  styled.variant = CommonUi::StyleVariant::Danger;
  styled.icon = QIcon(pixmap);

  const QList<CommonUi::TableCellAction> actions{styled};
  QWidget *cell = CommonUi::buildTableActionCell(&parent, actions);
  auto *button = cell->findChild<QPushButton *>(QStringLiteral("trashButton"));
  QVERIFY(button);
  QVERIFY(CommonUi::styleVariant(button) == CommonUi::StyleVariant::Danger);
  QVERIFY(!button->icon().isNull());
}

QTEST_MAIN(TableActionColumnTest)
#include "table_action_column_test.moc"
