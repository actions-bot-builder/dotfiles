#include <common-qt/meter_bar.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>

#include "../src/ui/style/generated_theme_roles.h"
#include <QImage>
#include <QtTest>

#include <algorithm>

namespace {

bool isNear(const QColor &pixel, const QColor &target, int tolerance = 40) {
  return std::abs(pixel.red() - target.red()) <= tolerance
      && std::abs(pixel.green() - target.green()) <= tolerance
      && std::abs(pixel.blue() - target.blue()) <= tolerance;
}

/// Pixels within `tolerance` of `target`, counting the face's gradient stops as
/// the same colour.
int pixelsNear(const QImage &image, const QColor &target, int tolerance = 40) {
  int count = 0;
  for (int x = 0; x < image.width(); ++x) {
    for (int y = 0; y < image.height(); ++y) {
      if (isNear(image.pixelColor(x, y), target, tolerance)) {
        ++count;
      }
    }
  }
  return count;
}

int changedPixels(const QImage &first, const QImage &second) {
  Q_ASSERT(first.size() == second.size());
  int count = 0;
  for (int y = 0; y < first.height(); ++y) {
    for (int x = 0; x < first.width(); ++x) {
      if (first.pixel(x, y) != second.pixel(x, y)) {
        ++count;
      }
    }
  }
  return count;
}

int lowestChangedRow(const QImage &first, const QImage &second) {
  Q_ASSERT(first.size() == second.size());
  for (int y = first.height() - 1; y >= 0; --y) {
    for (int x = 0; x < first.width(); ++x) {
      if (first.pixel(x, y) != second.pixel(x, y)) {
        return y;
      }
    }
  }
  return -1;
}

QImage render(CommonUi::MeterBar &bar) { return bar.grab().toImage(); }

} // namespace

class MeterBarTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void usesContractGeometry();
  void valueClampsToTheRange();
  void valuePaintsTheFillRole();
  void emptyTrackPaintsNoFill();
  void captionAddsALineAboveTheTrack();
  void indeterminateSlidesOnlyWhileVisible();
};

void MeterBarTest::initTestCase() {
  // The suite must not depend on whatever theme the developer saved.
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  qApp->setStyleSheet(CommonUi::getApplicationStylesheet(QString()));
}

void MeterBarTest::usesContractGeometry() {
  CommonUi::MeterBar bar;
  QCOMPARE(bar.sizeHint().height(),
           CommonUi::scalePx(CommonUi::ThemeCore::ContractMeterHeightPx));
  QCOMPARE(bar.sizeHint().width(),
           CommonUi::scalePx(CommonUi::ThemeCore::ContractMeterPreferredWidthPx));
}

void MeterBarTest::valueClampsToTheRange() {
  CommonUi::MeterBar bar;
  bar.setRange(0, 100);
  bar.setValue(140);
  QCOMPARE(bar.value(), 100);
  QCOMPARE(bar.fraction(), 1.0);

  bar.setValue(-5);
  QCOMPARE(bar.value(), 0);
  QCOMPARE(bar.fraction(), 0.0);

  // A caller that narrows the range while holding a value pushes it in.
  bar.setValue(80);
  bar.setRange(20, 60);
  QCOMPARE(bar.value(), 60);
  QCOMPARE(bar.fraction(), 1.0);

  // A degenerate range has no proportion to report, and must not divide by it.
  bar.setRange(10, 10);
  QCOMPARE(bar.fraction(), 0.0);

  // Widening the range keeps the value but shrinks its chunk.
  bar.setRange(0, 100);
  bar.setValue(50);
  bar.setFillRole(CommonUi::ColorRole::Success);
  bar.resize(160, bar.sizeHint().height());
  const int halfWidth = pixelsNear(render(bar), CommonUi::themeColor(CommonUi::ColorRole::Success));
  bar.setRange(0, 200);
  QCOMPARE(bar.value(), 50);
  QCOMPARE(bar.fraction(), 0.25);
  QVERIFY(pixelsNear(render(bar), CommonUi::themeColor(CommonUi::ColorRole::Success)) < halfWidth);
}

void MeterBarTest::valuePaintsTheFillRole() {
  CommonUi::MeterBar bar;
  bar.setFillRole(CommonUi::ColorRole::Success);
  bar.setRange(0, 100);
  bar.setValue(100);
  bar.resize(160, bar.sizeHint().height());

  const QImage image = render(bar);
  QVERIFY2(pixelsNear(image, CommonUi::themeColor(CommonUi::ColorRole::Success)) > 0,
           "the full track is not painted in the fill role");

  // Half a bar leaves the other half on the track, so the face cannot cover
  // the whole width.
  bar.setValue(50);
  const QImage half = render(bar);
  QVERIFY(pixelsNear(half, CommonUi::themeColor(CommonUi::ColorRole::Success)) <
          pixelsNear(image, CommonUi::themeColor(CommonUi::ColorRole::Success)));

  // Warning and Error are the caller's whole vocabulary for "nearly full".
  bar.setFillRole(CommonUi::ColorRole::Warning);
  bar.setValue(100);
  QVERIFY(pixelsNear(render(bar), CommonUi::themeColor(CommonUi::ColorRole::Warning)) > 0);
}

void MeterBarTest::emptyTrackPaintsNoFill() {
  CommonUi::MeterBar bar;
  bar.setFillRole(CommonUi::ColorRole::Success);
  bar.setRange(0, 100);
  bar.setValue(0);
  bar.resize(160, bar.sizeHint().height());

  const QImage image = render(bar);
  QCOMPARE(pixelsNear(image, CommonUi::themeColor(CommonUi::ColorRole::Success)), 0);
  QVERIFY(pixelsNear(image, CommonUi::themeColor(CommonUi::ColorRole::PressedSurface)) > 0);
}

void MeterBarTest::captionAddsALineAboveTheTrack() {
  CommonUi::MeterBar bar;
  const int bareHeight = bar.sizeHint().height();

  bar.setCaption(QStringLiteral("860.3 GB / 1.0 TiB (84%)"));
  const int captionedHeight = bar.sizeHint().height();
  QVERIFY(captionedHeight > bareHeight);

  bar.setCaption(QString());
  QCOMPARE(bar.sizeHint().height(), bareHeight);

  // Changing the value must alter pixels only in the track's reserved bottom
  // area; compare states instead of matching a palette colour, which can also
  // occur in antialiased caption ink.
  bar.setValue(0);
  bar.setFillRole(CommonUi::ColorRole::Success);
  bar.setCaption(QStringLiteral("full"));
  bar.resize(160, bar.sizeHint().height());
  const QImage empty = render(bar);
  bar.setValue(100);
  const QImage full = render(bar);
  const int captionAreaHeight = captionedHeight - bareHeight;
  QCOMPARE(changedPixels(empty.copy(0, 0, empty.width(), captionAreaHeight),
                         full.copy(0, 0, full.width(), captionAreaHeight)), 0);
  QCOMPARE(lowestChangedRow(empty, full), full.height() - 1);
}

void MeterBarTest::indeterminateSlidesOnlyWhileVisible() {
  CommonUi::MeterBar bar;
  bar.setFillRole(CommonUi::ColorRole::Accent);
  bar.resize(120, bar.sizeHint().height());
  bar.setIndeterminate(true);

  // A hidden bar must not keep a timer alive for a chunk nobody can see.
  QTest::qWait(80);
  QCOMPARE(bar.property("slidePosition").toReal(), 0.0);

  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));
  QTRY_VERIFY(bar.property("slidePosition").toReal() > 0.0);

  // A determinate value ignores the slide: two grabs of the same value agree.
  bar.setIndeterminate(false);
  bar.setRange(0, 100);
  bar.setValue(30);
  QCOMPARE(bar.property("slidePosition").toReal(), 0.0);
  QCOMPARE(render(bar), render(bar));
}

QTEST_MAIN(MeterBarTest)
#include "meter_bar_test.moc"
