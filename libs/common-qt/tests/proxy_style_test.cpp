#include <common-qt/button_group.h>
#include <common-qt/compact_spin_box.h>
#include <common-qt/context_menu.h>
#include <common-qt/filter_pill_bar.h>
#include <common-qt/inline_label_edit.h>
#include <common-qt/proxy_style.h>
#include <common-qt/small_button.h>
#include <common-qt/splitter.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QAbstractItemView>
#include <QCalendarWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QIcon>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenuBar>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QScrollBar>
#include <QScopeGuard>
#include <QSlider>
#include <QStandardItemModel>
#include <QStyleFactory>
#include <QAbstractSpinBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QSpinBox>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyleOptionSlider>
#include <QHash>
#include <QHeaderView>
#include <QStringListModel>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWindow>
#include <QtTest>

#include <algorithm>
#include <cmath>

namespace {

QColor pixelAt(const QImage &image, int x, int y) { return QColor(image.pixel(x, y)); }

void verifyPopupTransparency(QWidget *popup) {
  QVERIFY(popup->windowHandle());
  QVERIFY(popup->windowHandle()->format().alphaBufferSize() > 0);
  const QImage image = popup->grab().toImage();
  const int right = image.width() - 1;
  const int bottom = image.height() - 1;
  for (const QPoint &corner : {QPoint(0, 0), QPoint(right, 0),
                               QPoint(0, bottom), QPoint(right, bottom)}) {
    QCOMPARE(image.pixelColor(corner).alpha(), 0);
  }
  QCOMPARE(image.pixelColor(right / 2, bottom / 2).alpha(), 255);
}

bool nearColor(const QColor &actual, const QColor &expected, int tolerance = 130) {
  return std::abs(actual.red() - expected.red()) <= tolerance &&
         std::abs(actual.green() - expected.green()) <= tolerance &&
         std::abs(actual.blue() - expected.blue()) <= tolerance;
}

/// Pixels close enough to `target` to be that ink rather than an antialiased
/// blend of it with the fill.
int inkPixels(const QImage &image, const QColor &target, int tolerance = 60) {
  int count = 0;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const QColor pixel = pixelAt(image, x, y);
      if (std::abs(pixel.red() - target.red()) <= tolerance
          && std::abs(pixel.green() - target.green()) <= tolerance
          && std::abs(pixel.blue() - target.blue()) <= tolerance) {
        ++count;
      }
    }
  }
  return count;
}

/// WCAG relative luminance, so a test can ask whether two rendered colours are
/// far enough apart to read rather than whether they are specific values.
double luminance(const QColor &colour) {
  const auto channel = [](double value) {
    const double srgb = value / 255.0;
    return srgb <= 0.03928 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * channel(colour.red()) + 0.7152 * channel(colour.green())
         + 0.0722 * channel(colour.blue());
}

double contrastRatio(const QColor &first, const QColor &second) {
  const double a = luminance(first);
  const double b = luminance(second);
  return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

/// The pixel in `area` that differs most from `fill`: the glyph ink of a button
/// whose text sits in that area, whatever colour the theme gave it.
QColor inkAgainst(const QImage &image, const QRect &area, const QColor &fill) {
  QColor best = fill;
  double bestContrast = 1.0;
  const QRect bounded = area.intersected(image.rect());
  for (int y = bounded.top(); y <= bounded.bottom(); ++y) {
    for (int x = bounded.left(); x <= bounded.right(); ++x) {
      const QColor pixel = pixelAt(image, x, y);
      const double contrast = contrastRatio(pixel, fill);
      if (contrast > bestContrast) {
        bestContrast = contrast;
        best = pixel;
      }
    }
  }
  return best;
}

QImage showAndGrab(QWidget *widget, const QSize &size = QSize()) {
  if (size.isValid()) {
    widget->resize(size);
  }
  widget->show();
  if (!QTest::qWaitForWindowExposed(widget)) {
    QTest::qFail("test widget was never exposed", __FILE__, __LINE__);
    return {};
  }
  QApplication::processEvents();
  return widget->grab().toImage();
}

}

class ProxyStyleTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void installsTheSharedPalette();
  void buttonFacesStayFlatWhileInsetSurfacesShade();
  void pluginRegistersTheStyleKey();
  void lineEditIsBorderlessUntilFocused();
  void focusUnderlineIsTwoPixelsTall();
  void lineEditShowsTheErrorUnderline();
  void pushButtonAnimatesHover();
  void toggledButtonBrightensOnHover();
  void buttonHoverReleasesFinishedAnimations();
  void treeExpansionReleasesReplacedAndFinishedAnimations();
  void smallButtonUsesTheDenseHeight();
  void variantsPaintTheirFill();
  void textStyleIsAPropertyContract();
  void pushButtonPaintsItsLabel();
  void pushButtonPaintsItsIcon();
  void watchlistButtonLabelsFit_data();
  void watchlistButtonLabelsFit();
  void defaultButtonsUseButtonSurface();
  void primaryButtonsHaveFlatFaces();
  void pressedButtonKeepsItsLabelReadable();
  void buttonVariantsKeepTheirFillWithoutOutlines();
  void smallButtonUsesPrimaryInk();
  void iconOnlyButtonCentresItsGlyph();
  void toolButtonMeasuresOnlyVisibleContent();
  void toolbarActionLabelsFit();
  void toolbarActionLabelsFit_data();
  void comboBoxPaintsItsCurrentText();
  void comboPopupKeepsItsCornersTransparent();
  void spinBoxShowsItsNumber();
  void checkBoxPaintsASquareIndicatorAndItsLabel();
  void menuUsesCompactTypeAndAHairline();
  void menuKeepsColoredIcons();
  void contextMenuKeepsEvenInsets();
  void menuHighlightsTheActiveItem();
  void menuTracksThePointer();
  void calendarPopupShowsTwoDigitDays();
  void menuFitsCustomFontsAndShortcuts();
  void menuFitsCustomFontsAndShortcuts_data();
  void sliderFollowsThePointer_data();
  void sliderFollowsThePointer();
  void sliderAnswersAClickAnywhereOnTheTrack_data();
  void sliderAnswersAClickAnywhereOnTheTrack();
  void menuBarTracksThePointerAcrossTitles();
  void menuShortcutsAreItalic();
  void scrollBarDrawsARailAndHandle();
  void scrollBarRailIsSquareAndOnlyTheHandleIsRounded();
  void tableHeaderIsNotCoveredByTheScrollBar();
  void listPanelRoundsItsCorners();
  void selectedFirstRowStaysInsidePanelEdges();
  void tableHeaderStaysInsideRoundedPanel();
  void genericFrameHasNoNativeOutline();
  void panelWidgetPaintsARoundedSurface();
  void tableFrameHasNoNativeOutline();
  void tableScrollBarsHavePaintedBackgrounds();
  void tableHeadersSeparateOnlyAdjacentSections();
  void tableRowBrushIsPainted();
  void tableViewInsetsItsCellContents();
  void listRowsLeaveVerticalPadding();
  void itemViewsTrackThePointer();
  void treeBranchLinesClearTheChevron();
  void segmentButtonsShareOneHeight();
  void primaryVariantKeepsSquareSegmentCorners();
  void hoveredSegmentKeepsItsInnerBorderVisible();
  void inlineLabelEditSizesItsEditorToTheText();
  void variantsKeepTheirInkReadable();
  void paneCornersMaskTheSurfaceBehind();
  void splitterEdgesSquareTheTouchingCorner();
  void splitterContactFollowsCurrentGeometry_data();
  void splitterContactFollowsCurrentGeometry();
  void compactHelperSwitchesTheDenseMetrics();
  void compactSpinBoxesMeasureLikeTheButtonsBesideThem();
  void dividerPaintsANeutralRule();
  void themeHelpersAreInvokable();

};

void ProxyStyleTest::initTestCase() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
}

void ProxyStyleTest::installsTheSharedPalette() {
  auto *style = CommonUi::installProxyStyle(qApp);
  QVERIFY(style);
  QCOMPARE(qobject_cast<CommonUi::ProxyStyle *>(qApp->style()), style);
  QCOMPARE(qApp->palette().color(QPalette::Window),
           CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
  QCOMPARE(qApp->palette().color(QPalette::Base),
           CommonUi::themeColor(CommonUi::ColorRole::Surface));
  QCOMPARE(qApp->palette().color(QPalette::Highlight),
           CommonUi::themeColor(CommonUi::ColorRole::Selection));
  QCOMPARE(qApp->font().pixelSize(), CommonUi::themeFontPixelSize());
}

void ProxyStyleTest::buttonFacesStayFlatWhileInsetSurfacesShade() {
  CommonUi::installProxyStyle(qApp);
  QImage image(160, 104, QImage::Format_ARGB32_Premultiplied);
  image.fill(CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
  QPainter painter(&image);
  QStyleOptionButton button;
  button.state = QStyle::State_Enabled;
  button.rect = QRect(8, 8, 64, 28);
  qApp->style()->drawControl(QStyle::CE_PushButtonBevel, &button, &painter);
  const QColor restFill = CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface);
  QCOMPARE(pixelAt(image, 40, 20), restFill);
  QCOMPARE(pixelAt(image, 40, 9), restFill);
  QCOMPARE(pixelAt(image, 40, 34), restFill);
  QCOMPARE(pixelAt(image, 9, 22), restFill);
  button.state |= QStyle::State_Sunken;
  button.rect.moveLeft(88);
  qApp->style()->drawControl(QStyle::CE_PushButtonBevel, &button, &painter);
  const QColor pressedFill = pixelAt(image, 120, 20);
  QVERIFY(luminance(pressedFill) < luminance(restFill));
  QCOMPARE(pixelAt(image, 120, 9), pressedFill);
  QCOMPARE(pixelAt(image, 120, 34), pressedFill);
  QCOMPARE(pixelAt(image, 89, 22), pressedFill);
  CommonUi::paintInsetSurface(&painter, QRectF(8, 48, 144, 48),
                              CommonUi::themeColor(CommonUi::ColorRole::Surface), 5);
  painter.end();
  QVERIFY(qGray(image.pixel(80, 48)) < qGray(image.pixel(80, 58)));
  QVERIFY(qGray(image.pixel(80, 95)) < qGray(image.pixel(80, 58)));
}

void ProxyStyleTest::pluginRegistersTheStyleKey() {
  // The plugin is found through QT_PLUGIN_PATH, which the test target points at
  // the build tree's plugins directory. A second style instance is what a
  // PySide6 process gets, so it must be constructible without common-qt.
#ifndef COMMONUI_TEST_STYLE_PLUGIN
  QSKIP("Configured without the commonui style plugin");
#endif
  QVERIFY2(QStyleFactory::keys().contains(CommonUi::ProxyStyle::styleKey()),
           "The built qcommonuistyle plugin did not register with QStyleFactory");
  QStyle *fromPlugin = QStyleFactory::create(CommonUi::ProxyStyle::styleKey());
  QVERIFY2(fromPlugin, "QStyleFactory could not create the commonui style plugin");
  QCOMPARE(fromPlugin->objectName(), CommonUi::ProxyStyle::styleKey());
  QCOMPARE(fromPlugin->standardPalette().color(QPalette::Window),
           CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
  delete fromPlugin;
}

void ProxyStyleTest::lineEditIsBorderlessUntilFocused() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *edit = new QLineEdit(QStringLiteral("watchlist"), &host);
  layout->addWidget(edit);
  host.resize(260, 80);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  // The first focusable widget is focused when the window shows; the rest
  // state is what this case is about.
  edit->clearFocus();
  QApplication::processEvents();

  const QImage rest = edit->grab().toImage();
  const QColor idle = CommonUi::themeColor(CommonUi::ColorRole::InputIdleSurface);
  const QColor hover = CommonUi::themeColor(CommonUi::ColorRole::InputHoverSurface);
  const QColor field = CommonUi::themeColor(CommonUi::ColorRole::InputSurface);
  const QColor restFill = pixelAt(rest, rest.width() / 2, 0);
  // No outer frame: every edge pixel is the editor's own fill, not a border.
  QCOMPARE(pixelAt(rest, 0, rest.height() / 2), restFill);
  QCOMPARE(pixelAt(rest, rest.width() - 1, rest.height() / 2), restFill);
  QVERIFY(pixelAt(rest, 1, rest.height() - 3) != restFill);
  QVERIFY(pixelAt(rest, rest.width() - 2, rest.height() - 3) != restFill);
  // The field is its own surface: a touch apart from the panel behind it, so an
  // input reads as an input without a border drawing it.
  QVERIFY2(restFill != CommonUi::themeColor(CommonUi::ColorRole::Surface),
           "the field is the panel behind it");
  QCOMPARE(restFill, idle);
  // A rounded corner is not filled, so the fill really is a rounded rect.
  QVERIFY(pixelAt(rest, 0, 0) != restFill);

  QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
  QApplication::sendEvent(edit, &enter);
  const auto centerFill = [edit]() {
    const QImage shot = edit->grab().toImage();
    return pixelAt(shot, shot.width() / 2, shot.height() / 2);
  };
  QTRY_COMPARE_WITH_TIMEOUT(centerFill(), hover, 1500);
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(edit, &leave);
  QTRY_COMPARE_WITH_TIMEOUT(centerFill(), idle, 1500);

  edit->setFocus();
  QApplication::processEvents();
  const QImage focused = edit->grab().toImage();
  const QColor accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
  // Focus is the darkest state: the field being typed in recedes to the input
  // surface, darker than the idle well and than the panel it sits on.
  QCOMPARE(pixelAt(focused, focused.width() / 2, focused.height() / 4), field);
  QVERIFY2(restFill != field, "rest and focus paint the same fill");
  QVERIFY(nearColor(pixelAt(focused, focused.width() / 2, focused.height() - 1), accent));
  QCOMPARE(pixelAt(focused, focused.width() / 2, focused.height() - 2), accent);
}

void ProxyStyleTest::focusUnderlineIsTwoPixelsTall() {
  // The rule under a focused field is a two-pixel line, measured instead of
  // assumed: following the corner arcs up the side edges, and a stray extra
  // pixel on the fill, both used to read as a three-to-six pixel border.
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *edit = new QLineEdit(QStringLiteral("watchlist"), &host);
  auto *spin = new QDoubleSpinBox(&host);
  spin->setValue(1.5);
  layout->addWidget(edit);
  layout->addWidget(spin);
  host.resize(260, 140);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  const auto underlinedRows = [](QWidget *widget) {
    widget->setFocus();
    QApplication::processEvents();
    const QImage shot = widget->grab().toImage();
    const QColor accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
    int rows = 0;
    for (int y = 0; y < shot.height(); ++y) {
      if (nearColor(pixelAt(shot, shot.width() / 2, y), accent)) {
        ++rows;
      }
    }
    return rows;
  };

  // The focused accent stroke matches WinUI's two-pixel highlight.
  const int expected = 2;
  QCOMPARE(underlinedRows(edit), expected);
  QCOMPARE(underlinedRows(spin), expected);
  const QColor focusedSurface =
      CommonUi::themeColor(CommonUi::ColorRole::InputSurface);
  edit->setFocus();
  QApplication::processEvents();
  const QImage focusedEdit = edit->grab().toImage();
  QCOMPARE(pixelAt(focusedEdit, focusedEdit.width() / 2, focusedEdit.height() / 4),
           focusedSurface);
  spin->setFocus();
  QApplication::processEvents();
  const QImage focusedSpin = spin->grab().toImage();
  QCOMPARE(pixelAt(focusedSpin, focusedSpin.width() / 2, focusedSpin.height() / 4),
           focusedSurface);

  const auto roundedEnds = [](QWidget *widget) {
    widget->setFocus();
    QApplication::processEvents();
    const QImage shot = widget->grab().toImage();
    const QColor accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
        return nearColor(pixelAt(shot, shot.width() / 2, shot.height() - 1), accent) &&
           nearColor(pixelAt(shot, 1, shot.height() - 3), accent) &&
           nearColor(pixelAt(shot, shot.width() - 2, shot.height() - 3), accent) &&
           !nearColor(pixelAt(shot, 0, shot.height() - 1), accent) &&
           !nearColor(pixelAt(shot, shot.width() - 1, shot.height() - 1), accent);
  };
  QVERIFY2(roundedEnds(edit), "the focused line edit underline should follow rounded corners");
  QVERIFY2(roundedEnds(spin), "the focused spin box underline should follow rounded corners");
}

void ProxyStyleTest::lineEditShowsTheErrorUnderline() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *edit = new QLineEdit(QStringLiteral("/does/not/exist"), &host);
  CommonUi::setValidationError(edit);
  QVERIFY(edit->property(CommonUi::StyleProperties::Validation).toBool());
  layout->addWidget(edit);
  host.resize(260, 80);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  QApplication::processEvents();

  const QImage shot = edit->grab().toImage();
  const QColor error = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
  QVERIFY(nearColor(pixelAt(shot, shot.width() / 2, shot.height() - 1), error));
  // The failed field is tinted but still borderless: edge and middle pixels
  // share one fill.
  const QColor edge = pixelAt(shot, shot.width() / 2, 0);
  QCOMPARE(edge, pixelAt(shot, shot.width() - 12, shot.height() / 2));
  QVERIFY(edge != CommonUi::themeColor(CommonUi::ColorRole::Surface));
}

void ProxyStyleTest::pushButtonAnimatesHover() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *button = new QPushButton(QStringLiteral("Run"), &host);
  layout->addWidget(button);
  host.resize(240, 80);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  QApplication::processEvents();

  const auto fill = [button]() {
    const QImage shot = button->grab().toImage();
    return pixelAt(shot, 8, shot.height() / 2);
  };
  const QColor rest = fill();
  QCOMPARE(rest, CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface));

  QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
  QApplication::sendEvent(button, &enter);
  QTRY_VERIFY_WITH_TIMEOUT(fill() != rest, 1500);

  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(button, &leave);
  QTRY_COMPARE_WITH_TIMEOUT(fill(), rest, 1500);
}

// A toggled button keeps its selection fill, but the pointer lifts it one step
// (#2c3d5e -> #415987) so it still reads as a button that can be pressed again.
void ProxyStyleTest::toggledButtonBrightensOnHover() {
  CommonUi::installProxyStyle(qApp);
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *button = new QPushButton(QStringLiteral("All Tracks"), &host);
  button->setCheckable(true);
  button->setChecked(true);
  button->setFixedSize(160, 30);
  layout->addWidget(button);
  showAndGrab(&host, QSize(260, 80));

  const QColor toggled = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  const QColor hovered = CommonUi::themeColor(CommonUi::ColorRole::ToggledButtonHover);
  QCOMPARE(toggled, QColor(QStringLiteral("#2c3d5e")));
  QCOMPARE(hovered, QColor(QStringLiteral("#415987")));

  const auto fill = [button]() {
    const QImage shot = button->grab().toImage();
    return pixelAt(shot, 8, shot.height() / 2);
  };
  QCOMPARE(fill(), toggled);

  QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
  QApplication::sendEvent(button, &enter);
  QTRY_COMPARE_WITH_TIMEOUT(fill(), hovered, 1500);

  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(button, &leave);
  QTRY_COMPARE_WITH_TIMEOUT(fill(), toggled, 1500);
}

void ProxyStyleTest::buttonHoverReleasesFinishedAnimations() {
  CommonUi::installProxyStyle(qApp);
  QPushButton button(QStringLiteral("Run"));
  button.show();
  QVERIFY(QTest::qWaitForWindowExposed(&button));
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(&button, &leave);
  QTRY_VERIFY(button.findChildren<QVariantAnimation *>().isEmpty());

  QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
  QApplication::sendEvent(&button, &enter);
  const auto animations = button.findChildren<QVariantAnimation *>();
  QVERIFY(!animations.isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(
      std::none_of(button.children().cbegin(), button.children().cend(), [](QObject *child) {
        const auto *animation = qobject_cast<QVariantAnimation *>(child);
        return animation && animation->state() == QAbstractAnimation::Running;
      }), 1000);
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCOMPARE(button.findChildren<QVariantAnimation *>().size(), 0);
}

void ProxyStyleTest::treeExpansionReleasesReplacedAndFinishedAnimations() {
  CommonUi::installProxyStyle(qApp);
  QStandardItemModel model;
  for (const QString &label : {QStringLiteral("First"), QStringLiteral("Second")}) {
    auto *parent = new QStandardItem(label);
    parent->appendRow(new QStandardItem(QStringLiteral("Child")));
    model.appendRow(parent);
  }
  QTreeView tree;
  tree.setModel(&model);
  tree.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tree));

  tree.expand(model.index(0, 0));
  tree.expand(model.index(1, 0));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCOMPARE(tree.findChildren<QVariantAnimation *>().size(), 1);
  QTRY_VERIFY_WITH_TIMEOUT(tree.findChildren<QVariantAnimation *>().isEmpty(), 1000);
  QCOMPARE(model.data(tree.indexBelow(model.index(1, 0))).toString(), QStringLiteral("Child"));
}

void ProxyStyleTest::smallButtonUsesTheDenseHeight() {
  CommonUi::SmallButton button(QStringLiteral("+ Tag"));
  QCOMPARE(button.sizeHint().height(), CommonUi::smallControlHeight());
}

void ProxyStyleTest::variantsPaintTheirFill() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *primary = new QPushButton(QStringLiteral("Save"), &host);
  CommonUi::setStyleVariant(primary, CommonUi::StyleVariant::Primary);
  auto *danger = new QPushButton(QStringLiteral("Delete"), &host);
  CommonUi::setStyleVariant(danger, CommonUi::StyleVariant::Danger);
  layout->addWidget(primary);
  layout->addWidget(danger);
  host.resize(240, 120);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  QApplication::processEvents();

  const auto fill = [](QWidget *widget) {
    const QImage shot = widget->grab().toImage();
    return pixelAt(shot, 8, shot.height() / 2);
  };
  QCOMPARE(fill(primary), CommonUi::themeColor(CommonUi::ColorRole::Accent));
  QCOMPARE(fill(danger), CommonUi::themeColor(CommonUi::ColorRole::Error));
}

void ProxyStyleTest::textStyleIsAPropertyContract() {
  QLabel label(QStringLiteral("Section"));
  CommonUi::setTextStyle(&label, CommonUi::TextStyles::Section);
  QCOMPARE(label.property(CommonUi::StyleProperties::TextRole).toInt(),
           static_cast<int>(CommonUi::ColorRole::Accent));
  QVERIFY(label.property(CommonUi::StyleProperties::Bold).toBool());
  QCOMPARE(label.palette().color(QPalette::WindowText),
           CommonUi::themeColor(CommonUi::ColorRole::Accent));
  QVERIFY2(label.styleSheet().isEmpty(), "text styles must not create a stylesheet");
}

void ProxyStyleTest::pushButtonPaintsItsLabel() {
  // QPushButton paints the whole control through CE_PushButton; a style that
  // only draws the panel leaves every button blank.
  QPushButton button(QStringLiteral("Hello button"));
  const QImage shot = showAndGrab(&button, QSize(180, 32));
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  QVERIFY2(inkPixels(shot, ink) > 40, "the button label is not painted");
}

void ProxyStyleTest::pushButtonPaintsItsIcon() {
  QPixmap glyph(16, 16);
  glyph.fill(Qt::transparent);
  {
    QPainter painter(&glyph);
    painter.setPen(QPen(QColor(QStringLiteral("#ff00ff")), 3));
    painter.drawLine(2, 2, 13, 13);
  }
  QPushButton button;
  button.setIcon(QIcon(glyph));
  button.setIconSize(QSize(16, 16));
  const QImage shot = showAndGrab(&button, QSize(40, 32));
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  QVERIFY2(inkPixels(shot, ink) > 15, "the button icon is not painted");
}

void ProxyStyleTest::watchlistButtonLabelsFit_data() {
  QTest::addColumn<qreal>("scale");
  QTest::addColumn<bool>("brandingFont");
  QTest::newRow("100 percent") << qreal(1.0) << false;
  QTest::newRow("110 percent") << qreal(1.1) << false;
  QTest::newRow("125 percent") << qreal(1.25) << false;
  QTest::newRow("150 percent") << qreal(1.5) << false;
  QTest::newRow("watchlist font at 100 percent") << qreal(1.0) << true;
  QTest::newRow("watchlist font at 125 percent") << qreal(1.25) << true;
}

void ProxyStyleTest::watchlistButtonLabelsFit() {
  QFETCH(qreal, scale);
  QFETCH(bool, brandingFont);
  CommonUi::installProxyStyle(qApp);
  const auto restoreTheme = qScopeGuard([font = qApp->font(), uiScale = CommonUi::uiScaleFactor()] {
    CommonUi::setUiScaleFactor(uiScale);
    qApp->setFont(font);
  });
  CommonUi::setUiScaleFactor(scale);
  if (brandingFont) {
    CommonUi::applyBrandingFont(qApp);
  }

  QWidget host;
  auto *column = new QVBoxLayout(&host);
  auto *categories = new CommonUi::FilterPillBar(&host);
  column->addWidget(categories);
  QPixmap glyph(15, 15);
  glyph.fill(Qt::white);
  const QIcon icon(glyph);
  categories->addPill(0, QStringLiteral("All"));
  categories->addPill(1, QStringLiteral("Video"), icon);
  categories->addPill(2, QStringLiteral("Books && Manga"), icon);
  categories->addPill(3, QStringLiteral("Games"), icon);
  categories->setCheckedId(1);
  auto *rules = new CommonUi::SmallButton(QStringLiteral("Rules"), categories);
  auto *review = new CommonUi::SmallButton(QStringLiteral("Review 1 book import"), categories);
  auto *exportTitles = new CommonUi::SmallButton(QStringLiteral("Export titles"), categories);
  categories->addTrailingWidget(rules);
  categories->addTrailingWidget(review);
  categories->addTrailingWidget(exportTitles);

  auto *header = new QHBoxLayout;
  header->setSpacing(10);
  header->addWidget(new QCheckBox(QStringLiteral("Track side entries"), &host));
  header->addStretch(1);
  auto *ratings = new CommonUi::SmallButton(QStringLiteral("Show ratings"), &host);
  CommonUi::setStyleVariant(ratings, CommonUi::StyleVariant::Muted);
  header->addWidget(ratings);
  column->addLayout(header);

  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  QList<QPushButton *> buttons = categories->pills();
  buttons.append({rules, review, exportTitles, ratings});
  for (QPushButton *button : buttons) {
    CommonUi::setInstanceColors(button, QColor(), QColor(), ink);
  }
  host.ensurePolished();
  host.resize(host.sizeHint() + QSize(360, 0));
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  review->setText(QStringLiteral("Review 42 book imports"));
  QApplication::processEvents();
  QVERIFY(rules->x() - categories->pill(3)->geometry().right() > 100);
  QVERIFY(ratings->x() - header->itemAt(0)->geometry().right() > 100);

  // A complete label paints the same ink at its usual width and with extra
  // space. Both renders use the same font, icon, style and rasterizer.
  QStringList differences;
  for (QPushButton *button : buttons) {
    const int naturalWidth = button->width();
    const int naturalInk = inkPixels(button->grab().toImage(), ink);
    button->setMinimumWidth(naturalWidth + 80);
    QApplication::processEvents();
    QCOMPARE(button->width(), naturalWidth + 80);
    const int roomyInk = inkPixels(button->grab().toImage(), ink);
    button->setMinimumWidth(0);
    QApplication::processEvents();
    QVERIFY2(roomyInk > 0, qPrintable(button->text()));
    if (naturalInk != roomyInk) {
      differences.append(QStringLiteral("%1 painted %2 ink pixels, expected %3")
                             .arg(button->text()).arg(naturalInk).arg(roomyInk));
    }
  }
  QVERIFY2(differences.isEmpty(), qPrintable(differences.join(QLatin1String("\n"))));
}

void ProxyStyleTest::defaultButtonsUseButtonSurface() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *regular = new QPushButton(QString(), &host);
  regular->setFixedSize(100, 30);
  auto *compact = new CommonUi::SmallButton(&host);
  compact->setFixedSize(100, 30);
  auto *group = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, &host);
  auto *first = group->addButton(QString(), 0, false);
  auto *second = group->addButton(QString(), 1, false);
  auto *toggleGroup = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, &host);
  auto *checked = toggleGroup->addButton(QString(), 0, true);
  checked->setFixedSize(100, 30);
  toggleGroup->setCheckedId(0);
  first->setFixedSize(80, 30);
  second->setFixedSize(80, 30);
  layout->addWidget(regular);
  layout->addWidget(compact);
  layout->addWidget(group);
  layout->addWidget(toggleGroup);
  showAndGrab(&host, QSize(240, 120));

  const QColor expected = CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface);
  QCOMPARE(expected, QColor(QStringLiteral("#262F3E")));
  const auto fill = [](QWidget *widget) {
    const QImage shot = widget->grab().toImage();
    return pixelAt(shot, shot.width() / 4, shot.height() / 2);
  };
  QCOMPARE(fill(regular), expected);
  QCOMPARE(fill(compact), expected);
  QCOMPARE(fill(first), expected);
  QCOMPARE(fill(second), expected);
  QCOMPARE(fill(checked), CommonUi::themeColor(CommonUi::ColorRole::Selection));
}

void ProxyStyleTest::pressedButtonKeepsItsLabelReadable() {
  // Holding a button deepens its own background: the fill is derived from the
  // resting colour at paint time, so a tinted button keeps its hue and its
  // label keeps the ink that contrasts with that shade. A palette colour picked
  // per variant used to turn the tinted buttons near-black with unreadable text.
  const auto labelBand = [](const QImage &image) {
    const int pad = CommonUi::scalePx(16);
    const int half = CommonUi::scalePx(7);
    return QRect(pad, image.height() / 2 - half, image.width() - 2 * pad, 2 * half);
  };
  const auto heldFillOf = [](QPushButton &button) {
    const QImage held = button.grab().toImage();
    return pixelAt(held, CommonUi::scalePx(10), held.height() / 2);
  };
  const auto checkHeldShade = [&labelBand, &heldFillOf](QPushButton &button,
                                                       const QColor &restingFill,
                                                       QColor *heldOut = nullptr) {
    button.setDown(true);
    const QImage held = button.grab().toImage();
    const QColor heldFill = heldFillOf(button);
    QVERIFY2(heldFill != CommonUi::themeColor(CommonUi::ColorRole::PressedSurface),
             "the held fill must not jump to the palette's pressed surface");
    // Dark tinted fills are low-saturation, so integer rounding of the darker
    // shade can move the hue a few degrees; a palette jump moves it much more.
    const int restingHue = restingFill.hue();
    const int heldHue = heldFill.hue();
    const int hueDelta = std::min(std::abs(heldHue - restingHue), 360 - std::abs(heldHue - restingHue));
    QVERIFY2(hueDelta <= 10,
             qPrintable(QStringLiteral("held fill %1 lost the resting hue %2")
                            .arg(heldFill.name(), restingFill.name())));
    QVERIFY2(luminance(heldFill) < luminance(restingFill),
             "the held fill should be a darker shade of the resting fill");
    QVERIFY2(contrastRatio(inkAgainst(held, labelBand(held), heldFill), heldFill) >= 4.5,
             qPrintable(QStringLiteral("label ink lost contrast on %1").arg(heldFill.name())));
    if (heldOut) {
      *heldOut = heldFill;
    }
  };

  QPushButton primary(QStringLiteral("Remove Action"));
  CommonUi::setStyleVariant(&primary, CommonUi::StyleVariant::Primary);
  const QImage restingPrimary = showAndGrab(&primary, QSize(180, 32));
  const QColor accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
  QCOMPARE(pixelAt(restingPrimary, CommonUi::scalePx(10), restingPrimary.height() / 2), accent);
  QVERIFY(contrastRatio(inkAgainst(restingPrimary, labelBand(restingPrimary), accent), accent)
          >= 4.5);
  checkHeldShade(primary, accent);

  // The watchlist's "Mark as watched" uses the tinted green success variant.
  QPushButton watched(QStringLiteral("Mark as watched"));
  CommonUi::setStyleVariant(&watched, CommonUi::StyleVariant::DarkGreen);
  const QImage restingWatched = showAndGrab(&watched, QSize(180, 32));
  const QColor greenTint = CommonUi::themeColor(CommonUi::ColorRole::ButtonSuccessTint);
  QCOMPARE(pixelAt(restingWatched, CommonUi::scalePx(10), restingWatched.height() / 2),
           greenTint);
  QColor heldGreen;
  checkHeldShade(watched, greenTint, &heldGreen);

  // Hovering brightens the tint; pressing it must still land on the same
  // darker held shade rather than settling back onto the hover colour.
  watched.hide();
  QWidget hoverHost;
  auto *hoverLayout = new QVBoxLayout(&hoverHost);
  auto *hoveredGreen = new QPushButton(QStringLiteral("Mark as watched"), &hoverHost);
  CommonUi::setStyleVariant(hoveredGreen, CommonUi::StyleVariant::DarkGreen);
  hoverLayout->addWidget(hoveredGreen);
  showAndGrab(&hoverHost, QSize(180, 60));
  QEnterEvent hover(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
  QApplication::sendEvent(hoveredGreen, &hover);
  QTRY_VERIFY_WITH_TIMEOUT(heldFillOf(*hoveredGreen) != greenTint, 1500);
  QVERIFY(luminance(heldFillOf(*hoveredGreen)) > luminance(greenTint));
  hoveredGreen->setDown(true);
  QCOMPARE(heldFillOf(*hoveredGreen), heldGreen);

  // ...and its "Remove" button is the danger variant.
  QPushButton remove(QStringLiteral("Remove"));
  CommonUi::setStyleVariant(&remove, CommonUi::StyleVariant::Danger);
  // Keep it away from the synthetic pointer position used to test hover above:
  // under a slow sanitizer build it can otherwise be captured mid-hover.
  remove.move(320, 320);
  const QImage restingRemove = showAndGrab(&remove, QSize(180, 32));
  const QColor red = CommonUi::themeColor(CommonUi::ColorRole::Error);
  QCOMPARE(pixelAt(restingRemove, CommonUi::scalePx(10), restingRemove.height() / 2), red);
  checkHeldShade(remove, red);

  // A neutral button holds onto a darker grey, not the near-black pressed fill.
  QPushButton neutral(QStringLiteral("Backlog"));
  const QColor neutralFill = CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface);
  showAndGrab(&neutral, QSize(180, 32));
  neutral.setDown(true);
  const QImage heldNeutral = neutral.grab().toImage();
  const QColor heldNeutralFill =
      pixelAt(heldNeutral, CommonUi::scalePx(10), heldNeutral.height() / 2);
  QVERIFY(luminance(heldNeutralFill) < luminance(neutralFill));
  QVERIFY(contrastRatio(inkAgainst(heldNeutral, labelBand(heldNeutral), heldNeutralFill),
                        heldNeutralFill) >= 4.5);
}

void ProxyStyleTest::buttonVariantsKeepTheirFillWithoutOutlines() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *bordered = new QPushButton(QStringLiteral("Stream"), &host);
  auto *borderless = new QPushButton(QStringLiteral("Stream"), &host);
  CommonUi::setStyleVariant(bordered, CommonUi::StyleVariant::Muted);
  CommonUi::setStyleVariant(borderless, CommonUi::StyleVariant::Muted);
  borderless->setProperty(CommonUi::StyleProperties::Borderless, true);
  layout->addWidget(bordered);
  layout->addWidget(borderless);
  showAndGrab(&host, QSize(180, 90));

  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::Border);
  const QColor regularFill = CommonUi::themeColor(CommonUi::ColorRole::RaisedSurface);
  const QColor borderlessFill = CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface);
  const QImage borderedShot = bordered->grab().toImage();
  const QImage borderlessShot = borderless->grab().toImage();
  const int interiorX = CommonUi::scalePx(8);
  QCOMPARE(pixelAt(borderedShot, interiorX, borderedShot.height() / 2), regularFill);
  QCOMPARE(pixelAt(borderlessShot, interiorX, borderlessShot.height() / 2), borderlessFill);
  QCOMPARE(inkPixels(borderedShot, border, 0), 0);
  QCOMPARE(inkPixels(borderlessShot, border, 0), 0);
  const int x = borderlessShot.width() / 2;
  QCOMPARE(pixelAt(borderedShot, x, 0), regularFill);
  QCOMPARE(pixelAt(borderedShot, x, borderedShot.height() - 1), regularFill);
  QCOMPARE(pixelAt(borderlessShot, x, 0), borderlessFill);
  QCOMPARE(pixelAt(borderlessShot, x, 3), borderlessFill);
  QCOMPARE(pixelAt(borderlessShot, x, borderlessShot.height() - 1), borderlessFill);
}

void ProxyStyleTest::primaryButtonsHaveFlatFaces() {
  QPushButton button(QStringLiteral("Filter tags"));
  CommonUi::setStyleVariant(&button, CommonUi::StyleVariant::Primary);
  const QImage shot = showAndGrab(&button, QSize(160, 36));
  const QColor accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
  const int x = CommonUi::scalePx(10);
  QCOMPARE(pixelAt(shot, x, shot.height() / 2), accent);
  QCOMPARE(pixelAt(shot, x, 1), accent);
  QCOMPARE(pixelAt(shot, x, shot.height() - 2), accent);
  QCOMPARE(pixelAt(shot, CommonUi::scalePx(2), shot.height() / 2), accent);
}

void ProxyStyleTest::smallButtonUsesPrimaryInk() {
  CommonUi::SmallButton button(QStringLiteral("A-B"));
  CommonUi::setStyleVariant(&button, CommonUi::StyleVariant::Accent);
  const QImage shot = showAndGrab(&button, QSize(72, 32));
  QVERIFY2(inkPixels(shot, CommonUi::themeColor(CommonUi::ColorRole::PrimaryText)) > 8,
           "an accent small button should keep the standard light text ink");
  QCOMPARE(inkPixels(shot, CommonUi::themeColor(CommonUi::ColorRole::AccentText), 12), 0);
}

void ProxyStyleTest::iconOnlyButtonCentresItsGlyph() {
  // An icon-only button paints into its whole rect. The text padding used to
  // leave a strip narrower than the glyph, so the clip cut it in half: the tab
  // bar's add button and the path editor's Browse showed an empty box.
  QPixmap glyph(14, 14);
  glyph.fill(Qt::transparent);
  {
    QPainter painter(&glyph);
    painter.fillRect(glyph.rect(), Qt::magenta);
  }
  const QIcon icon(glyph);
  const auto inkBox = [](const QImage &image, const QColor &ink) {
    QRect box;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        const QColor pixel = pixelAt(image, x, y);
        if (std::abs(pixel.red() - ink.red()) <= 60 && std::abs(pixel.green() - ink.green()) <= 60
            && std::abs(pixel.blue() - ink.blue()) <= 60) {
          box = box.isNull() ? QRect(x, y, 1, 1) : box.united(QRect(x, y, 1, 1));
        }
      }
    }
    return box;
  };
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);

  QPushButton button;
  button.setIcon(icon);
  button.setIconSize(QSize(14, 14));
  button.setFixedSize(24, 24);
  const QImage buttonShot = showAndGrab(&button);
  const QRect buttonInk = inkBox(buttonShot, ink);
  QVERIFY2(buttonInk.isValid(), "the icon-only button painted no glyph");
  // Whole glyph, not the strip a padded content rect left visible.
  QVERIFY2(buttonInk.width() >= 13 && buttonInk.height() >= 13,
           qPrintable(QStringLiteral("glyph clipped to %1x%2")
                          .arg(buttonInk.width())
                          .arg(buttonInk.height())));
  QCOMPARE(buttonInk.left() + buttonInk.width() / 2, buttonShot.width() / 2);
  QCOMPARE(buttonInk.top() + buttonInk.height() / 2, buttonShot.height() / 2);

  // The same for a tool button, which is what a tab bar's add button is.
  QToolButton tool;
  tool.setIcon(icon);
  tool.setIconSize(QSize(14, 14));
  tool.setToolButtonStyle(Qt::ToolButtonIconOnly);
  tool.setFixedSize(22, 22);
  const QImage toolShot = showAndGrab(&tool);
  const QRect toolInk = inkBox(toolShot, ink);
  QVERIFY2(toolInk.isValid(), "the icon-only tool button painted no glyph");
  QVERIFY2(toolInk.width() >= 13 && toolInk.height() >= 13,
           qPrintable(QStringLiteral("glyph clipped to %1x%2")
                          .arg(toolInk.width())
                          .arg(toolInk.height())));
  QCOMPARE(toolInk.left() + toolInk.width() / 2, toolShot.width() / 2);
  QCOMPARE(toolInk.top() + toolInk.height() / 2, toolShot.height() / 2);
}

void ProxyStyleTest::toolButtonMeasuresOnlyVisibleContent() {
  // Icon-only buttons may keep action text for accessibility or a tooltip.
  // Their size hint must follow the visible icon rather than that hidden text.
  QPixmap glyph(16, 16);
  glyph.fill(Qt::transparent);
  QPainter painter(&glyph);
  painter.fillRect(glyph.rect(), Qt::magenta);
  painter.end();
  const QIcon icon(glyph);

  QToolButton plain;
  plain.setIcon(icon);
  plain.setIconSize(QSize(16, 16));
  plain.setToolButtonStyle(Qt::ToolButtonIconOnly);

  QToolButton withHiddenText;
  withHiddenText.setIcon(icon);
  withHiddenText.setIconSize(QSize(16, 16));
  withHiddenText.setToolButtonStyle(Qt::ToolButtonIconOnly);
  withHiddenText.setText(QStringLiteral("Show Hidden Files And Directories"));

  QCOMPARE(withHiddenText.sizeHint().width(), plain.sizeHint().width());
  QVERIFY2(withHiddenText.sizeHint().width() < CommonUi::scalePx(60),
           qPrintable(QStringLiteral("icon-only tool button measured %1px wide")
                          .arg(withHiddenText.sizeHint().width())));

  QToolButton textBeside;
  textBeside.setIcon(icon);
  textBeside.setIconSize(QSize(16, 16));
  textBeside.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  textBeside.setText(QStringLiteral("Back"));
  QVERIFY2(textBeside.sizeHint().width() > plain.sizeHint().width(),
           "a visible label was left out of the tool button width");
}

void ProxyStyleTest::toolbarActionLabelsFit_data() {
  QTest::addColumn<QString>("text");
  QTest::newRow("undo") << QStringLiteral("&Undo");
  QTest::newRow("redo") << QStringLiteral("&Redo");
  QTest::newRow("long undo command") << QStringLiteral("&Undo Create New Item");
}

void ProxyStyleTest::toolbarActionLabelsFit() {
  QFETCH(QString, text);
  QMainWindow window;
  auto *toolbar = window.addToolBar(QStringLiteral("Edit"));
  QAction *action = toolbar->addAction(text);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(action));
  QVERIFY(button);
  QVERIFY(button->isVisible());

  // Compare the visible label with the same button given ample width. Drawing
  // both in the same process makes this independent of font and rasterizer.
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  const int naturalInk = inkPixels(button->grab().toImage(), ink);
  button->setMinimumWidth(button->width() + 80);
  toolbar->layout()->activate();
  const int roomyInk = inkPixels(button->grab().toImage(), ink);
  QVERIFY(button->width() > 80);
  QVERIFY(roomyInk > 0);
  QCOMPARE(naturalInk, roomyInk);
}

void ProxyStyleTest::comboBoxPaintsItsCurrentText() {
  QComboBox combo;
  combo.addItems({QStringLiteral("First choice"), QStringLiteral("Second")});
  combo.setFocusPolicy(Qt::NoFocus);
  const QImage shot = showAndGrab(&combo, QSize(200, 30));
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  QVERIFY2(inkPixels(shot, ink) > 40, "the combo box label is not painted");
  QCOMPARE(pixelAt(shot, shot.width() - 40, shot.height() / 2),
           CommonUi::themeColor(CommonUi::ColorRole::ComboPopupSurface));

  QTest::mouseMove(&combo, QPoint(shot.width() - 40, shot.height() / 2));
  QTest::qWait(150);
  const QImage hoveredShot = combo.grab().toImage();
  QCOMPARE(pixelAt(hoveredShot, hoveredShot.width() - 40, hoveredShot.height() / 2),
           CommonUi::themeColor(CommonUi::ColorRole::ComboPopupSurface));
}

void ProxyStyleTest::comboPopupKeepsItsCornersTransparent() {
  QComboBox combo;
  combo.addItems({QStringLiteral("TV"), QStringLiteral("OVA"), QStringLiteral("Special")});
  combo.resize(140, 30);
  combo.show();
  combo.showPopup();
  QWidget *popup = combo.view()->window();
  QVERIFY(popup != &combo);
  QVERIFY(QTest::qWaitForWindowExposed(popup));

  verifyPopupTransparency(popup);
  const QColor dropdown =
      CommonUi::themeColor(CommonUi::ColorRole::ComboPopupBackground);
  QCOMPARE(popup->palette().color(QPalette::Window), dropdown);
  QCOMPARE(combo.view()->palette().color(QPalette::Base), dropdown);
  QCOMPARE(combo.view()->viewport()->palette().color(QPalette::Base), dropdown);
  const QImage popupShot = popup->grab().toImage();
  // The dropdown shares the hover popover's hairline, and that outline sits on
  // the popup background rather than on an inset shade.
  QCOMPARE(popupShot.pixelColor(popupShot.width() / 2, 0),
           CommonUi::themeColor(CommonUi::ColorRole::Border));
  const QModelIndex unselectedRow = combo.model()->index(1, 0);
  const QRect rowRect = combo.view()->visualRect(unselectedRow);
  const QPoint sampleInPopup = combo.view()->viewport()->mapTo(
      popup, QPoint(rowRect.right() - 8, rowRect.center().y()));
  QCOMPARE(popupShot.pixelColor(sampleInPopup), dropdown);

  // An idle row is the popup surface to its edges. Insetting the fill by one
  // pixel left the darker viewport showing as an outline around every row.
  for (const QPoint &edge : {QPoint(rowRect.left(), rowRect.center().y()),
                             QPoint(rowRect.right(), rowRect.center().y())}) {
    QCOMPARE(popupShot.pixelColor(combo.view()->viewport()->mapTo(popup, edge)),
             dropdown);
  }

  QImage hoveredRow(40, 24, QImage::Format_ARGB32_Premultiplied);
  hoveredRow.fill(Qt::transparent);
  QStyleOptionViewItem hoveredItem;
  hoveredItem.rect = hoveredRow.rect();
  hoveredItem.state = QStyle::State_Enabled | QStyle::State_MouseOver;
  {
    QPainter painter(&hoveredRow);
    combo.view()->style()->drawPrimitive(QStyle::PE_PanelItemViewItem, &hoveredItem, &painter,
                                         combo.view());
  }
  const QColor hoverPixel =
      hoveredRow.pixelColor(hoveredRow.width() / 2, hoveredRow.height() / 2);
  const QColor expectedHover = CommonUi::themeColor(CommonUi::ColorRole::RowHoverNeutral);
  QCOMPARE(hoverPixel.alpha(), expectedHover.alpha());
  QVERIFY(std::abs(hoverPixel.red() - expectedHover.red()) <= 1);
  QVERIFY(std::abs(hoverPixel.green() - expectedHover.green()) <= 1);
  QVERIFY(std::abs(hoverPixel.blue() - expectedHover.blue()) <= 1);

  QTest::keyClick(combo.view(), Qt::Key_End);
  verifyPopupTransparency(popup);
  QTest::keyClick(combo.view(), Qt::Key_Return);
  QCOMPARE(combo.currentIndex(), 2);
  QVERIFY(!popup->isVisible());
}

void ProxyStyleTest::spinBoxShowsItsNumber() {
  // The field inside a spin box is the whole control minus the arrows: insetting
  // its internal editor a second time left a two-pixel strip, so a narrow spin
  // box drew no number at all (the rule builder's "Priority Tier").
  QDoubleSpinBox spin;
  spin.setDecimals(1);
  spin.setRange(0, 10);
  spin.setValue(3.0);
  spin.setPrefix(QStringLiteral("Tier "));
  const QImage shot = showAndGrab(&spin);

  QStyleOptionSpinBox option;
  option.initFrom(&spin);
  option.rect = spin.rect();
  const QRect field =
      spin.style()->subControlRect(QStyle::CC_SpinBox, &option, QStyle::SC_SpinBoxEditField, &spin);
  QVERIFY2(field.width() >= spin.fontMetrics().horizontalAdvance(spin.text()),
           qPrintable(QStringLiteral("field %1px for %2px of text")
                          .arg(field.width())
                          .arg(spin.fontMetrics().horizontalAdvance(spin.text()))));

  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  QVERIFY2(inkPixels(shot, ink, 70) > 30, "the spin box painted no number");
}

void ProxyStyleTest::checkBoxPaintsASquareIndicatorAndItsLabel() {
  // QCheckBox paints the whole control through CE_CheckBox. Drawing the
  // indicator over the full rect turned every box into one huge square with no
  // text beside it.
  QCheckBox box(QStringLiteral("Watchlist"));
  const QImage shot = showAndGrab(&box, QSize(180, 24));
  const int indicatorSize = CommonUi::scalePx(16);
  const int labelSpacing = CommonUi::scalePx(6);
  QCOMPARE(box.style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, &box), indicatorSize);
  QCOMPARE(box.style()->pixelMetric(QStyle::PM_IndicatorHeight, nullptr, &box), indicatorSize);
  QCOMPARE(box.style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing, nullptr, &box), labelSpacing);

  const QColor window = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  // The indicator, not the widget: the widget continues past the box.
  QCOMPARE(pixelAt(shot, indicatorSize / 2, shot.height() / 2), surface);
  QCOMPARE(pixelAt(shot, indicatorSize + labelSpacing / 2, shot.height() / 2), window);
  // A check box is not a padded control: its height tracks the indicator and
  // stays well under a button's.
  QVERIFY(box.sizeHint().height() >= indicatorSize);
  QVERIFY(box.sizeHint().height() < CommonUi::smallControlHeight());

  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  QVERIFY2(inkPixels(shot, ink) > 40, "the check box label is not painted");

  // Checking fills the indicator with the selection colour and inks the mark
  // with the label colour; both are drawn at the indicator's box, not the
  // widget's.
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  box.setChecked(true);
  QTRY_COMPARE_WITH_TIMEOUT(
      pixelAt(box.grab().toImage(), CommonUi::scalePx(8), box.height() / 2), selection, 1500);
}

void ProxyStyleTest::menuUsesCompactTypeAndAHairline() {
  QMenu menu;
  menu.addAction(QStringLiteral("Copy"));
  QAction *separator = menu.addSeparator();
  menu.addAction(QStringLiteral("Paste"));
  menu.show();
  QApplication::processEvents();

  QCOMPARE(menu.font().family(), qApp->font().family());
  QCOMPARE(menu.font().pixelSize(), CommonUi::themeFontPixelSize() - CommonUi::scalePx(2));

  const QRect rule = menu.actionGeometry(separator);
  QVERIFY2(rule.height() <= CommonUi::scalePx(9), "the separator row is too tall");

  const QImage shot = menu.grab().toImage();
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::Border);
  int rows = 0;
  for (int y = rule.top(); y <= rule.bottom(); ++y) {
    if (pixelAt(shot, rule.center().x(), y) == border) {
      ++rows;
    }
  }
  QCOMPARE(rows, 1);
  menu.hide();
}

void ProxyStyleTest::menuKeepsColoredIcons() {
  QPixmap avatar(16, 16);
  {
    QPainter painter(&avatar);
    painter.fillRect(QRect(0, 0, 8, 16), QColor(QStringLiteral("#e52d3a")));
    painter.fillRect(QRect(8, 0, 8, 16), QColor(QStringLiteral("#2877d4")));
  }
  QMenu menu;
  QAction *artist = menu.addAction(QIcon(avatar), QStringLiteral("Artist"));
  menu.show();
  QApplication::processEvents();

  const QImage shot = menu.grab().toImage();
  const QRect row = menu.actionGeometry(artist);
  int coloredPixels = 0;
  for (int y = row.top(); y <= row.bottom(); ++y) {
    for (int x = row.left(); x <= row.right(); ++x) {
      const QColor pixel = pixelAt(shot, x, y);
      if ((pixel.red() > 180 && pixel.green() < 80 && pixel.blue() < 90) ||
          (pixel.blue() > 150 && pixel.red() < 80 && pixel.green() < 150)) {
        ++coloredPixels;
      }
    }
  }
  QVERIFY2(coloredPixels > 20, "a colored avatar icon should retain its image in a menu");
  menu.hide();
}

void ProxyStyleTest::contextMenuKeepsEvenInsets() {
  const QColor leftColor(Qt::magenta);
  const QColor rightColor(Qt::cyan);
  QPixmap glyph(CommonUi::scalePx(14), CommonUi::scalePx(14));
  glyph.fill(leftColor);
  {
    QPainter painter(&glyph);
    painter.fillRect(glyph.width() / 2, 0, glyph.width() / 2, glyph.height(), rightColor);
  }
  const QIcon icon(glyph);
  const QString label = QStringLiteral("Copy");
  const QKeySequence shortcut(QStringLiteral("Ctrl+C"));
  QMenu regular;
  QAction *regularAction = regular.addAction(icon, label, shortcut);
  regular.ensurePolished();

  CommonUi::ContextMenu::ContextMenuBuilder builder;
  QAction *action = builder.addAction(icon, label, {}, shortcut);
  QMenu *menu = builder.menu();
  menu->popup(QPoint(100, 100));
  QVERIFY(QTest::qWaitForWindowExposed(menu));
  menu->setActiveAction(action);
  verifyPopupTransparency(menu);

  const QRect row = menu->actionGeometry(action);
  const int inset = row.left();
  QVERIFY(inset > 0);
  QCOMPARE(row.top(), inset);
  QCOMPARE(menu->rect().right() - row.right(), inset);
  QCOMPARE(menu->rect().bottom() - row.bottom(), inset);
  QCOMPARE(menu->fontMetrics().height(), regular.fontMetrics().height());
  QCOMPARE(row.size(), regular.actionGeometry(regularAction).size());

  const QImage shot = menu->grab().toImage();
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  QCOMPARE(pixelAt(shot, row.left(), row.center().y()), selection);
  QCOMPARE(pixelAt(shot, row.right(), row.center().y()), selection);
  QCOMPARE(pixelAt(shot, row.center().x(), row.top()), selection);
  QCOMPARE(pixelAt(shot, row.center().x(), row.bottom()), selection);
  QRect paintedIcon;
  for (int y = row.top(); y <= row.bottom(); ++y) {
    for (int x = row.left(); x <= row.right(); ++x) {
      const QColor pixel = pixelAt(shot, x, y);
      if (pixel == leftColor || pixel == rightColor) {
        paintedIcon |= QRect(x, y, 1, 1);
      }
    }
  }
  QVERIFY(paintedIcon.isValid());
  QCOMPARE(paintedIcon.left() - row.left(), CommonUi::scalePx(3));
  QVERIFY(std::abs((paintedIcon.top() - row.top()) - (row.bottom() - paintedIcon.bottom())) <= 1);
  menu->hide();
}

void ProxyStyleTest::menuHighlightsTheActiveItem() {
  QMenu menu;
  QAction *copy = menu.addAction(QStringLiteral("Copy"));
  menu.addAction(QStringLiteral("Paste"));
  menu.show();
  QApplication::processEvents();
  menu.setActiveAction(copy);
  QApplication::processEvents();

  const QImage shot = menu.grab().toImage();
  const QRect item = menu.actionGeometry(copy);
  // In the right padding, between the end of the text and the selection edge.
  QCOMPARE(pixelAt(shot, item.right() - CommonUi::scalePx(5), item.center().y()),
           CommonUi::themeColor(CommonUi::ColorRole::Selection));
  menu.hide();
}

void ProxyStyleTest::menuTracksThePointer() {
  CommonUi::ContextMenu::ContextMenuBuilder builder;
  QAction *copy = builder.addAction(QStringLiteral("Copy"), {});
  QAction *paste = builder.addAction(QStringLiteral("Paste"), {});
  QMenu *menu = builder.menu();
  menu->popup(QPoint(100, 100));
  QVERIFY(QTest::qWaitForWindowExposed(menu));
  QFont font = menu->font();
  font.setPixelSize(font.pixelSize() + 1);
  menu->setFont(font);
  QVERIFY2(menu->hasMouseTracking(), "the menu stopped tracking the pointer after a font change");

  for (QAction *action : {copy, paste}) {
    const QRect row = menu->actionGeometry(action);
    QTest::mouseMove(menu, row.center());
    QTRY_COMPARE_WITH_TIMEOUT(menu->activeAction(), action, 1000);
    QCOMPARE(pixelAt(menu->grab().toImage(), row.right() - 1, row.center().y()),
             CommonUi::themeColor(CommonUi::ColorRole::Selection));
  }
}

void ProxyStyleTest::calendarPopupShowsTwoDigitDays() {
  QDateEdit date(QDate(2025, 11, 19));
  date.setLocale(QLocale::c());
  date.setCalendarPopup(true);
  date.show();
  QVERIFY(QTest::qWaitForWindowExposed(&date));

  QStyleOptionComboBox field;
  field.initFrom(&date);
  const QRect arrow = date.style()->subControlRect(QStyle::CC_ComboBox, &field,
                                                  QStyle::SC_ComboBoxArrow, &date);
  QTest::mouseClick(&date, Qt::LeftButton, Qt::NoModifier, arrow.center());
  QCalendarWidget *calendar = date.calendarWidget();
  QVERIFY(calendar);
  QWidget *popup = calendar->window();
  QVERIFY(QTest::qWaitForWindowExposed(popup));
  verifyPopupTransparency(popup);

  auto *grid = calendar->findChild<QTableView *>();
  QVERIFY(grid);
  const QString day = QStringLiteral("20");
  const QModelIndex selected = grid->currentIndex();
  QCOMPARE(selected.data(Qt::DisplayRole).toInt(), 19);
  const QModelIndex index = selected.siblingAtColumn(selected.column() + 1);
  QCOMPARE(index.data(Qt::DisplayRole).toString(), day);
  const QRect cell = grid->visualRect(index);
  const QFont font = index.data(Qt::FontRole).value<QFont>();
  QVERIFY(cell.width() > QFontMetrics(font).horizontalAdvance(day));

  QVERIFY(cell.height() >= QFontMetrics(font).height());
  QTest::mouseClick(grid->viewport(), Qt::LeftButton, Qt::NoModifier, cell.center());
  QCOMPARE(date.date(), QDate(2025, 11, 20));
  QVERIFY(!popup->isVisible());
}

void ProxyStyleTest::menuFitsCustomFontsAndShortcuts_data() {
  QTest::addColumn<Qt::LayoutDirection>("direction");
  QTest::addColumn<int>("fontSize");
  QTest::newRow("standard") << Qt::LeftToRight << 13;
  QTest::newRow("large") << Qt::LeftToRight << 20;
  QTest::newRow("right-to-left") << Qt::RightToLeft << 20;
}

void ProxyStyleTest::menuFitsCustomFontsAndShortcuts() {
  QFETCH(Qt::LayoutDirection, direction);
  QFETCH(int, fontSize);
  QMainWindow host;
  host.setLayoutDirection(direction);
  auto *menu = host.menuBar()->addMenu(QStringLiteral("&File"));
  QFont font = menu->font();
  font.setPixelSize(fontSize);
  menu->setFont(font);
  const QFontMetrics metrics(font);
  const QString label = QStringLiteral("&Reveal Homepage in the File Manager");
  auto *reveal = menu->addAction(label);
  font.setBold(true);
  reveal->setFont(font);
  QPixmap glyph(16, 16);
  glyph.fill(Qt::magenta);
  reveal->setIcon(QIcon(glyph));
  auto *option = menu->addAction(QStringLiteral("Show hidden files"));
  option->setCheckable(true);
  option->setChecked(true);
  const QString shortcut = QStringLiteral("Ctrl+Shift+Backspace");
  auto *quit = menu->addAction(QStringLiteral("&Close"), QKeySequence(shortcut));
  auto *submenu = menu->addMenu(QStringLiteral("More actions"));
  submenu->addAction(QStringLiteral("Properties"));

  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  QTest::mouseClick(host.menuBar(), Qt::LeftButton, Qt::NoModifier,
                    host.menuBar()->actionGeometry(menu->menuAction()).center());
  QVERIFY(QTest::qWaitForWindowExposed(menu));

  const QRect row = menu->actionGeometry(reveal);
  QVERIFY(menu->rect().contains(row));
  QVERIFY(row.width() >= QFontMetrics(font).size(Qt::TextShowMnemonic, label).width()
                             + metrics.horizontalAdvance(shortcut) + glyph.width());
  QVERIFY(row.height() > QFontMetrics(font).height());
  QVERIFY(menu->actionGeometry(submenu->menuAction()).top() > menu->actionGeometry(quit).top());

  // Compare the ink at its natural width and in an explicitly wider menu. If
  // the size hint omits a column, CE_MenuItem elides the label in the first image.
  menu->setActiveAction(nullptr);
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  const auto labelInk = [&] {
    return inkPixels(menu->grab().toImage().copy(menu->actionGeometry(reveal)), ink);
  };
  const int naturalInk = labelInk();
  menu->hide();
  menu->setMinimumWidth(menu->width() + 60);
  menu->popup(host.mapToGlobal(QPoint(0, host.menuBar()->height())));
  QVERIFY(QTest::qWaitForWindowExposed(menu));
  QCOMPARE(labelInk(), naturalInk);
  QVERIFY(naturalInk > 0);

  QSignalSpy triggered(reveal, &QAction::triggered);
  QCOMPARE(menu->actionAt(menu->actionGeometry(reveal).center()), reveal);
  menu->setActiveAction(reveal);
  QTest::keyClick(menu, Qt::Key_Return);
  QCOMPARE(triggered.count(), 1);
  QVERIFY(!menu->isVisible());
}

void ProxyStyleTest::sliderFollowsThePointer_data() {
  QTest::addColumn<Qt::Orientation>("orientation");
  QTest::addColumn<Qt::LayoutDirection>("direction");
  QTest::addColumn<bool>("inverted");
  QTest::addColumn<bool>("increases");
  QTest::newRow("vertical") << Qt::Vertical << Qt::LeftToRight << false << true;
  QTest::newRow("vertical-inverted") << Qt::Vertical << Qt::LeftToRight << true << false;
  QTest::newRow("horizontal") << Qt::Horizontal << Qt::LeftToRight << false << true;
  QTest::newRow("horizontal-rtl") << Qt::Horizontal << Qt::RightToLeft << false << false;
}

void ProxyStyleTest::sliderFollowsThePointer() {
  QFETCH(Qt::Orientation, orientation);
  QFETCH(Qt::LayoutDirection, direction);
  QFETCH(bool, inverted);
  QFETCH(bool, increases);

  struct Slider : QSlider {
    using QSlider::QSlider;
    using QSlider::initStyleOption;
  };
  Slider slider(orientation);
  slider.setLayoutDirection(direction);
  slider.setInvertedAppearance(inverted);
  slider.setRange(-10, 90);
  slider.setValue(40);
  const bool horizontal = orientation == Qt::Horizontal;
  const QImage before = showAndGrab(&slider, horizontal ? QSize(152, 32) : QSize(32, 152));
  QVERIFY(!before.isNull());
  const auto handle = [&slider] {
    QStyleOptionSlider option;
    slider.initStyleOption(&option);
    return slider.style()->subControlRect(QStyle::CC_Slider, &option,
                                          QStyle::SC_SliderHandle, &slider).center();
  };
  const QPoint start = handle();
  const QPoint delta = horizontal ? QPoint(32, 0) : QPoint(0, -32);
  const QPoint filled = increases ? start - delta : start + delta;
  const QPoint empty = increases ? start + delta : start - delta;
  const QColor accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
  QCOMPARE(before.pixelColor(filled), accent);
  QCOMPARE(before.pixelColor(empty), CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle));

  const QPoint target = start + delta;
  QTest::mousePress(&slider, Qt::LeftButton, Qt::NoModifier, start);
  QVERIFY(slider.isSliderDown());
  QTest::mouseMove(&slider, target);
  QTest::mouseRelease(&slider, Qt::LeftButton, Qt::NoModifier, target);

  QVERIFY(slider.value() != 40);
  QCOMPARE(slider.value() > 40, increases);
  QVERIFY((handle() - target).manhattanLength() <= 1);
  QCOMPARE(slider.grab().toImage().pixelColor(handle()), accent);
}

void ProxyStyleTest::menuBarTracksThePointerAcrossTitles() {
  CommonUi::installProxyStyle(qApp);
  QMainWindow host;
  QMenu *file = host.menuBar()->addMenu(QStringLiteral("&File"));
  file->addAction(QStringLiteral("&New"));
  QMenu *edit = host.menuBar()->addMenu(QStringLiteral("&Edit"));
  edit->addAction(QStringLiteral("&Undo"));
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  // QMenuBar reads this hint once in its constructor to switch mouse tracking
  // on; a style that answers no leaves the bar blind to the pointer while a
  // menu is open, so switching titles needs another click.
  QVERIFY(host.menuBar()->hasMouseTracking());

  QTest::mouseClick(host.menuBar(), Qt::LeftButton, Qt::NoModifier,
                    host.menuBar()->actionGeometry(file->menuAction()).center());
  QVERIFY(QTest::qWaitForWindowExposed(file));

  // Hovering the next title with File still open has to pop Edit and retire
  // File, the way a desktop menu bar behaves.
  const QPoint target = host.menuBar()->actionGeometry(edit->menuAction()).center();
  QMouseEvent move(QEvent::MouseMove, target, host.menuBar()->mapToGlobal(target),
                   Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(host.menuBar(), &move);
  QTRY_VERIFY_WITH_TIMEOUT(edit->isVisible(), 2000);
  QVERIFY(!file->isVisible());
  edit->close();
  file->close();
}

void ProxyStyleTest::menuShortcutsAreItalic() {
  CommonUi::installProxyStyle(qApp);
  QMenu menu;
  // A lone vertical stroke in both cells: upright it is a straight bar, italic
  // it leans right, so the ink's centre of mass tells the two apart.
  QAction *action = menu.addAction(QStringLiteral("l\tl"));
  menu.show();
  QVERIFY(QTest::qWaitForWindowExposed(&menu));
  const QImage shot = menu.grab().toImage();
  const QRect row = menu.actionGeometry(action);
  QVERIFY(row.isValid());

  const auto isInk = [&shot](int x, int y) {
    return qGray(pixelAt(shot, x, y).rgb()) > 120;
  };
  int inkTop = row.bottom();
  int inkBottom = row.top();
  for (int y = row.top(); y <= row.bottom(); ++y) {
    for (int x = row.left(); x <= row.right(); ++x) {
      if (isInk(x, y)) {
        inkTop = std::min(inkTop, y);
        inkBottom = std::max(inkBottom, y);
      }
    }
  }
  QVERIFY2(inkBottom - inkTop >= 4, "the menu row paints its text");

  const int band = std::max(1, (inkBottom - inkTop + 1) / 3);
  const int midX = row.center().x();
  const auto lean = [&](bool shortcutColumn) {
    const int left = shortcutColumn ? midX + 1 : row.left() + 1;
    const int right = shortcutColumn ? row.right() - 1 : midX - 1;
    const auto centroid = [&](int fromY, int toY) {
      double sum = 0.0;
      int count = 0;
      for (int y = fromY; y <= toY; ++y) {
        for (int x = left; x <= right; ++x) {
          if (isInk(x, y)) {
            sum += x;
            ++count;
          }
        }
      }
      return count > 0 ? sum / count : 0.0;
    };
    return centroid(inkTop, inkTop + band - 1) - centroid(inkBottom - band + 1, inkBottom);
  };

  QVERIFY2(lean(/*shortcutColumn=*/true) > 0.5,
           "the shortcut should lean right, i.e. be set in italics");
  QVERIFY2(std::abs(lean(/*shortcutColumn=*/false)) < 0.6,
           "the label itself stays upright");
  menu.hide();
}

void ProxyStyleTest::sliderAnswersAClickAnywhereOnTheTrack_data() {
  QTest::addColumn<Qt::Orientation>("orientation");
  QTest::newRow("horizontal") << Qt::Horizontal;
  QTest::newRow("vertical") << Qt::Vertical;
}

void ProxyStyleTest::sliderAnswersAClickAnywhereOnTheTrack() {
  QFETCH(Qt::Orientation, orientation);
  const bool horizontal = orientation == Qt::Horizontal;
  struct Slider : QSlider {
    using QSlider::QSlider;
    using QSlider::initStyleOption;
  };
  Slider slider(orientation);
  slider.setRange(0, 100);
  slider.setValue(0);
  showAndGrab(&slider, horizontal ? QSize(200, 32) : QSize(32, 200));
  const auto handleCenter = [&slider] {
    QStyleOptionSlider option;
    slider.initStyleOption(&option);
    return slider.style()
        ->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, &slider)
        .center();
  };

  // Off the painted 4 px groove and away from the handle: a press on the
  // widget's own background still has to move the handle under the pointer.
  // The style used to answer a left click by paging 10% (and only when it hit
  // the groove), so the slider read as dead unless the handle was grabbed.
  // Horizontal runs left to right; a vertical slider keeps its minimum at the
  // bottom, so the same 75% value sits a quarter of the way down.
  const QPoint press = horizontal
      ? QPoint(slider.width() * 3 / 4, slider.height() / 4)
      : QPoint(slider.width() / 4, slider.height() / 4);
  QTest::mousePress(&slider, Qt::LeftButton, Qt::NoModifier, press);
  QVERIFY(slider.isSliderDown());
  const int pressValue = slider.value();
  QVERIFY2(pressValue > 60 && pressValue < 90,
           qPrintable(QStringLiteral("value after the click: %1").arg(pressValue)));
  const QPoint grabbed = handleCenter();
  const int drift = horizontal ? std::abs(grabbed.x() - press.x())
                               : std::abs(grabbed.y() - press.y());
  QVERIFY2(drift <= 1, qPrintable(QStringLiteral("handle off the pointer by %1 px").arg(drift)));

  // Still holding the button: the handle keeps following the pointer instead
  // of stopping after the initial jump.
  const QPoint dragTarget = horizontal
      ? QPoint(slider.width() / 4, press.y())
      : QPoint(press.x(), slider.height() * 3 / 4);
  QTest::mouseMove(&slider, dragTarget);
  QVERIFY2(slider.value() < pressValue - 30,
           qPrintable(QStringLiteral("value after the drag: %1").arg(slider.value())));
  QTest::mouseRelease(&slider, Qt::LeftButton, Qt::NoModifier, dragTarget);
  QVERIFY(!slider.isSliderDown());
}

void ProxyStyleTest::scrollBarDrawsARailAndHandle() {
  QListWidget list;
  for (int i = 0; i < 300; ++i) {
    list.addItem(QStringLiteral("row %1").arg(i));
  }
  showAndGrab(&list, QSize(240, 120));

  QScrollBar *bar = list.verticalScrollBar();
  QVERIFY(bar->isVisible());
  // `QScrollBar:vertical { width: 8px; }`.
  QCOMPARE(bar->width(), CommonUi::scalePx(8));
  const QImage shot = bar->grab().toImage();
  const QColor track = CommonUi::themeColor(CommonUi::ColorRole::ScrollbarTrack);
  QCOMPARE(track, QColor(QStringLiteral("#11141A")));
  // The handle at value 0 is `@border`, inset by 1px.
  QCOMPARE(pixelAt(shot, shot.width() / 2, 2),
           CommonUi::themeColor(CommonUi::ColorRole::Border));
  QCOMPARE(pixelAt(shot, shot.width() / 2, shot.height() - 4), track);
  // The handle is inset by the stylesheet's 1px margin: a 6px handle in an 8px
  // rail, not an edge-to-edge pill.
  QCOMPARE(pixelAt(shot, 0, 6), track);
  QCOMPARE(pixelAt(shot, 4, 6), CommonUi::themeColor(CommonUi::ColorRole::Border));
  QCOMPARE(pixelAt(shot, 7, 6), track);
}

// Outside a panel the rail has no radius of its own; the panel case is covered
// by listPanelRoundsItsCorners, where the rail follows the panel's arc.
void ProxyStyleTest::scrollBarRailIsSquareAndOnlyTheHandleIsRounded() {
  QWidget host;
  host.resize(120, 240);
  QScrollBar bar(Qt::Vertical, &host);
  bar.setRange(0, 100);
  bar.setPageStep(10);
  bar.setValue(30);
  bar.resize(bar.sizeHint().width(), 200);
  bar.show();
  QCoreApplication::processEvents();

  const QImage shot = bar.grab().toImage();
  const QColor track = CommonUi::themeColor(CommonUi::ColorRole::ScrollbarTrack);
  for (const QPoint &corner : {QPoint(0, 0), QPoint(shot.width() - 1, 0),
                               QPoint(0, shot.height() - 1),
                               QPoint(shot.width() - 1, shot.height() - 1)}) {
    QCOMPARE(pixelAt(shot, corner.x(), corner.y()), track);
  }

  QStyleOptionSlider option;
  option.initFrom(&bar);
  option.orientation = Qt::Vertical;
  option.minimum = bar.minimum();
  option.maximum = bar.maximum();
  option.sliderPosition = bar.sliderPosition();
  option.sliderValue = bar.value();
  option.pageStep = bar.pageStep();
  const QRect handle = bar.style()->subControlRect(QStyle::CC_ScrollBar, &option,
                                                   QStyle::SC_ScrollBarSlider, &bar);
  QVERIFY(!handle.isEmpty());
  QCOMPARE(pixelAt(shot, handle.center().x(), handle.center().y()),
           CommonUi::themeColor(CommonUi::ColorRole::Border));
  QCOMPARE(pixelAt(shot, handle.left(), handle.top()), track);
}

// A scroll bar is its own column: the header ends where the bar begins instead
// of running under it.
void ProxyStyleTest::tableHeaderIsNotCoveredByTheScrollBar() {
  QTableWidget table(60, 2);
  table.setColumnWidth(0, 120);
  table.setColumnWidth(1, 120);
  CommonUi::applyTableStyle(&table);
  showAndGrab(&table, QSize(240, 160));

  QScrollBar *bar = table.verticalScrollBar();
  QVERIFY(bar->isVisible());
  QCOMPARE(table.style()->pixelMetric(QStyle::PM_ScrollView_ScrollBarOverlap, nullptr, bar), 0);
  const QRect barRect(bar->mapTo(&table, QPoint()), bar->size());
  const QRect headerRect(table.horizontalHeader()->mapTo(&table, QPoint()),
                         table.horizontalHeader()->size());
  QVERIFY(barRect.left() > headerRect.right());
}

void ProxyStyleTest::listPanelRoundsItsCorners() {
  QListWidget list;
  list.addItems({QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")});
  const QImage shot = showAndGrab(&list, QSize(240, 120));
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::Border);
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  const QColor window = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
  // The frame uses a soft inset shade instead of a contrasting border.
  QVERIFY(pixelAt(shot, shot.width() / 2, 0) != QColor(Qt::black));
  QVERIFY(pixelAt(shot, shot.width() / 2, 0) != border);
  QVERIFY(pixelAt(shot, 0, shot.height() / 2) != border);
  QVERIFY(pixelAt(shot, shot.width() / 2, shot.height() - 1) != border);
  QVERIFY(pixelAt(shot, shot.width() / 2, 2) != surface);
  QCOMPARE(pixelAt(shot, shot.width() / 2, 8), surface);
  // The corner is cut away by the radius instead of filling to the square.
  QCOMPARE(pixelAt(shot, 0, 0), window);
  QCOMPARE(pixelAt(shot, shot.width() - 1, shot.height() - 1), window);
}

void ProxyStyleTest::selectedFirstRowStaysInsidePanelEdges() {
  class FullRowDelegate : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &) const override {
      painter->fillRect(option.rect, CommonUi::themeColor(CommonUi::ColorRole::Selection));
    }
  };
  QListWidget list;
  list.setItemDelegate(new FullRowDelegate(&list));
  list.addItem(QStringLiteral("First playlist"));
  list.setCurrentRow(0);
  const QImage shot = showAndGrab(&list, QSize(200, 100));
  const QColor selected = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  const QColor background = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
  QCOMPARE(pixelAt(shot, shot.width() / 2, 8), selected);
  QVERIFY(qGray(shot.pixel(shot.width() / 2, 0)) < qGray(selected.rgb()));
  QVERIFY(nearColor(pixelAt(shot, 0, 0), background, 5));
  CommonUi::setStyleVariant(&list, CommonUi::StyleVariant::Flat);
  QApplication::processEvents();
  const QImage flat = list.grab().toImage();
  QCOMPARE(pixelAt(flat, flat.width() / 2, 0), selected);

  QWidget host;
  const QColor hostFill(52, 65, 83);
  CommonUi::setInstanceColors(&host, hostFill);
  auto *layout = new QVBoxLayout(&host);
  auto *nested = new QListWidget(&host);
  nested->setItemDelegate(new FullRowDelegate(nested));
  nested->addItem(QStringLiteral("First playlist"));
  layout->addWidget(nested);
  showAndGrab(&host, QSize(220, 120));
  const QImage nestedShot = nested->grab().toImage();
  QVERIFY(nearColor(pixelAt(nestedShot, 0, 0), hostFill, 5));
}

void ProxyStyleTest::tableHeaderStaysInsideRoundedPanel() {
  QTableWidget table(1, 2);
  table.verticalHeader()->hide();
  table.horizontalHeader()->setStretchLastSection(true);
  table.setColumnWidth(0, 100);
  table.setColumnWidth(1, 100);
  CommonUi::applyTableStyle(&table);
  const QImage shot = showAndGrab(&table, QSize(200, 100));
  const QColor header = CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface);
  QCOMPARE(pixelAt(shot, 0, 0), pixelAt(shot, 70, 0));
  QCOMPARE(pixelAt(shot, shot.width() - 1, 0), pixelAt(shot, 70, 0));
  QVERIFY(qGray(shot.pixel(70, 0)) > qGray(header.rgb()));
  QCOMPARE(pixelAt(shot, 70, 8), header);
  const QImage headerShot = table.horizontalHeader()->grab().toImage();
  QCOMPARE(pixelAt(headerShot, 0, headerShot.height() - 1), header);
  QCOMPARE(pixelAt(headerShot, headerShot.width() - 1, headerShot.height() - 1), header);
}

void ProxyStyleTest::genericFrameHasNoNativeOutline() {
  QFrame frame;
  frame.setFrameShape(QFrame::StyledPanel);
  frame.setFrameShadow(QFrame::Sunken);
  const QImage shot = showAndGrab(&frame, QSize(120, 80));
  const QColor window = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);

  QCOMPARE(pixelAt(shot, shot.width() / 2, 0), window);
  QCOMPARE(pixelAt(shot, 0, shot.height() / 2), window);
}

void ProxyStyleTest::panelWidgetPaintsARoundedSurface() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *panel = new QWidget(&host);
  CommonUi::setStyleVariant(panel, CommonUi::StyleVariant::Panel);
  layout->addWidget(panel);
  showAndGrab(&host, QSize(240, 120));

  const QImage shot = panel->grab().toImage();
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::Border);
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  // The Panel variant paints an inset shade over the @surface fill.
  QVERIFY(pixelAt(shot, shot.width() / 2, 0) != border);
  QCOMPARE(pixelAt(shot, shot.width() / 2, shot.height() / 2), surface);
  QVERIFY2(pixelAt(shot, 0, 0) != surface, "the panel corner is square");
}

void ProxyStyleTest::tableFrameHasNoNativeOutline() {
  QTableWidget table(1, 1);
  table.setItem(0, 0, new QTableWidgetItem(QStringLiteral("A track")));
  CommonUi::applyTableStyle(&table);
  const QImage shot = showAndGrab(&table, QSize(220, 100));
  const QColor header = CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface);

  QVERIFY(qGray(shot.pixel(shot.width() / 2, 0)) > qGray(header.rgb()));
}

void ProxyStyleTest::tableScrollBarsHavePaintedBackgrounds() {
  QImage corner(8, 8, QImage::Format_RGB32);
  corner.fill(Qt::black);
  QPainter cornerPainter(&corner);
  QStyleOption cornerOption;
  cornerOption.rect = corner.rect();
  qApp->style()->drawPrimitive(QStyle::PE_PanelScrollAreaCorner, &cornerOption, &cornerPainter);
  cornerPainter.end();
  const QColor background = CommonUi::themeColor(CommonUi::ColorRole::ScrollbarTrack);
  QCOMPARE(pixelAt(corner, 4, 4), background);

  QTableWidget table(40, 8);
  for (int column = 0; column < table.columnCount(); ++column) {
    table.setColumnWidth(column, 120);
  }
  CommonUi::applyTableStyle(&table);
  const QImage shot = showAndGrab(&table, QSize(240, 140));
  QVERIFY(table.horizontalScrollBar()->isVisible());
  QVERIFY(table.verticalScrollBar()->isVisible());
  const QRect vertical(table.verticalScrollBar()->mapTo(&table, QPoint()),
                       table.verticalScrollBar()->size());
  const QRect horizontal(table.horizontalScrollBar()->mapTo(&table, QPoint()),
                         table.horizontalScrollBar()->size());
  QCOMPARE(pixelAt(shot, vertical.center().x(), vertical.bottom() - 3), background);
  QCOMPARE(pixelAt(shot, horizontal.right() - 3, horizontal.center().y()), background);
  QVERIFY(nearColor(pixelAt(shot, vertical.center().x(), horizontal.center().y()), background, 14));
}

void ProxyStyleTest::tableHeadersSeparateOnlyAdjacentSections() {
  QTableWidget table(1, 2);
  table.setHorizontalHeaderLabels({QStringLiteral("Title"), QStringLiteral("Artist")});
  table.setColumnWidth(0, 120);
  table.setColumnWidth(1, 120);
  const QImage shot = showAndGrab(&table, QSize(280, 100));

  const QHeaderView *header = table.horizontalHeader();
  const QImage headerShot = header->viewport()->grab().toImage();
  const int separatorX = header->sectionViewportPosition(0) + header->sectionSize(0) - 1;
  const int firstLeft = header->sectionViewportPosition(0);
  const int lastRight = header->sectionViewportPosition(1) + header->sectionSize(1) - 1;
  const int y = headerShot.height() / 2;
  const QColor fill = CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface);
  const QColor separator = CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder);

  QCOMPARE(pixelAt(headerShot, separatorX, y), separator);
  QCOMPARE(pixelAt(headerShot, firstLeft, y), fill);
  QCOMPARE(pixelAt(headerShot, lastRight, y), fill);
}

void ProxyStyleTest::tableRowBrushIsPainted() {
  // A row's colour is data: an added or deleted file, a failed operation. An
  // app colours it with setBackground(), and the style paints the cell, so the
  // model's brush has to survive the cell painter instead of being dropped.
  QTableWidget table(2, 2);
  QColor tint = CommonUi::themeColor(CommonUi::ColorRole::Success);
  tint.setAlpha(56);
  for (int row = 0; row < 2; ++row) {
    for (int column = 0; column < 2; ++column) {
      auto *item = new QTableWidgetItem(QStringLiteral("cell"));
      if (row == 0) {
        item->setBackground(tint);
      }
      table.setItem(row, column, item);
    }
  }
  table.setColumnWidth(0, 90);
  table.setColumnWidth(1, 90);
  CommonUi::applyTableStyle(&table);
  const QImage shot = showAndGrab(&table, QSize(200, 140));

  const int headerHeight = table.horizontalHeader()->height();
  const int rowHeight = table.rowHeight(0);
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  const QColor tinted = pixelAt(shot, 70, headerHeight + rowHeight / 2);
  const QColor plain = pixelAt(shot, 70, headerHeight + rowHeight + rowHeight / 2);

  QVERIFY2(tinted.green() > plain.green(), "the tinted row does not read greener");
  QVERIFY(tinted.green() > tinted.red());
  QVERIFY(tinted.green() > tinted.blue());
  // The tint is translucent: it composites over the surface instead of
  // replacing it with the flat role colour.
  QVERIFY(!nearColor(tinted, surface, 2));
  QVERIFY(!nearColor(tinted, tint, 2));
  QVERIFY(nearColor(plain, surface, 2));
  // One band per row: the cell boundary must not cut it into two chips.
  const int rowMiddle = headerHeight + rowHeight / 2;
  QVERIFY(nearColor(pixelAt(shot, 89, rowMiddle), tinted, 6));
  QVERIFY(nearColor(pixelAt(shot, 90, rowMiddle), tinted, 6));
}

void ProxyStyleTest::tableViewInsetsItsCellContents() {
  // Cells keep the shared content inset. Without it a label started on the
  // cell border: titles read as clipped and column widths were padded by hand
  // to keep the last glyph off the edge.
  QTableWidget table(1, 2);
  auto *item = new QTableWidgetItem(QStringLiteral("Watch order"));
  QPixmap glyph(14, 14);
  glyph.fill(Qt::transparent);
  QPainter painter(&glyph);
  painter.fillRect(glyph.rect(), Qt::magenta);
  painter.end();
  item->setIcon(QIcon(glyph));
  table.setItem(0, 0, item);
  table.setColumnWidth(0, 160);
  table.setColumnWidth(1, 160);
  table.show();
  QVERIFY(QTest::qWaitForWindowExposed(&table));
  QApplication::processEvents();

  const QModelIndex index = table.model()->index(0, 0);
  const QRect cell = table.visualRect(index);
  QStyleOptionViewItem option;
  option.initFrom(&table);
  option.rect = cell;
  option.features = QStyleOptionViewItem::HasDisplay | QStyleOptionViewItem::HasDecoration;
  option.icon = item->icon();
  option.text = item->text();
  const QRect text =
      table.style()->subElementRect(QStyle::SE_ItemViewItemText, &option, &table);
  QCOMPARE(text.left() - cell.left(), CommonUi::scalePx(8));
  QCOMPARE(cell.right() - text.right(), CommonUi::scalePx(8));
  const QRect decoration =
      table.style()->subElementRect(QStyle::SE_ItemViewItemDecoration, &option, &table);
  QCOMPARE(decoration.left() - cell.left(), CommonUi::scalePx(8));

  // Painted, no glyph lands in the border strip: the inset is applied by the
  // paint, not only by the metric query.
  const QImage shot = table.viewport()->grab().toImage();
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  const int inset = CommonUi::scalePx(8);
  const QImage borderStrip = shot.copy(cell.left(), cell.top(), inset / 2, cell.height());
  QCOMPARE(inkPixels(borderStrip, ink, 60), 0);
  const QImage labelArea =
      shot.copy(cell.left() + inset, cell.top(), cell.width() - 2 * inset, cell.height());
  QVERIFY2(inkPixels(labelArea, ink, 60) > 20, "the cell label is not painted");

  // The inset is part of the measured item width, so a column resized to fit
  // its contents leaves the label room instead of eliding a title that fit.
  const QString longTitle = QStringLiteral("Example Series F");
  QTableWidget fitted(1, 1);
  fitted.setItem(0, 0, new QTableWidgetItem(longTitle));
  fitted.show();
  QVERIFY(QTest::qWaitForWindowExposed(&fitted));
  fitted.resizeColumnsToContents();
  QApplication::processEvents();
  QStyleOptionViewItem fittedOption;
  fittedOption.initFrom(&fitted);
  fittedOption.rect = fitted.visualRect(fitted.model()->index(0, 0));
  fittedOption.features = QStyleOptionViewItem::HasDisplay;
  const QRect fittedText =
      fitted.style()->subElementRect(QStyle::SE_ItemViewItemText, &fittedOption, &fitted);
  QVERIFY2(fittedText.width() >= fitted.fontMetrics().horizontalAdvance(longTitle),
           "an auto-fitted column is narrower than its label");
}

void ProxyStyleTest::listRowsLeaveVerticalPadding() {
  // Plain list rows need enough vertical padding to keep adjacent entries
  // visually distinct.
  QStringListModel model({QStringLiteral("one"), QStringLiteral("two")});
  QListView list;
  list.setModel(&model);
  list.resize(240, 120);
  list.show();
  QVERIFY(QTest::qWaitForWindowExposed(&list));
  QApplication::processEvents();

  const QRect row = list.visualRect(model.index(0, 0));
  QVERIFY2(row.height() >= list.fontMetrics().height() + 2 * CommonUi::scalePx(3),
           qPrintable(QStringLiteral("list row is %1px for %2px of text")
                          .arg(row.height())
                          .arg(list.fontMetrics().height())));
}

void ProxyStyleTest::itemViewsTrackThePointer() {
  // Delegates only receive pointer moves when the viewport tracks the mouse;
  // the shared style enables that so action areas can set the hand cursor.
  CommonUi::installProxyStyle(qApp);
  QStringListModel model({QStringLiteral("one"), QStringLiteral("two")});
  QListView list;
  list.setModel(&model);
  list.resize(240, 120);
  list.show();
  QVERIFY(QTest::qWaitForWindowExposed(&list));
  QVERIFY(list.hasMouseTracking());
  QVERIFY(list.viewport()->hasMouseTracking());
}

void ProxyStyleTest::treeBranchLinesClearTheChevron() {
  auto *style = CommonUi::installProxyStyle(qApp);
  QVERIFY(style);

  QTreeView tree;
  QStyleOption option;
  option.initFrom(&tree);
  option.rect = QRect(0, 0, CommonUi::scalePx(24), CommonUi::scalePx(40));
  option.state = QStyle::State_Enabled | QStyle::State_Children | QStyle::State_Item
      | QStyle::State_Sibling | QStyle::State_Open;

  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  QImage shot(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
  shot.fill(surface);
  QPainter painter(&shot);
  style->drawPrimitive(QStyle::PE_IndicatorBranch, &option, &painter, &tree);
  painter.end();

  // The branch code centres on QRect::center(), which floors an even width.
  const int centreX = option.rect.center().x();
  const int centreY = option.rect.center().y();
  // The trunk is one solid run above the expander: no dashes.
  for (int y = 1; y < CommonUi::scalePx(8); ++y) {
    QVERIFY2(pixelAt(shot, centreX, y) != surface,
             qPrintable(QStringLiteral("branch trunk is broken at y=%1").arg(y)));
  }
  QVERIFY2(pixelAt(shot, centreX, shot.height() - 2) != surface,
           "the branch trunk does not continue below the expander");
  // The expander owns the junction: the line ink stops before it, so no
  // pixel in the gap carries the trunk's colour (the glyph has its own ink).
  const QColor trunk = pixelAt(shot, centreX, 1);
  const auto distance = [](const QColor &a, const QColor &b) {
    return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green())
        + std::abs(a.blue() - b.blue());
  };
  const auto isTrunk = [&](int x, int y) {
    return distance(pixelAt(shot, x, y), trunk) <= 12;
  };
  for (int y = centreY - CommonUi::scalePx(3); y <= centreY + CommonUi::scalePx(3); ++y) {
    QVERIFY2(!isTrunk(centreX, y),
             qPrintable(QStringLiteral("the vertical branch runs through the expander at y=%1")
                            .arg(y)));
  }
  for (int x = centreX; x < centreX + CommonUi::scalePx(6); ++x) {
    QVERIFY2(!isTrunk(x, centreY),
             qPrintable(QStringLiteral("the horizontal branch runs through the expander at x=%1")
                            .arg(x)));
  }
  // The horizontal branch still reaches the item.
  QVERIFY2(pixelAt(shot, shot.width() - 2, centreY) != surface,
           "the horizontal branch is missing");
}

void ProxyStyleTest::segmentButtonsShareOneHeight() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto *group = new CommonUi::ButtonGroup(CommonUi::ButtonSize::M, &host);
  auto *plain = group->addButton(QStringLiteral("Bookmarks"), 0, false);
  auto *withMenu = new QPushButton(QStringLiteral("Daemon actions"));
  auto *menu = new QMenu(withMenu);
  menu->addAction(QStringLiteral("Force calendar sync"));
  withMenu->setMenu(menu);
  group->addButton(withMenu, 1, false);
  layout->addWidget(group);
  showAndGrab(&host, QSize(360, 60));

  QCOMPARE(plain->height(), withMenu->height());
  QCOMPARE(plain->y(), withMenu->y());
  QVERIFY(plain->height() > CommonUi::smallControlHeight());
}

void ProxyStyleTest::primaryVariantKeepsSquareSegmentCorners() {
  CommonUi::ButtonGroup group(CommonUi::ButtonSize::M);
  group.addButton(QStringLiteral("Before"), 0, false);
  auto *primary = group.addButton(QStringLiteral("Add Title"), 1, false);
  group.addButton(QStringLiteral("After"), 2, false);
  CommonUi::setStyleVariant(primary, CommonUi::StyleVariant::Primary);
  group.resize(group.sizeHint());

  const QImage shot = showAndGrab(&group);
  const QRect segment = primary->geometry();
  const int sampleY = segment.top() + CommonUi::scalePx(2);
  const QColor corner = pixelAt(shot, segment.left() + CommonUi::scalePx(1), sampleY);
  const QColor nextToCorner = pixelAt(shot, segment.left() + CommonUi::scalePx(8), sampleY);
  QCOMPARE(corner, nextToCorner);
}

void ProxyStyleTest::hoveredSegmentKeepsItsInnerBorderVisible() {
  CommonUi::ButtonGroup group(CommonUi::ButtonSize::S);
  auto *left = group.addButton(QString(), 0, false);
  auto *pinned = group.addButton(QString(), 1, false);
  group.addButton(QString(), 2, false);
  left->setFixedSize(34, 32);
  pinned->setFixedSize(42, 32);

  const QColor leftBorder = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
  CommonUi::setInstanceColors(left, QColor(), leftBorder);
  CommonUi::setInstanceColors(pinned, QColor(), CommonUi::themeColor(CommonUi::ColorRole::Accent));
  group.setPinnedButton(pinned);
  group.resize(group.sizeHint());
  showAndGrab(&group);

  QTest::mouseMove(left, QPoint(left->width() - 2, left->height() / 2));
  const int dividerX = left->geometry().right();
  const int dividerY = left->geometry().center().y();
  QTRY_COMPARE(group.childAt(dividerX, dividerY), static_cast<QWidget *>(left));

  const QImage shot = group.grab().toImage();
  QCOMPARE(pixelAt(shot, dividerX, dividerY), leftBorder);
}

void ProxyStyleTest::inlineLabelEditSizesItsEditorToTheText() {
  // Reported: clicking the watchlist title turned the label into an editor
  // narrower than its own text, so the first and last glyph were cut away.
  // The field's width has to come from the text plus whatever content inset the
  // style keeps beside it, which is the shared style's, not a hard-coded pad.
  QVERIFY(CommonUi::installProxyStyle(qApp));

  QWidget host;
  auto *layout = new QHBoxLayout(&host);
  auto *title = new CommonUi::InlineLabelEdit(&host);
  // The row the watchlist title lives in: the widget keeps its own width and the
  // stretch takes the rest.
  layout->addWidget(title, 0);
  layout->addStretch(1);
  host.resize(900, 120);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  const QString text = QStringLiteral("Example Series F - Season One");
  title->setText(text);
  title->beginEdit();
  QVERIFY(title->isEditing());
  QApplication::processEvents();

  QLineEdit *editor = title->editor();
  QStyleOptionFrame option;
  option.initFrom(editor);
  option.rect = editor->rect();
  const QRect content =
      editor->style()->subElementRect(QStyle::SE_LineEditContents, &option, editor);
  QVERIFY2(content.width() >= editor->fontMetrics().horizontalAdvance(text) + 8,
           qPrintable(QStringLiteral("editor content %1px for %2px of text")
                          .arg(content.width())
                          .arg(editor->fontMetrics().horizontalAdvance(text))));

  // The row hands the widget the width it asks for, so the hint is what the
  // field actually got.
  QCOMPARE(title->width(), title->sizeHint().width());

  // Typing a longer title keeps the field fitting it.
  const QString longer = text + QStringLiteral(" (Director's Cut)");
  editor->setText(longer);
  QApplication::processEvents();
  const QStyleOptionFrame longerOption = [&]() {
    QStyleOptionFrame value;
    value.initFrom(editor);
    value.rect = editor->rect();
    return value;
  }();
  const QRect longerContent =
      editor->style()->subElementRect(QStyle::SE_LineEditContents, &longerOption, editor);
  QVERIFY2(longerContent.width() >= editor->fontMetrics().horizontalAdvance(longer) + 8,
           "the field did not keep four pixels of room at each text edge while typing");
}

void ProxyStyleTest::variantsKeepTheirInkReadable() {
  const auto verifyContrast = [](const QImage &shot, CommonUi::StyleVariant variant,
                                 const QString &state) {
    const QColor fill = pixelAt(shot, CommonUi::scalePx(10), shot.height() / 2);
    const QRect band(CommonUi::scalePx(16), shot.height() / 2 - CommonUi::scalePx(7),
                     shot.width() - CommonUi::scalePx(32), CommonUi::scalePx(14));
    const QColor ink = inkAgainst(shot, band, fill);
    const double ratio = contrastRatio(ink, fill);
    QVERIFY2(ink != fill,
             qPrintable(QStringLiteral("variant %1 painted no label in %2 state")
                            .arg(static_cast<int>(variant)).arg(state)));
    QVERIFY2(ratio >= 4.5,
             qPrintable(QStringLiteral("variant %1 paints %2 on %3 in %4 state (%5:1)")
                            .arg(static_cast<int>(variant))
                            .arg(ink.name(), fill.name(), state)
                            .arg(ratio, 0, 'f', 2)));
  };
  const auto hoverAnimationSettled = [](QPushButton *button) {
    const auto animations = button->findChildren<QVariantAnimation *>();
    return std::none_of(animations.cbegin(), animations.cend(), [](const auto *animation) {
      return animation->state() == QAbstractAnimation::Running;
    });
  };

  for (const CommonUi::StyleVariant variant :
       {CommonUi::StyleVariant::Success, CommonUi::StyleVariant::Danger,
        CommonUi::StyleVariant::Error, CommonUi::StyleVariant::Primary,
        CommonUi::StyleVariant::Accent, CommonUi::StyleVariant::Muted,
        CommonUi::StyleVariant::Gold, CommonUi::StyleVariant::Warning,
        CommonUi::StyleVariant::DarkGreen, CommonUi::StyleVariant::Purple,
        CommonUi::StyleVariant::Blue, CommonUi::StyleVariant::Pill,
        CommonUi::StyleVariant::ColorPickerEmpty, CommonUi::StyleVariant::DashedAdd,
        CommonUi::StyleVariant::PanelButton}) {
    QPushButton button(QStringLiteral("Download"));
    button.move(320, 320);
    CommonUi::setStyleVariant(&button, variant);
    const QImage resting = showAndGrab(&button, QSize(160, 36));
    verifyContrast(resting, variant, QStringLiteral("resting"));
    const QColor restingFill =
        pixelAt(resting, CommonUi::scalePx(10), resting.height() / 2);

    QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
    QApplication::sendEvent(&button, &enter);
    QTRY_VERIFY_WITH_TIMEOUT(
        pixelAt(button.grab().toImage(), CommonUi::scalePx(10), button.height() / 2)
            != restingFill,
        1500);
    QTRY_VERIFY_WITH_TIMEOUT(hoverAnimationSettled(&button), 1500);
    verifyContrast(button.grab().toImage(), variant, QStringLiteral("hover"));

    button.setDown(true);
    verifyContrast(button.grab().toImage(), variant, QStringLiteral("held"));
  }

  QPushButton checked(QStringLiteral("Pinned"));
  checked.setCheckable(true);
  checked.setChecked(true);
  CommonUi::setStyleVariant(&checked, CommonUi::StyleVariant::Primary);
  const QImage checkedRest = showAndGrab(&checked, QSize(160, 36));
  verifyContrast(checkedRest, CommonUi::StyleVariant::Primary,
                 QStringLiteral("checked"));
  QEnterEvent checkedEnter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
  QApplication::sendEvent(&checked, &checkedEnter);
  QTRY_VERIFY_WITH_TIMEOUT(
      pixelAt(checked.grab().toImage(), CommonUi::scalePx(10), checked.height() / 2)
          != pixelAt(checkedRest, CommonUi::scalePx(10), checkedRest.height() / 2),
      1500);
  QTRY_VERIFY_WITH_TIMEOUT(hoverAnimationSettled(&checked), 1500);
  verifyContrast(checked.grab().toImage(), CommonUi::StyleVariant::Primary,
                 QStringLiteral("checked hover"));
  checked.setDown(true);
  verifyContrast(checked.grab().toImage(), CommonUi::StyleVariant::Primary,
                 QStringLiteral("checked held"));

  QWidget host;
  auto *layout = new QHBoxLayout(&host);
  auto *group = new CommonUi::ButtonGroup(CommonUi::ButtonSize::M, &host);
  group->addButton(QStringLiteral("Bookmarks"), 0, false);
  auto *addTitle = group->addButton(QStringLiteral("Add title"), 1, false);
  CommonUi::setStyleVariant(addTitle, CommonUi::StyleVariant::Primary);
  layout->addWidget(group);
  showAndGrab(&host, QSize(400, 60));
  verifyContrast(addTitle->grab().toImage(), CommonUi::StyleVariant::Primary,
                 QStringLiteral("grouped resting"));

  QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
  QApplication::sendEvent(addTitle, &enter);
  QTRY_COMPARE_WITH_TIMEOUT(
      pixelAt(addTitle->grab().toImage(), CommonUi::scalePx(10), addTitle->height() / 2),
      CommonUi::themeColor(CommonUi::ColorRole::Selection), 1500);
  verifyContrast(addTitle->grab().toImage(), CommonUi::StyleVariant::Primary,
                 QStringLiteral("grouped hover"));

  addTitle->setDown(true);
  verifyContrast(addTitle->grab().toImage(), CommonUi::StyleVariant::Primary,
                 QStringLiteral("grouped held"));

  QToolButton arrowButton;
  arrowButton.setArrowType(Qt::DownArrow);
  arrowButton.setFixedSize(48, 36);
  CommonUi::setStyleVariant(&arrowButton, CommonUi::StyleVariant::Primary);
  CommonUi::setSegmentPosition(&arrowButton, CommonUi::SegmentPosition::Only);
  showAndGrab(&arrowButton);
  QEnterEvent arrowEnter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
  QApplication::sendEvent(&arrowButton, &arrowEnter);
  QTRY_COMPARE_WITH_TIMEOUT(
      pixelAt(arrowButton.grab().toImage(), CommonUi::scalePx(10), arrowButton.height() / 2),
      CommonUi::themeColor(CommonUi::ColorRole::Selection), 1500);
  verifyContrast(arrowButton.grab().toImage(), CommonUi::StyleVariant::Primary,
                 QStringLiteral("arrow hover"));
  arrowButton.setDown(true);
  verifyContrast(arrowButton.grab().toImage(), CommonUi::StyleVariant::Primary,
                 QStringLiteral("arrow held"));
}

void ProxyStyleTest::paneCornersMaskTheSurfaceBehind() {
  // A rounded panel must let its parent show through the corners; a square fill
  // would paint them over and read as a box on a lighter window.
  const QColor behind(220, 40, 220);
  QWidget host;
  // A panel variant is what makes the host paint its instance colour, so the
  // probe compares against a surface that was really rendered.
  CommonUi::setStyleVariant(&host, CommonUi::StyleVariant::Panel);
  CommonUi::setInstanceColors(&host, behind);
  auto *panel = new QWidget(&host);
  CommonUi::setStyleVariant(panel, CommonUi::StyleVariant::Panel);
  panel->setGeometry(20, 20, 160, 80);
  showAndGrab(&host, QSize(240, 140));

  const QImage shot = host.grab().toImage();
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  QVERIFY2(nearColor(pixelAt(shot, 20, 20), behind, 5),
           "the panel's top-left corner painted over the parent");
  QVERIFY2(nearColor(pixelAt(shot, 20 + 159, 20 + 79), behind, 5),
           "the panel's bottom-right corner painted over the parent");
  QCOMPARE(pixelAt(shot, 20 + 80, 20 + 40), surface);
}

void ProxyStyleTest::splitterEdgesSquareTheTouchingCorner() {
  const QColor behind(220, 40, 220);
  QWidget host;
  CommonUi::setStyleVariant(&host, CommonUi::StyleVariant::Panel);
  CommonUi::setInstanceColors(&host, behind);
  auto *pane = new QWidget(&host);
  CommonUi::setStyleVariant(pane, CommonUi::StyleVariant::Panel);
  pane->setGeometry(20, 20, 160, 80);
  pane->setProperty(CommonUi::StyleProperties::SplitterLeft, true);
  pane->setProperty(CommonUi::StyleProperties::SplitterRight, true);
  showAndGrab(&host, QSize(240, 140));

  // Explicit edge overrides also apply to a panel outside of a splitter.
  const QImage shot = host.grab().toImage();
  QVERIFY2(!nearColor(pixelAt(shot, 20, 20), behind, 20),
           "a pane against a splitter left its corner cut out");
  QVERIFY2(!nearColor(pixelAt(shot, 20 + 159, 20 + 79), behind, 20),
           "a pane against a splitter left its corner cut out");
}

void ProxyStyleTest::splitterContactFollowsCurrentGeometry_data() {
  QTest::addColumn<Qt::Orientation>("orientation");
  QTest::addColumn<Qt::LayoutDirection>("direction");
  QTest::newRow("horizontal") << Qt::Horizontal << Qt::LeftToRight;
  QTest::newRow("horizontal-rtl") << Qt::Horizontal << Qt::RightToLeft;
  QTest::newRow("vertical") << Qt::Vertical << Qt::LeftToRight;
}

void ProxyStyleTest::splitterContactFollowsCurrentGeometry() {
  QFETCH(Qt::Orientation, orientation);
  QFETCH(Qt::LayoutDirection, direction);
  const QColor behind(220, 40, 220);
  QWidget host;
  QPalette palette = host.palette();
  palette.setColor(host.backgroundRole(), behind);
  host.setPalette(palette);
  host.setAutoFillBackground(true);
  auto *layout = new QVBoxLayout(&host);
  layout->setContentsMargins(12, 12, 12, 12);
  auto *splitter = new CommonUi::GripSplitter(orientation, &host);
  splitter->setLayoutDirection(direction);
  layout->addWidget(splitter);

  auto *first = new QWidget;
  auto *firstLayout = new QVBoxLayout(first);
  firstLayout->setContentsMargins(0, 0, 0, 0);
  auto *wrapper = new QWidget;
  auto *listLayout = new QVBoxLayout(wrapper);
  listLayout->setContentsMargins(0, 0, 0, 0);
  auto *list = new QListWidget;
  list->addItem(QStringLiteral("A watchlist title"));
  listLayout->addWidget(list);
  firstLayout->addWidget(wrapper);
  splitter->addWidget(first);

  auto *second = new QWidget;
  auto *secondLayout = new QVBoxLayout(second);
  secondLayout->setContentsMargins(0, 0, 0, 0);
  auto *panel = new QWidget;
  CommonUi::setStyleVariant(panel, CommonUi::StyleVariant::Panel);
  secondLayout->addWidget(panel);
  splitter->addWidget(second);

  QVERIFY(!showAndGrab(&host, QSize(400, 280)).isNull());
  splitter->setSizes({140, 140});
  QApplication::processEvents();
  const bool horizontal = orientation == Qt::Horizontal;
  const bool reversed = direction == Qt::RightToLeft;
  const Qt::Edge listEdge = horizontal ? (reversed ? Qt::LeftEdge : Qt::RightEdge)
                                       : Qt::BottomEdge;
  const Qt::Edge panelEdge = horizontal ? (reversed ? Qt::RightEdge : Qt::LeftEdge)
                                        : Qt::TopEdge;
  QCOMPARE(horizontal ? splitter->handle(1)->width() : splitter->handle(1)->height(), 10);

  const auto verifyCorners = [&](QWidget *surface, Qt::Edges squareEdges) {
    QCOMPARE(CommonUi::splitterContactEdges(surface), squareEdges);
    const QImage image = host.grab().toImage();
    const QRect rect(surface->mapTo(&host, QPoint()), surface->size());
    const auto verifyCorner = [&](QPoint point, Qt::Edges cornerEdges) {
      const QColor pixel = image.pixelColor(point);
      const bool rounded = nearColor(pixel, behind, 12);
      QVERIFY2(rounded == !(squareEdges & cornerEdges),
               qPrintable(QStringLiteral("%1 corner %2 at (%3, %4) painted %5")
                   .arg(QLatin1String(surface->metaObject()->className()))
                   .arg(cornerEdges.toInt()).arg(point.x()).arg(point.y()).arg(pixel.name())));
    };
    verifyCorner(rect.topLeft(), Qt::TopEdge | Qt::LeftEdge);
    verifyCorner(rect.topRight(), Qt::TopEdge | Qt::RightEdge);
    verifyCorner(rect.bottomLeft(), Qt::BottomEdge | Qt::LeftEdge);
    verifyCorner(rect.bottomRight(), Qt::BottomEdge | Qt::RightEdge);
  };
  verifyCorners(list, listEdge);
  verifyCorners(panel, panelEdge);

  // Even one pixel of padding keeps the corners round, including when the
  // splitter's own dimensions stay the same across the layout change.
  listLayout->setContentsMargins(reversed ? 1 : 0, 0, horizontal && !reversed ? 1 : 0,
                                 horizontal ? 0 : 1);
  secondLayout->setContentsMargins(horizontal && !reversed ? 1 : 0, horizontal ? 0 : 1,
                                   reversed ? 1 : 0, 0);
  QApplication::processEvents();
  verifyCorners(list, {});
  verifyCorners(panel, {});

  listLayout->setContentsMargins(0, 0, 0, 0);
  QApplication::processEvents();
  verifyCorners(list, listEdge);
  second->hide();
  QApplication::processEvents();
  verifyCorners(list, {});
}

void ProxyStyleTest::compactHelperSwitchesTheDenseMetrics() {
  QPushButton button(QStringLiteral("Compact"));
  const QSize regular = button.sizeHint();

  CommonUi::setCompact(&button);
  QVERIFY(button.property(CommonUi::StyleProperties::Compact).toBool());
  const QSize dense = button.sizeHint();
  // The dense step is the small-button one: same height, tighter padding, so a
  // compact control lines up with the SmallButton beside it.
  QCOMPARE(dense.height(), CommonUi::smallControlHeight());
  QVERIFY2(dense.width() < regular.width(),
           qPrintable(QStringLiteral("compact hint %1x%2 vs regular %3x%4")
                          .arg(dense.width())
                          .arg(dense.height())
                          .arg(regular.width())
                          .arg(regular.height())));

  CommonUi::setCompact(&button, false);
  QVERIFY2(!button.property(CommonUi::StyleProperties::Compact).isValid(),
           "clearing compact must remove the property, not write false");
  QCOMPARE(button.sizeHint(), regular);
}

void ProxyStyleTest::compactSpinBoxesMeasureLikeTheButtonsBesideThem() {
  // Reported: the editor's Amplify / Tempo / Pitch fields stood taller than the
  // Crossjoin and Reset buttons on their row, so the row grew to the field
  // height and the buttons floated in it.
  QSpinBox regularSpin;
  QDoubleSpinBox regularDouble;
  CommonUi::CompactSpinBox tempo;
  CommonUi::CompactDoubleSpinBox gain;

  QCOMPARE(tempo.sizeHint().height(), CommonUi::smallControlHeight());
  QCOMPARE(gain.sizeHint().height(), CommonUi::smallControlHeight());
  QVERIFY2(tempo.sizeHint().height() < regularSpin.sizeHint().height(),
           qPrintable(QStringLiteral("compact %1 vs regular %2")
                          .arg(tempo.sizeHint().height())
                          .arg(regularSpin.sizeHint().height())));
  QVERIFY(gain.sizeHint().height() < regularDouble.sizeHint().height());

  // The dense height holds beside the button they line up with, and the value
  // stays editable: the field keeps room for its text and its arrows.
  QWidget host;
  auto *layout = new QHBoxLayout(&host);
  auto *button = new CommonUi::SmallButton(QStringLiteral("Reset"), &host);
  auto *tempoField = new CommonUi::CompactSpinBox(&host);
  tempoField->setValue(120);
  auto *gainField = new CommonUi::CompactDoubleSpinBox(&host);
  gainField->setValue(8.5);
  layout->addWidget(button);
  layout->addWidget(tempoField);
  layout->addWidget(gainField);
  layout->addStretch(1);
  host.adjustSize();
  showAndGrab(&host);

  QCOMPARE(button->height(), CommonUi::smallControlHeight());
  for (QAbstractSpinBox *field : {static_cast<QAbstractSpinBox *>(tempoField),
                                  static_cast<QAbstractSpinBox *>(gainField)}) {
    QCOMPARE(field->height(), button->height());
    QVERIFY(field->width() > field->height());
    // The editor still fits its own text at the dense height, so the value does
    // not lose half its line to the shorter field.
    auto *editor = field->findChild<QLineEdit *>();
    QVERIFY(editor);
    QVERIFY(editor->height() >= field->fontMetrics().height());
  }
}

void ProxyStyleTest::dividerPaintsANeutralRule() {
  // Reported: the rule between two clock values was filled with the border
  // token, so it read as the blue edge of a field rather than a separator.
  QFrame panel;
  CommonUi::setStyleVariant(&panel, CommonUi::StyleVariant::Panel);
  auto *layout = new QVBoxLayout(&panel);
  auto *divider = new QFrame;
  CommonUi::setStyleVariant(divider, CommonUi::StyleVariant::Divider);
  divider->setFixedHeight(1);
  layout->addWidget(divider);
  const QImage shot = showAndGrab(&panel, QSize(160, 40));

  const QColor rule = pixelAt(shot, divider->geometry().center().x(),
                              divider->geometry().center().y());
  QCOMPARE(rule.alpha(), 255);
  const int spread = std::max({rule.red(), rule.green(), rule.blue()})
                     - std::min({rule.red(), rule.green(), rule.blue()});
  QVERIFY2(spread <= 14,
           qPrintable(QStringLiteral("the rule is not neutral: %1").arg(rule.name())));
  QVERIFY2(rule.blue() <= rule.red(),
           qPrintable(QStringLiteral("the rule reads blue: %1").arg(rule.name())));
  QVERIFY2(rule != CommonUi::themeColor(CommonUi::ColorRole::Border),
           "a divider is not the border that outlines fields");
}

void ProxyStyleTest::themeHelpersAreInvokable() {
  // A PySide6 app reaches common-qt through QApplication.style() and the
  // meta-object system alone, so the helpers it needs must be invokable there.
  auto *style = qobject_cast<CommonUi::ProxyStyle *>(qApp->style());
  QVERIFY(style);
  const auto *meta = style->metaObject();
  for (const QString &signature :
       {QStringLiteral("color(QString)"), QStringLiteral("expandQss(QString)"),
        QStringLiteral("setTextStyle(QWidget*,QString)"),
        QStringLiteral("setInstanceColors(QWidget*,QColor,QColor,QColor)"),
        QStringLiteral("applyTableStyle(QTableView*,double)"),
        QStringLiteral("scalePx(int)")}) {
    QVERIFY2(meta->indexOfMethod(signature.toLatin1().constData()) >= 0,
             qPrintable(QStringLiteral("ProxyStyle has no invokable %1").arg(signature)));
  }

  const QString token = QStringLiteral("@accent");
  QColor accent;
  QVERIFY(QMetaObject::invokeMethod(style, "color", Q_RETURN_ARG(QColor, accent),
                                    Q_ARG(QString, token)));
  QCOMPARE(accent, CommonUi::themeColor(CommonUi::ColorRole::Accent));

  QString expanded;
  QVERIFY(QMetaObject::invokeMethod(style, "expandQss", Q_RETURN_ARG(QString, expanded),
                                    Q_ARG(QString, token)));
  QCOMPARE(expanded, accent.name());

  int scaled = 0;
  QVERIFY(QMetaObject::invokeMethod(style, "scalePx", Q_RETURN_ARG(int, scaled),
                                    Q_ARG(int, 12)));
  QCOMPARE(scaled, CommonUi::scalePx(12));
}

QTEST_MAIN(ProxyStyleTest)
#include "proxy_style_test.moc"
