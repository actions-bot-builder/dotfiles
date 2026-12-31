#include <common-qt/panel.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QtTest>

class PanelTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void usesTheSharedRecessedPanelVariant();
  void contentLayoutHasNoOuterMargins();
  void paintsTheSurfaceAndInsetShade();
};

void PanelTest::initTestCase() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
  CommonUi::applyTheme(qApp);
}

void PanelTest::usesTheSharedRecessedPanelVariant() {
  CommonUi::Panel panel;
  QVERIFY(CommonUi::styleVariant(&panel) == CommonUi::StyleVariant::Panel);
}

void PanelTest::contentLayoutHasNoOuterMargins() {
  CommonUi::Panel panel;
  auto *child = new QWidget;
  panel.contentLayout()->addWidget(child);
  panel.resize(220, 120);
  panel.show();
  QVERIFY(QTest::qWaitForWindowExposed(&panel));

  const QMargins margins = panel.contentLayout()->contentsMargins();
  QCOMPARE(margins, QMargins(0, 0, 0, 0));
  QCOMPARE(child->geometry(), QRect(QPoint(0, 0), panel.size()));
}

void PanelTest::paintsTheSurfaceAndInsetShade() {
  QWidget host;
  host.setStyleSheet(QString());
  host.resize(260, 160);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  auto *panel = new CommonUi::Panel(&host);
  panel->setGeometry(20, 20, 220, 120);
  panel->show();
  QApplication::processEvents();

  const QImage image = host.grab().toImage();
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  const QColor center = image.pixelColor(130, 80);
  QCOMPARE(center.rgb(), surface.rgb());

  // The inset shade darkens the top edge relative to the flat centre.
  const QColor edge = image.pixelColor(130, 22);
  QVERIFY(edge.red() < surface.red() || edge.green() < surface.green() ||
          edge.blue() < surface.blue());
}

QTEST_MAIN(PanelTest)
#include "panel_test.moc"
