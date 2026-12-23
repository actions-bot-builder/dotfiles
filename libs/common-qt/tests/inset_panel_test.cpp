#include <common-qt/inset_panel.h>
#include <common-qt/theme.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QMargins>
#include <QtTest>

#include <algorithm>

class InsetPanelTest : public QObject {
  Q_OBJECT
private slots:
  void providesTheSharedInsetRowAndDivider();
};

void InsetPanelTest::providesTheSharedInsetRowAndDivider() {
  CommonUi::InsetPanel panel;
  auto *layout = panel.contentLayout();
  QVERIFY(layout);
  QCOMPARE(panel.layout(), layout);
  QVERIFY(CommonUi::styleVariant(&panel) == CommonUi::StyleVariant::Panel);

  const int horizontalInset = CommonUi::scalePx(8);
  const int verticalInset = CommonUi::scalePx(1);
  QCOMPARE(layout->contentsMargins(),
           QMargins(horizontalInset, verticalInset, horizontalInset, verticalInset));
  QCOMPARE(layout->spacing(), CommonUi::scalePx(6));
  const int panelHeight = std::max(CommonUi::smallControlHeight(),
                                   CommonUi::themeFontPixelSize() + 2 * verticalInset);
  QCOMPARE(panel.minimumHeight(), panelHeight);
  QCOMPARE(panel.maximumHeight(), panelHeight);

  auto *value = new QLabel(QStringLiteral("value"), &panel);
  layout->addWidget(value, 0, Qt::AlignVCenter);
  auto *divider = panel.addDivider();
  QVERIFY(divider);
  QVERIFY(CommonUi::styleVariant(divider) == CommonUi::StyleVariant::Divider);
  QCOMPARE(divider->parentWidget(), &panel);
  QCOMPARE(divider->minimumWidth(), CommonUi::scalePx(1));
  QCOMPARE(divider->maximumWidth(), CommonUi::scalePx(1));
  QCOMPARE(layout->count(), 2);

  panel.show();
  QTRY_COMPARE(divider->height(),
               panel.height() - layout->contentsMargins().top() - layout->contentsMargins().bottom());
}

QTEST_MAIN(InsetPanelTest)
#include "inset_panel_test.moc"
