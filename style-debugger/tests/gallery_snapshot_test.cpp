// Photographs every gallery tab at one full-size canvas and compares it with
// the shared reference the PySide6 gallery renders for the same tab. The two
// debuggers are meant to be the same showcase, so a tab that drifts in either
// implementation fails here.
#include "tabs/common_components_tab.h"
#include "tabs/component_matrix_tab.h"
#include "tabs/dialogs_toasts_tab.h"
#include "tabs/editor_syntax_tab.h"
#include "tabs/ratings_meters_tab.h"
#include "tabs/standard_widgets_tab.h"
#include "tabs/theme_matrix_tab.h"
#include "tabs/views_delegates_tab.h"

#include <common-qt/issue_log.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>

#include <QApplication>
#include <QAbstractScrollArea>
#include <QCalendarWidget>
#include <QDateEdit>
#include <QDateTimeEdit>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QIcon>
#include <QImage>
#include <QLocale>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cstdlib>

namespace {

/// The canvas every tab is photographed on: wide and tall enough that no tab
/// has to scroll at the default scale, so a snapshot is the whole tab.
constexpr QSize kCanvas(1200, 1000);

/// A small antialiasing allowance for the cross-language comparison. Anything
/// beyond 1% of the tab is a real parity failure.
constexpr int kChannelTolerance = 12;
constexpr int kPixelBudgetPercent = 1;

/// The references live with the Python gallery's test, which reads the same
/// files: a snapshot only means something when both implementations answer to
/// it.
QString snapshotDir() {
#ifdef STYLE_DEBUGGER_SNAPSHOT_DIR
  return QStringLiteral(STYLE_DEBUGGER_SNAPSHOT_DIR);
#else
  return QDir(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath())
      .filePath(QStringLiteral("../../tests/snapshots/style-debugger"));
#endif
}

QString fixturePath(const QString &name) {
  return snapshotDir() + QStringLiteral("/%1.png").arg(name);
}

int channelDifference(QRgb lhs, QRgb rhs) {
  return std::max({std::abs(qRed(lhs) - qRed(rhs)), std::abs(qGreen(lhs) - qGreen(rhs)),
                   std::abs(qBlue(lhs) - qBlue(rhs))});
}

int differingPixels(const QImage &actual, const QImage &expected) {
  int differing = 0;
  for (int y = 0; y < actual.height(); ++y) {
    const auto *actualRow = reinterpret_cast<const QRgb *>(actual.constScanLine(y));
    const auto *expectedRow = reinterpret_cast<const QRgb *>(expected.constScanLine(y));
    for (int x = 0; x < actual.width(); ++x) {
      if (channelDifference(actualRow[x], expectedRow[x]) > kChannelTolerance) {
        ++differing;
      }
    }
  }
  return differing;
}

/// A failed comparison keeps both images next to the build tree so the
/// difference can be read without re-running the gallery.
QString saveFailureArtifacts(const QString &name, const QImage &actual, const QImage &expected) {
  QTemporaryDir output(QDir::current().filePath(QStringLiteral("style-gallery-snapshot-XXXXXX")));
  if (!output.isValid() || !actual.save(output.filePath(name + QStringLiteral(".actual.png")))) {
    return QStringLiteral("could not save actual image");
  }
  output.setAutoRemove(false);
  if (!expected.isNull() &&
      !expected.save(output.filePath(name + QStringLiteral(".expected.png")))) {
    return QStringLiteral("could not save expected image");
  }
  if (!expected.isNull() && actual.size() == expected.size()) {
    QImage diff(actual.size(), QImage::Format_RGB32);
    for (int y = 0; y < actual.height(); ++y) {
      for (int x = 0; x < actual.width(); ++x) {
        const bool differs =
            channelDifference(actual.pixel(x, y), expected.pixel(x, y)) > kChannelTolerance;
        diff.setPixel(x, y, differs ? qRgb(255, 0, 255) : qRgb(0, 0, 0));
      }
    }
    diff.save(output.filePath(name + QStringLiteral(".diff.png")));
  }
  return output.path();
}

} // namespace

/// One case per tab: the same tabs the PySide6 gallery shows, in the same order.
class GallerySnapshotTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();

  void standardWidgets();
  void viewsAndDelegates();
  void commonComponents();
  void componentMatrix();
  void ratingsAndMeters();
  void dialogsAndToasts();
  void themeAndContrast();
  void editorAndSyntax();

private:
  QImage capture(QWidget *page) const;
  void compareSnapshot(const QString &name, const QImage &image);

  QSet<QString> m_updates;
  bool m_updateAll = false;
};

void GallerySnapshotTest::initTestCase() {
  QLocale::setDefault(QLocale::c());
  const QString family = QStringLiteral("Atkinson Hyperlegible Next");
  for (const QString &weight : {QStringLiteral("Regular"), QStringLiteral("Bold")}) {
    const QString path = QDir(QStringLiteral(STYLE_DEBUGGER_SNAPSHOT_FONT_DIR))
                             .filePath(QStringLiteral("AtkinsonHyperlegibleNext-%1.ttf").arg(weight));
    const int id = QFontDatabase::addApplicationFont(path);
    QVERIFY2(QFontDatabase::applicationFontFamilies(id).contains(family), qPrintable(path));
  }

  // Give offscreen Qt the same icon inputs as the PySide6 snapshot suite.
  QIcon::setThemeSearchPaths(QStandardPaths::locateAll(
      QStandardPaths::GenericDataLocation, QStringLiteral("icons"),
      QStandardPaths::LocateDirectory));
  QIcon::setThemeName(QStringLiteral("breeze"));
  // The gallery is photographed in the default theme at the default scale: the
  // shared references belong to the checkout, not to this machine's theme.
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
  CommonUi::applyTheme(qApp);
  QVERIFY(qobject_cast<CommonUi::ProxyStyle *>(qApp->style()));
  // Subpixel antialiasing is a display preference; the PySide6 process and this
  // one resolve it differently on the same machine, and a comparison between
  // them needs one text rasterizer.
  QFont font = QApplication::font();
  font.setFamily(family);
  font.setStyleStrategy(
      QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
  QApplication::setFont(font);
  const QString update = qEnvironmentVariable("STYLE_DEBUGGER_UPDATE_SNAPSHOTS");
  m_updateAll = update == QLatin1String("1");
  if (!update.isEmpty() && !m_updateAll) {
    for (const QString &name : update.split(QLatin1Char(','))) {
      m_updates.insert(name.trimmed());
    }
  }
}

void GallerySnapshotTest::cleanupTestCase() {
  QVERIFY2(m_updates.isEmpty(), qPrintable(QStringLiteral("unknown snapshot names: %1")
                                                .arg(QStringList(m_updates.values()).join(
                                                    QStringLiteral(", ")))));
}

QImage GallerySnapshotTest::capture(QWidget *page) const {
  page->resize(kCanvas);
  page->show();
  if (!QTest::qWaitForWindowExposed(page)) {
    return QImage();
  }
  if (auto *scrollArea = qobject_cast<QAbstractScrollArea *>(page)) {
    if (scrollArea->horizontalScrollBar()->maximum() > 0 ||
        scrollArea->verticalScrollBar()->maximum() > 0) {
      qWarning("gallery tab still needs scrolling at the snapshot size");
      return QImage();
    }
  }
  // The first field of a fresh page takes focus on show and blinks a caret in
  // and out of the capture; the gallery is about its widgets, not about which
  // one happens to be focused.
  page->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  return page->grab().toImage();
}

void GallerySnapshotTest::compareSnapshot(const QString &name, const QImage &image) {
  const QString path = fixturePath(name);
  QVERIFY2(!image.isNull(), qPrintable(name));
  const QImage actual = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  const QImage expected = QImage(path).convertToFormat(actual.format());
  if (m_updateAll || m_updates.remove(name)) {
    if (actual != expected) {
      QVERIFY2(QDir().mkpath(snapshotDir()), qPrintable(snapshotDir()));
      QSaveFile file(path);
      QVERIFY2(file.open(QIODevice::WriteOnly) && actual.save(&file, "PNG") && file.commit(),
               qPrintable(path));
    }
    return;
  }
  if (expected.isNull() || actual.size() != expected.size()) {
    QFAIL(qPrintable(QStringLiteral("%1 expected %2×%3, rendered %4×%5. Artifacts: %6")
                         .arg(path)
                         .arg(expected.width())
                         .arg(expected.height())
                         .arg(actual.width())
                         .arg(actual.height())
                         .arg(saveFailureArtifacts(name, actual, expected))));
  }
  const int differing = differingPixels(actual, expected);
  const int pixels = actual.width() * actual.height();
  const int budget = pixels * kPixelBudgetPercent / 100;
  if (differing > budget) {
    QFAIL(qPrintable(QStringLiteral("%1 differs in %2 of %3 pixels (budget %4). Artifacts: %5")
                         .arg(path)
                         .arg(differing)
                         .arg(pixels)
                         .arg(budget)
                         .arg(saveFailureArtifacts(name, actual, expected))));
  }
}

void GallerySnapshotTest::standardWidgets() {
  StandardWidgetsTab tab;
  const QDate expectedDate(2025, 11, 19);
  auto *dateTime = tab.findChild<QDateTimeEdit *>();
  auto *date = tab.findChild<QDateEdit *>();
  auto *calendar = tab.findChild<QCalendarWidget *>();
  QVERIFY(dateTime);
  QVERIFY(date);
  QVERIFY(calendar);
  QCOMPARE(dateTime->date(), expectedDate);
  QCOMPARE(dateTime->time(), QTime(15, 41));
  QCOMPARE(date->date(), expectedDate);
  QCOMPARE(calendar->selectedDate(), expectedDate);

  const QImage image = capture(&tab);
  compareSnapshot(QStringLiteral("standard-widgets"), image);
}

void GallerySnapshotTest::viewsAndDelegates() {
  ViewsDelegatesTab tab;
  const QImage image = capture(&tab);
  compareSnapshot(QStringLiteral("views-delegates"), image);
}

void GallerySnapshotTest::commonComponents() {
  CommonComponentsTab tab;
  const QImage image = capture(&tab);
  compareSnapshot(QStringLiteral("common-components"), image);
}

void GallerySnapshotTest::componentMatrix() {
  ComponentMatrixTab tab;
  tab.resize(kCanvas);
  tab.show();
  if (!QTest::qWaitForWindowExposed(&tab)) {
    QFAIL("component matrix did not expose a window");
  }
  // The catalog intentionally scrolls. Capture the shared top-of-page view,
  // matching the QML gallery fixture's initial scroll position.
  tab.setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  compareSnapshot(QStringLiteral("component-matrix"), tab.grab().toImage());
}

void GallerySnapshotTest::ratingsAndMeters() {
  RatingsMetersTab tab;
  const QImage image = capture(&tab);
  compareSnapshot(QStringLiteral("ratings-meters"), image);
}

void GallerySnapshotTest::dialogsAndToasts() {
  CommonUi::IssueLog issues;
  DialogsToastsTab tab(&issues);
  const QImage image = capture(&tab);
  compareSnapshot(QStringLiteral("dialogs-toasts"), image);
}

void GallerySnapshotTest::themeAndContrast() {
  ThemeMatrixTab tab;
  const QImage image = capture(&tab);
  compareSnapshot(QStringLiteral("theme-contrast"), image);
}

void GallerySnapshotTest::editorAndSyntax() {
  EditorSyntaxTab tab;
  // The live gallery follows the user's fixed font. Pin the snapshot to the
  // DejaVu face installed by CI so this image does not vary by desktop font
  // preference.
  auto *editor = tab.findChild<QPlainTextEdit *>();
  QVERIFY(editor);
  QFont editorFont(QStringLiteral("DejaVu Sans Mono"));
  editorFont.setPointSize(13);
  editorFont.setStyleStrategy(
      QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
  editor->setFont(editorFont);
  const QImage image = capture(&tab);
  compareSnapshot(QStringLiteral("editor-syntax"), image);
}

QTEST_MAIN(GallerySnapshotTest)
#include "gallery_snapshot_test.moc"
