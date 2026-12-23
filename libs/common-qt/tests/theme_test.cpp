#include <common-qt/app_ui_scale.h>
#include <common-qt/proxy_style.h>
#include <common-qt/row_selection_delegate.h>
#include <common-qt/search_line_edit.h>
#include <common-qt/small_button.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QSignalSpy>
#include <QSet>
#include <QStyleOptionFrame>
#include <QTableView>
#include <QtTest>


namespace {

double contrastRatio(const QColor &a, const QColor &b) {
  auto luminance = [](const QColor &color) {
    auto channel = [](double srgb) {
      return srgb <= 0.03928 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) +
           0.0722 * channel(color.blueF());
  };
  const double high = std::max(luminance(a), luminance(b));
  const double low = std::min(luminance(a), luminance(b));
  return (high + 0.05) / (low + 0.05);
}

const QVector<QPair<double, QColor>> kBlackToWhite = {{0.0, QColor(QStringLiteral("#000000"))},
                                                      {10.0, QColor(QStringLiteral("#ffffff"))}};

} // namespace

class ThemeTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void contrastTextColourIsReadable();
  void colourRampInterpolatesAndClamps();
  void uiScaleSelectorUsesOnePercentSteps();
  void emphasisBordersScaleAndStayFine();
  void uiScaleAndThemeConfigApply();
  void themeMetricsApplyToWidgets();
  void styleVariantsRoundTripByName();
  void styleMetricsAndPaintFollowThemeOverrides();
  void rowHoverOverrideKeepsSharedAlpha();
  void designTokensExpandFromTheTheme();
  void typeScaleMatchesGeneratedTokens();
  void everyEditableTokenHasDefault();
  void buttonOwnStylesheetKeepsTheThemedInk();
  void textStylesUseTheSharedTokens();
  void flatSurfaceClearsTheScrollAreaChrome();
  void themeConfigDiffListsOnlyChanges();
  void themeConfigJsonRoundTripsAndClamps();
  void themeConfigRoundTripsThroughFile();
  void badgeColoursFollowThemeOverrides();
  void scoreColorIndexesConfiguredThresholds();
  void scoreInkUsesExcellentInkAtNineAndAbove();
  void tagColoursSeparateSimilarlyPrefixedTags();
  void tagPaletteUsesEverySlot();
  void comboBoxWheelNeverChangesValue();
  void spinBoxAndSliderIgnoreWheel();
  void selectedTreeRowIsRoundedOnlyAtItsOuterEnds();
  void highlightedTreeRowCoversItsIndentAndKeepsTheArrow();
  void selectedMultiColumnTreeRowKeepsEveryColumnsText();
};

void ThemeTest::initTestCase() {
  // The test must not depend on whatever shared theme file the developer has
  // saved; the overrides are restored explicitly in the scaling test.
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  qApp->setStyleSheet(CommonUi::getApplicationStylesheet(QStringLiteral("")));
}

void ThemeTest::styleVariantsRoundTripByName() {
  QWidget widget;
  QSet<QString> names;
  const int last = static_cast<int>(CommonUi::StyleVariant::PanelButton);
  for (int value = 0; value <= last; ++value) {
    const auto variant = static_cast<CommonUi::StyleVariant>(value);
    const QString name = CommonUi::styleVariantName(variant);
    QVERIFY(!name.isEmpty());
    QVERIFY2(!names.contains(name), qPrintable(name));
    names.insert(name);

    CommonUi::setStyleVariant(&widget, variant);
    QCOMPARE(CommonUi::styleVariant(&widget),
             std::optional<CommonUi::StyleVariant>{variant});
  }
  QCOMPARE(names.size(), last + 1);
}

void ThemeTest::contrastTextColourIsReadable() {
  const struct {
    QColor background;
    QColor expected;
  } cases[] = {
      {QColor(CommonUi::Palette::BgWindow), QColor(CommonUi::Palette::TextPrimary)},
      {QColor(CommonUi::Palette::TextPrimary), QColor(CommonUi::Palette::TextOnAccent)},
      {QColor(CommonUi::Palette::AccentGreen), QColor(CommonUi::Palette::TextOnAccent)},
      {QColor(QStringLiteral("#A8D292")), QColor(CommonUi::Palette::TextOnAccent)},
      {QColor(QStringLiteral("#F0D8A0")), QColor(CommonUi::Palette::TextOnAccent)},
  };

  for (const auto &entry : cases) {
    QCOMPARE(CommonUi::contrastTextColor(entry.background), entry.expected);
    // Either choice must clear the WCAG AA threshold for body text.
    QVERIFY(contrastRatio(entry.expected, entry.background) >= 4.5);
  }
}

void ThemeTest::emphasisBordersScaleAndStayFine() {
  const qreal original = CommonUi::uiScaleFactor();
  CommonUi::setUiScaleFactor(1.0);
  QVERIFY(CommonUi::emphasisBorderWidth() < 0.75);
  const qreal baseWidth = CommonUi::emphasisBorderWidth();
  CommonUi::setUiScaleFactor(2.0);
  QCOMPARE(CommonUi::emphasisBorderWidth(), baseWidth * 2.0);
  CommonUi::setUiScaleFactor(original);
}

void ThemeTest::selectedTreeRowIsRoundedOnlyAtItsOuterEnds() {
  // applyTheme() gives every tree the shared row painting; installing it here
  // exercises the same path without a second stylesheet application.
  CommonUi::installRowSelection(qApp);

  QStandardItemModel model(1, 2);
  model.setItem(0, 0, new QStandardItem(QStringLiteral("Title")));
  model.setItem(0, 1, new QStandardItem(QStringLiteral("Year")));

  QTreeView tree;
  tree.setModel(&model);
  tree.setRootIsDecorated(false);
  tree.setColumnWidth(0, 120);
  tree.setColumnWidth(1, 120);
  tree.resize(420, 120);
  tree.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tree));
  QVERIFY(qobject_cast<const CommonUi::RowSelectionDelegate *>(tree.itemDelegate()));

  tree.selectionModel()->select(model.index(0, 0), QItemSelectionModel::ClearAndSelect |
                                                      QItemSelectionModel::Rows);
  qApp->processEvents();

  const QImage shot = tree.viewport()->grab().toImage();
  const QRect span =
      tree.visualRect(model.index(0, 0)).united(tree.visualRect(model.index(0, 1)));
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);

  // One bar per row: everywhere inside its ends, column seams included.
  const QPoint filled[] = {{span.left() + 4, span.center().y()},
                           {span.center().x(), span.center().y()},
                           {span.right() - 4, span.center().y()}};
  for (const QPoint &point : filled) {
    QCOMPARE(QColor(shot.pixel(point)), selection);
  }

  // The ends are rounded, so the outer corner pixels stay the surface colour.
  const QPoint corners[] = {{span.left(), span.top()}, {span.right(), span.bottom()}};
  for (const QPoint &point : corners) {
    QVERIFY(QColor(shot.pixel(point)) != selection);
  }

  // The pointer rests on the row it just selected. The hover fill must not be
  // painted per cell on top of the bar: that is the second rectangle with its
  // own four corners.
  const QPoint hoverPoint(span.center().x(), span.center().y());
  QHoverEvent hover(QEvent::HoverMove, hoverPoint, hoverPoint, hoverPoint);
  QApplication::sendEvent(tree.viewport(), &hover);
  qApp->processEvents();

  const QImage hovered = tree.viewport()->grab().toImage();
  for (const QPoint &point : filled) {
    QCOMPARE(QColor(hovered.pixel(point)), selection);
  }
  for (const QPoint &point : corners) {
    QVERIFY(QColor(hovered.pixel(point)) != selection);
  }
}

void ThemeTest::highlightedTreeRowCoversItsIndentAndKeepsTheArrow() {
  CommonUi::installRowSelection(qApp);

  QStandardItemModel model;
  auto *parent = new QStandardItem(QStringLiteral("Parent"));
  parent->appendRow(new QStandardItem(QStringLiteral("Child")));
  model.appendRow(parent);

  QTreeView tree;
  tree.setModel(&model);
  tree.setRootIsDecorated(true);
  tree.resize(300, 160);
  tree.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tree));
  tree.expandAll();

  tree.selectionModel()->select(model.index(0, 0), QItemSelectionModel::ClearAndSelect |
                                                      QItemSelectionModel::Rows);
  qApp->processEvents();

  const QImage shot = tree.viewport()->grab().toImage();
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  const QRect row = tree.visualRect(model.index(0, 0));

  // One bar for the whole row: the indent left of column 0 is part of it, so no
  // second rectangle sits beside the highlighted row.
  QCOMPARE(QColor(shot.pixel(0, row.center().y())), selection);

  // Branches are painted before the delegates, so the bar would hide the expand
  // arrow if the delegate did not draw it again.
  bool arrowVisible = false;
  for (int x = qMax(0, row.left() - tree.indentation()); x < row.left() && !arrowVisible; ++x) {
    for (int y = row.top(); y <= row.bottom(); ++y) {
      if (QColor(shot.pixel(x, y)) != selection) {
        arrowVisible = true;
        break;
      }
    }
  }
  QVERIFY(arrowVisible);
}

void ThemeTest::selectedMultiColumnTreeRowKeepsEveryColumnsText() {
  CommonUi::installRowSelection(qApp);

  QStandardItemModel model(1, 3);
  model.setItem(0, 0, new QStandardItem(QStringLiteral("Widget")));
  model.setItem(0, 1, new QStandardItem(QStringLiteral("Class")));
  model.setItem(0, 2, new QStandardItem(QStringLiteral("Geometry")));

  QTreeView tree;
  tree.setModel(&model);
  tree.setRootIsDecorated(false);
  tree.setColumnWidth(0, 120);
  tree.setColumnWidth(1, 120);
  tree.setColumnWidth(2, 120);
  tree.resize(420, 120);
  tree.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tree));

  tree.selectionModel()->select(model.index(0, 0), QItemSelectionModel::ClearAndSelect |
                                                      QItemSelectionModel::Rows);
  qApp->processEvents();

  const QImage shot = tree.viewport()->grab().toImage();
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  for (int col = 0; col < 3; ++col) {
    const QRect cell = tree.visualRect(model.index(0, col));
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

void ThemeTest::colourRampInterpolatesAndClamps() {
  const struct {
    double value;
    int channel;
  } cases[] = {
      {0.0, 0x00},  {5.0, 0x80}, {10.0, 0xff}, {-5.0, 0x00}, // below the first stop
      {15.0, 0xff},                                          // above the last stop
  };

  for (const auto &entry : cases) {
    const QColor actual = CommonUi::interpolateColorRamp(entry.value, kBlackToWhite);
    QVERIFY(qAbs(actual.red() - entry.channel) <= 1);
    QVERIFY(qAbs(actual.green() - entry.channel) <= 1);
    QVERIFY(qAbs(actual.blue() - entry.channel) <= 1);
  }

  QVERIFY(!CommonUi::interpolateColorRamp(5.0, {}).isValid());
}

void ThemeTest::uiScaleSelectorUsesOnePercentSteps() {
  CommonUi::UiScaleSelector selector;
  auto *spinBox = selector.findChild<QSpinBox *>();
  QVERIFY(spinBox);
  QCOMPARE(spinBox->minimum(), 75);
  QCOMPARE(spinBox->maximum(), 300);
  QCOMPARE(spinBox->singleStep(), 1);
  QCOMPARE(spinBox->suffix(), QStringLiteral("%"));

  selector.setPercent(110);
  QCOMPARE(selector.percent(), 110);
  selector.setPercent(301);
  QCOMPARE(selector.percent(), 300);
}

void ThemeTest::comboBoxWheelNeverChangesValue() {
  // applyTheme() installs the guard for every app in the suite.
  CommonUi::applyTheme(qApp);

  QScrollArea area;
  area.setWidgetResizable(true);
  auto *content = new QWidget;
  content->setMinimumHeight(1200);
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(0, 0, 0, 0);
  auto *combo = new QComboBox(content);
  combo->addItems({QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")});
  layout->addWidget(combo, 0, Qt::AlignTop);
  area.setWidget(content);
  area.resize(320, 200);
  area.show();
  QVERIFY(QTest::qWaitForWindowExposed(&area));
  QApplication::processEvents();

  // The guard replaces Qt's WheelFocus policy, not only the wheel event.
  QCOMPARE(combo->focusPolicy(), Qt::StrongFocus);
  QCOMPARE(combo->currentIndex(), 0);
  QCOMPARE(area.verticalScrollBar()->value(), 0);

  // A focused-but-never-clicked combo (a dialog often focuses its first
  // field) must still not step when the page is scrolled.
  combo->setFocus();
  QVERIFY(combo->hasFocus());
  const QPointF local(combo->width() / 2.0, combo->height() / 2.0);
  // Deliver through the window, the way a real wheel arrives, not straight to
  // the widget: this proves the app-level filter sees the routed event.
  const QPointF windowPos =
      combo->mapTo(&area, QPoint(qRound(local.x()), qRound(local.y())));
  QTest::wheelEvent(area.windowHandle(), windowPos, QPoint(0, -120));
  QApplication::processEvents();
  QCOMPARE(combo->currentIndex(), 0);
  QVERIFY(area.verticalScrollBar()->value() > 0);

  // Even a click on the combo does not make the wheel edit its value: the
  // only wheel that reaches a combo is the one scrolling an open popup.
  QMouseEvent press(QEvent::MouseButtonPress, local, combo->mapToGlobal(local), Qt::LeftButton,
                    Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(combo, &press);
  combo->hidePopup();
  combo->setFocus();
  QTest::wheelEvent(area.windowHandle(), windowPos, QPoint(0, -120));
  QApplication::processEvents();
  QCOMPARE(combo->currentIndex(), 0);
}

void ThemeTest::spinBoxAndSliderIgnoreWheel() {
  CommonUi::applyTheme(qApp);

  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  layout->setContentsMargins(0, 0, 0, 0);
  auto *spin = new QSpinBox(&host);
  spin->setRange(0, 10);
  spin->setValue(5);
  auto *slider = new QSlider(Qt::Vertical, &host);
  slider->setRange(0, 100);
  slider->setValue(50);
  layout->addWidget(spin);
  layout->addWidget(slider, 1);
  host.resize(200, 300);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  QApplication::processEvents();

  auto wheel = [&host](QWidget *widget) {
    const QPoint local(widget->width() / 2, widget->height() / 2);
    QTest::wheelEvent(host.windowHandle(), widget->mapTo(&host, local), QPoint(0, -120));
    QApplication::processEvents();
  };
  auto press = [](QWidget *widget) {
    const QPointF local(widget->width() / 2.0, widget->height() / 2.0);
    QMouseEvent event(QEvent::MouseButtonPress, local, widget->mapToGlobal(local), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
  };

  QCOMPARE(spin->focusPolicy(), Qt::StrongFocus);
  spin->setFocus();
  QVERIFY(spin->hasFocus());
  wheel(spin);
  QCOMPARE(spin->value(), 5);
  // A click does not opt the spin box into hover-wheel edits either.
  press(spin);
  wheel(spin);
  QCOMPARE(spin->value(), 5);

  slider->setFocus();
  QVERIFY(slider->hasFocus());
  wheel(slider);
  QCOMPARE(slider->value(), 50);
  press(slider);
  const int valueAfterClick = slider->value();
  wheel(slider);
  QCOMPARE(slider->value(), valueAfterClick);
}

void ThemeTest::uiScaleAndThemeConfigApply() {
  CommonUi::setUiScaleFactor(1.5);
  QCOMPARE(CommonUi::scalePx(10), 15);
  QCOMPARE(CommonUi::smallControlHeight(), 36);

  // The style owns the widget look, so the only stylesheet left is a caller's
  // own snippet, still expanded and scaled through the shared tokens.
  const QString scaled =
      CommonUi::getApplicationStylesheet(QStringLiteral("QWidget { padding: 10px; }"));
  QVERIFY(scaled.contains(QStringLiteral("padding: 15px")));

  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.colors.insert(QStringLiteral("window"), QColor(QStringLiteral("#010203")));
  config.baseFontPx = 16;
  config.hintIndentPx = 18;
  CommonUi::applyThemeConfig(config);

  QCOMPARE(CommonUi::themeColor(CommonUi::ColorRole::WindowBackground),
           QColor(QStringLiteral("#010203")));
  const QString overridden =
      CommonUi::getApplicationStylesheet(QStringLiteral("QWidget { color: @window; }"));
  QVERIFY(overridden.contains(QStringLiteral("#010203")));

  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
}

void ThemeTest::themeMetricsApplyToWidgets() {
  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.cornerRadiusPx = 9;
  config.controlHeightPx = 30;
  config.codeFontPx = 15;
  config.tableRowHeightPx = 22;
  CommonUi::applyThemeConfig(config);

  QCOMPARE(CommonUi::smallControlHeight(), 30);
  QCOMPARE(CommonUi::codeFontPixelSize(), 15);
  QCOMPARE(CommonUi::themedQss(QStringLiteral("border-radius: @radius;")),
           QStringLiteral("border-radius: 9px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("border-radius: @radius-sm;")),
           QStringLiteral("border-radius: 8px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("border-radius: @radius-xs;")),
           QStringLiteral("border-radius: 7px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("border-radius: @radius-lg;")),
           QStringLiteral("border-radius: 10px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("height: @control-height;")),
           QStringLiteral("height: 30px;"));

  // No rules are authored for widgets any more; the style reads these tokens
  // directly, so the sheet stays empty unless a caller adds one.
  QVERIFY(CommonUi::getApplicationStylesheet().isEmpty());

  QTableView table;
  CommonUi::applyTableStyle(&table);
  QCOMPARE(table.verticalHeader()->defaultSectionSize(), 22);

  // 0 keeps the view's own row height: no override is recorded.
  config.tableRowHeightPx = 0;
  config.controlHeightPx = 24;
  config.cornerRadiusPx = 5;
  config.codeFontPx = CommonUi::kCodeFontPixelSize;
  CommonUi::applyThemeConfig(config);
  QCOMPARE(CommonUi::smallControlHeight(), 24);
  QCOMPARE(CommonUi::codeFontPixelSize(), CommonUi::kCodeFontPixelSize);

  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
}

void ThemeTest::styleMetricsAndPaintFollowThemeOverrides() {
  // A theme override has to reach the style, not just the token table: the
  // review asked for a non-default config that changes measured geometry and
  // the painted pixels. Default parity alone cannot prove the plumbing.
  CommonUi::installProxyStyle(qApp);
  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.controlHeightPx = 32;
  config.cornerRadiusPx = 9;
  config.colors.insert(QStringLiteral("button-surface"), QColor(QStringLiteral("#123456")));
  CommonUi::applyThemeConfig(config);

  QPushButton dense(QStringLiteral("Theme"));
  CommonUi::setCompact(&dense, true);
  QCOMPARE(dense.sizeHint().height(), 32);

  // Pixel metrics come from the shared tokens, so the ui scale reaches them.
  CommonUi::setUiScaleFactor(2.0);
  QCOMPARE(qApp->style()->pixelMetric(QStyle::PM_IndicatorWidth),
           2 * CommonUi::DesignTokens::Choice::CheckboxSize);
  CommonUi::setUiScaleFactor(1.0);

  QPushButton button(QStringLiteral("Fill"));
  button.resize(100, 30);
  button.show();
  QVERIFY(QTest::qWaitForWindowExposed(&button));
  QApplication::processEvents();
  const QImage shot = button.grab().toImage();
  QCOMPARE(shot.pixelColor(shot.width() / 4, shot.height() / 2),
           QColor(QStringLiteral("#123456")));

  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
}

void ThemeTest::everyEditableTokenHasDefault() {
  // A colour in the theme editor is only usable if it also has a default: the
  // store accepts a token from theme.json only when the editor lists it, and the
  // editor reads its starting value from the palette defaults.
  const CommonUi::ThemeConfig defaults = CommonUi::defaultThemeConfig();
  const QStringList names = CommonUi::themeColorTokenNames();
  QVERIFY(!names.isEmpty());
  for (const QString &name : names) {
    QVERIFY2(defaults.colors.value(name).isValid(),
             qPrintable(QStringLiteral("editable token %1 has no default").arg(name)));
  }

  // The field surface the style paints is one of them, through its own role.
  QVERIFY(names.contains(QStringLiteral("input-surface")));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("background: @input-surface;")),
           QStringLiteral("background: %1;")
               .arg(CommonUi::themeColor(CommonUi::ColorRole::InputSurface).name()));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("background: @button-bg;")),
           QStringLiteral("background: %1;")
               .arg(CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface).name()));
  CommonUi::ThemeConfig aliasConfig = defaults;
  aliasConfig.colors.insert(QStringLiteral("button-surface"), QColor(QStringLiteral("#123456")));
  CommonUi::applyThemeConfig(aliasConfig);
  QCOMPARE(CommonUi::themedQss(QStringLiteral("background: @button-bg;")),
           QStringLiteral("background: #123456;"));
  CommonUi::applyThemeConfig(defaults);
  QVERIFY2(CommonUi::themeColor(CommonUi::ColorRole::InputSurface)
               != CommonUi::themeColor(CommonUi::ColorRole::Surface),
           "the input surface is the panel surface");
}

void ThemeTest::rowHoverOverrideKeepsSharedAlpha() {
  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.colors.insert(QStringLiteral("row-hover"), QColor(QStringLiteral("#123456")));
  CommonUi::applyThemeConfig(config);

  const QColor hover = CommonUi::rowHoverColor();
  QCOMPARE(hover.red(), 0x12);
  QCOMPARE(hover.green(), 0x34);
  QCOMPARE(hover.blue(), 0x56);
  QCOMPARE(hover.alpha(), CommonUi::DesignTokens::Color::SurfaceRowHoverAlpha);

  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
}

void ThemeTest::designTokensExpandFromTheTheme() {
  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.baseFontPx = 13;
  CommonUi::applyThemeConfig(config);

  // Longest name first: @space-48 must not be eaten by @space-4.
  QCOMPARE(CommonUi::themedQss(QStringLiteral("padding: @space-48;")),
           QStringLiteral("padding: 48px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("padding: @space-4;")),
           QStringLiteral("padding: 4px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("font-size: @font-2xs;")),
           QStringLiteral("font-size: 10px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("font-size: @font-xs;")),
           QStringLiteral("font-size: 11px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("font-size: @font-base;")),
           QStringLiteral("font-size: 13px;"));
  QCOMPARE(CommonUi::themedQss(QStringLiteral("font-size: @font-lg;")),
           QStringLiteral("font-size: 16px;"));

  // The type scale moves with the user's base size instead of being frozen.
  config.baseFontPx = 16;
  CommonUi::applyThemeConfig(config);
  QCOMPARE(CommonUi::themedQss(QStringLiteral("font-size: @font-lg;")),
           QStringLiteral("font-size: 19px;"));

  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
}

void ThemeTest::typeScaleMatchesGeneratedTokens() {
  const struct {
    CommonUi::FontScale scale;
    const char *token;
    int delta;
  } steps[] = {
      {CommonUi::FontScale::Xxs, "@font-2xs", -3},
      {CommonUi::FontScale::Xs, "@font-xs", -2},
      {CommonUi::FontScale::Sm, "@font-sm", -1},
      {CommonUi::FontScale::Base, "@font-base", 0},
      {CommonUi::FontScale::Md, "@font-md", 1},
      {CommonUi::FontScale::Lg, "@font-lg", 3},
      {CommonUi::FontScale::Xl, "@font-xl", 7},
      {CommonUi::FontScale::Xxl, "@font-2xl", 11},
  };
  CommonUi::setUiScaleFactor(1.0);
  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.baseFontPx = 13;
  CommonUi::applyThemeConfig(config);
  for (const auto &step : steps) {
    QCOMPARE(CommonUi::themeFont(step.scale).pixelSize(), 13 + step.delta);
    QCOMPARE(CommonUi::themedQss(QStringLiteral("font-size: %1;").arg(step.token)),
             QStringLiteral("font-size: %1px;").arg(13 + step.delta));
  }

  config.baseFontPx = 9;
  CommonUi::applyThemeConfig(config);
  QCOMPARE(CommonUi::themeFont(CommonUi::FontScale::Xxs).pixelSize(), 9);
  QCOMPARE(CommonUi::themedQss(QStringLiteral("font-size: @font-2xs;")),
           QStringLiteral("font-size: 9px;"));
  QCOMPARE(CommonUi::themeFont(CommonUi::FontScale::Inherit).pixelSize(), -1);
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
}

void ThemeTest::buttonOwnStylesheetKeepsTheThemedInk() {
  // A button carrying its own stylesheet (the watchlist menu chevron) still
  // takes its ink from the themed palette, which is what lets an app paint its
  // own glyph in exactly the label's colour.
  CommonUi::applyTheme(qApp);
  QWidget host;
  auto *button = new QPushButton(QStringLiteral("Daemon actions"), &host);
  button->setStyleSheet(QStringLiteral("QPushButton { padding-left: 26px; padding-right: 26px; }"
                                       "QPushButton::menu-indicator { image: none; width: 0; }"));
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  qApp->processEvents();

  QCOMPARE(button->palette().color(QPalette::ButtonText),
           CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
}

void ThemeTest::textStylesUseTheSharedTokens() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  QCOMPARE(CommonUi::themeColorToken(CommonUi::ColorRole::SecondaryText),
           QStringLiteral("@muted"));
  QCOMPARE(CommonUi::themeColorToken(CommonUi::ColorRole::Accent), QStringLiteral("@accent"));
  // The hover step of a toggled button is a theme colour too, so a user theme
  // can retune it without touching the style.
  QCOMPARE(CommonUi::themeColorToken(CommonUi::ColorRole::ToggledButtonHover),
           QStringLiteral("@selection-toggled-hover"));

  // The text style is a contract the style resolves, not a snippet: a theme
  // change re-resolves it for every widget that carries the properties.
  QLabel caption;
  CommonUi::setTextStyle(&caption, CommonUi::TextStyles::Caption);
  QCOMPARE(caption.property(CommonUi::StyleProperties::TextRole).toInt(),
           static_cast<int>(CommonUi::ColorRole::SecondaryText));
  QCOMPARE(caption.property(CommonUi::StyleProperties::FontScale).toInt(), -2);
  QCOMPARE(caption.palette().color(QPalette::WindowText),
           CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
  QCOMPARE(caption.font().pixelSize(), CommonUi::themeFontPixelSize() - CommonUi::scalePx(2));
  QVERIFY(caption.styleSheet().isEmpty());

  QLabel section;
  CommonUi::setTextStyle(&section, CommonUi::TextStyles::Section);
  QCOMPARE(section.property(CommonUi::StyleProperties::TextRole).toInt(),
           static_cast<int>(CommonUi::ColorRole::Accent));
  QCOMPARE(section.property(CommonUi::StyleProperties::FontScale).toInt(), -2);
  QVERIFY(section.property(CommonUi::StyleProperties::Bold).toBool());

  QLabel body;
  CommonUi::setTextStyle(&body, CommonUi::TextStyles::Body);
  QVERIFY2(!body.property(CommonUi::StyleProperties::Bold).toBool(),
           "Body leaves the weight alone");
  QVERIFY2(body.font().pixelSize() != CommonUi::themeFontPixelSize() - CommonUi::scalePx(2),
           "Body keeps the theme's own size instead of freezing one");
}

void ThemeTest::flatSurfaceClearsTheScrollAreaChrome() {
  QScrollArea area;
  area.setFrameShape(QFrame::StyledPanel);
  CommonUi::makeFlat(&area);
  // The chrome is one rule in the shared stylesheet, not a per-widget snippet.
  QVERIFY(CommonUi::styleVariant(&area) == CommonUi::StyleVariant::Flat);
  QVERIFY(area.styleSheet().isEmpty());
  QCOMPARE(area.frameShape(), QFrame::NoFrame);
  QVERIFY(!area.viewport()->autoFillBackground());
  QVERIFY(CommonUi::getApplicationStylesheet().isEmpty());

  QLabel label;
  CommonUi::makeFlat(&label);
  QVERIFY(CommonUi::styleVariant(&label) == CommonUi::StyleVariant::Flat);
}

void ThemeTest::themeConfigDiffListsOnlyChanges() {
  const CommonUi::ThemeConfig before = CommonUi::defaultThemeConfig();
  QVERIFY(CommonUi::diffThemeConfigs(before, before).isEmpty());

  CommonUi::ThemeConfig after = before;
  after.colors.insert(QStringLiteral("window"), QColor(QStringLiteral("#010203")));
  after.cornerRadiusPx = 8;
  after.tableRowHeightPx = 24;

  const QVector<CommonUi::ThemeConfigChange> changes =
      CommonUi::diffThemeConfigs(before, after);
  QCOMPARE(changes.size(), 3);

  QCOMPARE(changes.at(0).label, QStringLiteral("Window background"));
  QCOMPARE(changes.at(0).before, before.colors.value(QStringLiteral("window")).name());
  QCOMPARE(changes.at(0).after, QStringLiteral("#010203"));
  QVERIFY(changes.at(0).beforeColor.isValid());

  // Metrics render as readable values, not colours.
  QCOMPARE(changes.at(1).label, QStringLiteral("Corner radius"));
  QCOMPARE(changes.at(1).before, QStringLiteral("5 px"));
  QCOMPARE(changes.at(1).after, QStringLiteral("8 px"));
  QVERIFY(!changes.at(1).beforeColor.isValid());
  QCOMPARE(changes.at(2).label, QStringLiteral("Table row height"));
  QCOMPARE(changes.at(2).before, QStringLiteral("automatic"));
  QCOMPARE(changes.at(2).after, QStringLiteral("24 px"));
}

void ThemeTest::themeConfigJsonRoundTripsAndClamps() {
  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.colors.insert(QStringLiteral("surface"), QColor(QStringLiteral("#112233")));
  config.scoreColors = {{4.0, QColor(QStringLiteral("#abcdef"))},
                        {9.0, QColor(QStringLiteral("#123456"))}};
  config.baseFontPx = 15;
  config.hintIndentPx = 4;
  config.cornerRadiusPx = 8;
  config.controlHeightPx = 28;
  config.tableRowHeightPx = 21;
  config.codeFontPx = 14;

  const CommonUi::ThemeConfig roundTrip =
      CommonUi::themeConfigFromJson(CommonUi::themeConfigToJson(config));
  QVERIFY(CommonUi::diffThemeConfigs(config, roundTrip).isEmpty());

  QJsonObject untrusted{
      {QStringLiteral("colors"),
       QJsonObject{{QStringLiteral("surface"), QStringLiteral("#334455")},
                   {QStringLiteral("not-a-token"), QStringLiteral("#aabbcc")}}},
      {QStringLiteral("score_colors"),
       QJsonObject{{QStringLiteral("9.5"), QStringLiteral("#123456")},
                   {QStringLiteral("nan"), QStringLiteral("#abcdef")}}},
      {QStringLiteral("corner_radius_px"), 100},
  };
  const CommonUi::ThemeConfig parsed = CommonUi::themeConfigFromJson(untrusted);
  QCOMPARE(parsed.colors.value(QStringLiteral("surface")), QColor(QStringLiteral("#334455")));
  QVERIFY(!parsed.colors.contains(QStringLiteral("not-a-token")));
  QCOMPARE(parsed.scoreColors.size(), 1);
  QCOMPARE(parsed.cornerRadiusPx, 24);
}

void ThemeTest::themeConfigRoundTripsThroughFile() {
  QTemporaryDir configHome;
  QVERIFY(configHome.isValid());
  // The temporary root disappears with the guard, so put the developer's own
  // value back before the next slot (and on every QVERIFY early return).
  struct ScopedConfigHome {
    ScopedConfigHome(const QByteArray &path)
        : wasSet(qEnvironmentVariableIsSet("XDG_CONFIG_HOME")),
          previous(qgetenv("XDG_CONFIG_HOME")) {
      qputenv("XDG_CONFIG_HOME", path);
    }
    ~ScopedConfigHome() {
      if (wasSet) {
        qputenv("XDG_CONFIG_HOME", previous);
      } else {
        qunsetenv("XDG_CONFIG_HOME");
      }
    }
    bool wasSet;
    QByteArray previous;
  } scopedConfigHome(configHome.path().toUtf8());

  CommonUi::ThemeConfig saved = CommonUi::defaultThemeConfig();
  saved.colors.insert(QStringLiteral("surface"), QColor(QStringLiteral("#112233")));
  saved.scoreColors = {{4.0, QColor(QStringLiteral("#abcdef"))},
                       {9.0, QColor(QStringLiteral("#123456"))}};
  saved.baseFontPx = 15;
  saved.hintIndentPx = 4;
  QVERIFY(CommonUi::saveThemeConfig(saved));
  QVERIFY(CommonUi::themeConfigPath().startsWith(configHome.path()));

  saved.cornerRadiusPx = 8;
  saved.controlHeightPx = 28;
  saved.tableRowHeightPx = 21;
  saved.codeFontPx = 14;
  QVERIFY(CommonUi::saveThemeConfig(saved));

  const CommonUi::ThemeConfig loaded = CommonUi::loadThemeConfig();
  QCOMPARE(loaded.colors.value(QStringLiteral("surface")), QColor(QStringLiteral("#112233")));
  QCOMPARE(loaded.scoreColors, saved.scoreColors);
  QCOMPARE(loaded.baseFontPx, 15);
  QCOMPARE(loaded.hintIndentPx, 4);
  QCOMPARE(loaded.cornerRadiusPx, 8);
  QCOMPARE(loaded.controlHeightPx, 28);
  QCOMPARE(loaded.tableRowHeightPx, 21);
  QCOMPARE(loaded.codeFontPx, 14);

  // The per-app UI scale shares the same isolated config root.
  QCOMPARE(CommonUi::loadUiScalePercent(QStringLiteral("theme-test-app")), 100);
  const QString uiScalePath =
      CommonUi::uiScaleConfigPath(QStringLiteral("theme-test-app"));
  QVERIFY(QDir().mkpath(QFileInfo(uiScalePath).path()));
  QFile uiScaleFile(uiScalePath);
  QVERIFY(uiScaleFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
  uiScaleFile.write(QJsonDocument(QJsonObject{
      {QStringLiteral("ui_scale"), 100},
      {QStringLiteral("future_setting"), QJsonObject{{QStringLiteral("enabled"), true}}},
  }).toJson(QJsonDocument::Compact));
  uiScaleFile.close();
  QVERIFY(CommonUi::saveUiScalePercent(QStringLiteral("theme-test-app"), 150));
  QCOMPARE(CommonUi::loadUiScalePercent(QStringLiteral("theme-test-app")), 150);
  QVERIFY(CommonUi::saveUiScalePercent(QStringLiteral("theme-test-app"), 130));
  QCOMPARE(CommonUi::loadUiScalePercent(QStringLiteral("theme-test-app")), 130);
  QVERIFY(uiScaleFile.open(QIODevice::ReadOnly));
  const QJsonObject uiScaleState =
      QJsonDocument::fromJson(uiScaleFile.readAll()).object();
  uiScaleFile.close();
  QCOMPARE(uiScaleState.value(QStringLiteral("data_revision")).toInt(), 1);
  QCOMPARE(uiScaleState.value(QStringLiteral("future_setting")).toObject()
               .value(QStringLiteral("enabled")).toBool(), true);

  const QByteArray futureRevision = QJsonDocument(QJsonObject{
      {QStringLiteral("data_revision"), 2},
      {QStringLiteral("ui_scale"), 175},
      {QStringLiteral("future_setting"), QStringLiteral("keep")},
  }).toJson(QJsonDocument::Compact);
  QVERIFY(uiScaleFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(uiScaleFile.write(futureRevision),
           static_cast<qint64>(futureRevision.size()));
  uiScaleFile.close();
  QVERIFY(!CommonUi::saveUiScalePercent(QStringLiteral("theme-test-app"), 125));
  QVERIFY(uiScaleFile.open(QIODevice::ReadOnly));
  QCOMPARE(uiScaleFile.readAll(), futureRevision);
  uiScaleFile.close();
  QCOMPARE(CommonUi::loadUiScalePercent(QStringLiteral("theme-test-app")), 175);

  CommonUi::ThemeWatcher watcher;
  QVERIFY(watcher.start());
  QSignalSpy changed(&watcher, &CommonUi::ThemeWatcher::themeChanged);
  CommonUi::applyTheme(qApp);
  QWidget topLevelWidget;
  CommonUi::setThemedStyleSheet(&topLevelWidget, QStringLiteral("QWidget { color: @text; }"));
  saved.colors.insert(QStringLiteral("text"), QColor(QStringLiteral("#334455")));
  saved.colors.insert(QStringLiteral("surface"), QColor(QStringLiteral("#223344")));
  QVERIFY(CommonUi::saveThemeConfig(saved));
  QTRY_COMPARE_WITH_TIMEOUT(changed.count(), 1, 1500);
  QTRY_VERIFY(topLevelWidget.styleSheet().contains(QStringLiteral("#334455")));
  watcher.stop();
}

void ThemeTest::scoreColorIndexesConfiguredThresholds() {
  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  config.scoreColors = {
      {5.0, QColor(QStringLiteral("#111111"))},
      {8.0, QColor(QStringLiteral("#222222"))},
      {9.0, QColor(QStringLiteral("#333333"))},
      {10.0, QColor(QStringLiteral("#444444"))},
  };
  CommonUi::applyThemeConfig(config);

  QCOMPARE(CommonUi::scoreColor(0.0), CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface));
  QCOMPARE(CommonUi::scoreColor(-1.0), CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface));
  QCOMPARE(CommonUi::scoreColor(2.5), QColor(QStringLiteral("#111111")));
  QCOMPARE(CommonUi::scoreColor(5.0), QColor(QStringLiteral("#111111")));
  QCOMPARE(CommonUi::scoreColor(7.9), QColor(QStringLiteral("#111111")));
  QCOMPARE(CommonUi::scoreColor(8.0), QColor(QStringLiteral("#222222")));
  QCOMPARE(CommonUi::scoreColor(8.9), QColor(QStringLiteral("#222222")));
  QCOMPARE(CommonUi::scoreColor(9.0), QColor(QStringLiteral("#333333")));
  QCOMPARE(CommonUi::scoreColor(9.5), QColor(QStringLiteral("#333333")));
  QCOMPARE(CommonUi::scoreColor(10.0), QColor(QStringLiteral("#444444")));
  QCOMPARE(CommonUi::scoreColor(11.0), QColor(QStringLiteral("#444444")));

  // Arbitrary extra entries take effect dynamically.
  config.scoreColors.insert(9.5, QColor(QStringLiteral("#555555")));
  CommonUi::applyThemeConfig(config);
  QCOMPARE(CommonUi::scoreColor(9.4), QColor(QStringLiteral("#333333")));
  QCOMPARE(CommonUi::scoreColor(9.5), QColor(QStringLiteral("#555555")));

  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
}

void ThemeTest::scoreInkUsesExcellentInkAtNineAndAbove() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  const QColor excellentInk = CommonUi::themeColor(CommonUi::ColorRole::ScoreExcellentInk);
  QCOMPARE(CommonUi::scoreInkColor(9.0), excellentInk);
  QCOMPARE(CommonUi::scoreInkColor(9.5), excellentInk);
  QCOMPARE(CommonUi::scoreInkColor(8.9), CommonUi::contrastTextColor(CommonUi::scoreColor(8.9)));
}

void ThemeTest::badgeColoursFollowThemeOverrides() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  const CommonUi::TagStyle before = CommonUi::getTagStyle(QStringLiteral("badge-theme-test"));

  CommonUi::ThemeConfig config = CommonUi::defaultThemeConfig();
  const QString override = QStringLiteral("#123456");
  for (const char *token : {"success", "success-hover", "accent", "accent-text", "warning",
                            "warning-hover", "warning-border", "violet", "teal", "rose", "cyan",
                            "orange"}) {
    config.colors.insert(QString::fromLatin1(token), QColor(override));
  }
  config.scoreColors = {{5.0, QColor(QStringLiteral("#345678"))},
                        {9.0, QColor(QStringLiteral("#56789a"))}};
  CommonUi::applyThemeConfig(config);

  // Tag chips are rebuilt from the live theme rather than a cached palette.
  const CommonUi::TagStyle after = CommonUi::getTagStyle(QStringLiteral("badge-theme-test"));
  QVERIFY(after.bg != before.bg);
  QCOMPARE(after.border, QColor(override));

  // Score badges follow score_colors overrides.
  QCOMPARE(CommonUi::scoreColor(9.0), QColor(QStringLiteral("#56789a")));
  QCOMPARE(CommonUi::scoreColor(9.5), QColor(QStringLiteral("#56789a")));
  QCOMPARE(CommonUi::scoreColor(5.0), QColor(QStringLiteral("#345678")));

  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
}

// The reported bug: "anime", "action" and "adult" were drawn in the same chip
// colour, so similarly named tags could not be told apart at a glance.
void ThemeTest::tagColoursSeparateSimilarlyPrefixedTags() {
  const QStringList tags{QStringLiteral("anime"), QStringLiteral("action"),
                         QStringLiteral("adult")};
  for (int lhs = 0; lhs < tags.size(); ++lhs) {
    for (int rhs = lhs + 1; rhs < tags.size(); ++rhs) {
      const QColor left = CommonUi::getTagStyle(tags.at(lhs)).bg;
      const QColor right = CommonUi::getTagStyle(tags.at(rhs)).bg;
      QVERIFY2(left != right, qPrintable(tags.at(lhs) + QStringLiteral(" / ") + tags.at(rhs)));
    }
  }

  // The hash covers the whole word, not just its first letters: a family of
  // tags that only differ in their suffix must not collapse onto one colour.
  QSet<QRgb> colours;
  for (int index = 0; index < 40; ++index) {
    colours.insert(CommonUi::getTagStyle(QStringLiteral("anime-%1").arg(index)).bg.rgb());
  }
  QVERIFY2(colours.size() >= 10, qPrintable(QString::number(colours.size())));
}

// A palette of a handful of colours is what made tags hard to tell apart: every
// slot has to be reachable, otherwise the tags pile up on the same few colours.
void ThemeTest::tagPaletteUsesEverySlot() {
  QSet<QRgb> colours;
  for (int index = 0; index < 400; ++index) {
    colours.insert(CommonUi::getTagStyle(QStringLiteral("tag-%1").arg(index)).bg.rgb());
  }
  QCOMPARE(colours.size(), 16);
}

QTEST_MAIN(ThemeTest)
#include "theme_test.moc"
