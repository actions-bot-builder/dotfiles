#include <common-qt/tab_widget.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QTabBar>
#include <QStyleOptionTab>
#include <QToolButton>
#include <QtTest>

class TabWidgetTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void activeTabBorderJoinsThePaneFrame();
  void activeTabBorderAndPaneFrameShareTheBorderColour();
  void activeTabBorderReachesThePaneWhenTheBarIsTaller();
  void paneFrameHasRoundedOnePixelCorners();
  void firstTabBorderJoinsThePaneLeftEdge();
  void inactiveTabBottomDoesNotDoubleThePaneFrame();
  void tabAffordancesAreOptIn();
  void closeButtonsSitInsideTheTab();
  void addButtonFollowsLastTabAndIsCentered();
  void tabsUseTheSharedTabLook();
  void tabBarNeverTakesFocus();
  void arrowKeysStillSwitchTabs();
  void longTabTitlesUseTheCappedWidth();
  void longTitlesAndOverflow();
};

class InspectableTabBar : public CommonUi::TabBar {
public:
  using CommonUi::TabBar::initStyleOption;
  using CommonUi::TabBar::tabSizeHint;
};

void TabWidgetTest::longTabTitlesUseTheCappedWidth() {
  InspectableTabBar bar;
  bar.setCloseButtonsVisible(true);
  const QString longTitle =
      QStringLiteral("/home/user/projects/a/repository/with/a/very/long/path");
  bar.addTab(longTitle);
  bar.addTab(longTitle.left(21) + QChar(0x2026));

  QCOMPARE(bar.tabSizeHint(0).width(), bar.tabSizeHint(1).width());
}

void TabWidgetTest::longTitlesAndOverflow() {
  InspectableTabBar bar;
  bar.setAddTabButtonVisible(true);
  for (int i = 0; i < 12; ++i) {
    bar.addTab(QStringLiteral("A very long tab title %1").arg(i));
  }
  bar.resize(260, 32);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));
  QStyleOptionTab option;
  bar.initStyleOption(&option, 0);
  QCOMPARE(option.text, QStringLiteral("A very long tab title…"));
  QVERIFY(bar.tabText(0).size() > 21);
  QCOMPARE(bar.addButton()->size(), QSize(18, 18));
  QCOMPARE(bar.addButton()->iconSize(), QSize(10, 10));
  const auto arrows = bar.findChildren<QToolButton *>();
  int visibleArrows = 0;
  for (const auto *button : arrows) {
    if (button != bar.addButton() && button->isVisible()) {
      ++visibleArrows;
    }
  }
  QCOMPARE(visibleArrows, 2);
  QToolButton *next = nullptr;
  for (auto *button : arrows) {
    if (button != bar.addButton() && button->isVisible() && button->isEnabled()) {
      next = button;
    }
  }
  QVERIFY(next);
  const int before = bar.tabRect(0).left();
  QTest::mouseClick(next, Qt::LeftButton);
  QTRY_VERIFY(bar.tabRect(0).left() < before);
}

void TabWidgetTest::initTestCase() {
  // The tabs are painted by the shared style now (the `pane` tab variant), so
  // the test has to run with it installed at the default scale.
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
  CommonUi::applyTheme(qApp);
}

void TabWidgetTest::activeTabBorderJoinsThePaneFrame() {
  CommonUi::TabWidget tabs;
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.addTab(new QLabel(QStringLiteral("Two")), QStringLiteral("Second"));
  tabs.resize(420, 200);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  QTabBar *bar = tabs.tabBar();
  const QPoint offset = bar->mapTo(&tabs, QPoint(0, 0));
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::PaneTabBorder);

  for (int index = 0; index < bar->count(); ++index) {
    tabs.setCurrentIndex(index);
    QApplication::processEvents();

    const QImage image = tabs.grab().toImage();
    const QRect tab = bar->tabRect(index);
    const int connectorX = offset.x() + tab.right() - 4;
    const int paneRow = offset.y() + tab.bottom();

    QCOMPARE(QColor(image.pixel(connectorX, paneRow - 1)), border);
    QCOMPARE(QColor(image.pixel(connectorX, paneRow)), border);
    QCOMPARE(QColor(image.pixel(offset.x() + tab.right(), paneRow)), border);
  }
}

void TabWidgetTest::activeTabBorderAndPaneFrameShareTheBorderColour() {
  // The tab's outline and the pane frame use the same quiet border where they meet,
  // so they have to be drawn at the same exact pixels and colour. An
  // antialiased 1px stroke on a half-pixel boundary lands at half intensity and
  // leaves the join looking like two unconnected lines.
  CommonUi::TabWidget tabs;
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.resize(420, 200);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  CommonUi::TabBar *bar = tabs.tabBar();
  const QImage image = tabs.grab().toImage();
  const QPoint offset = bar->mapTo(&tabs, QPoint(0, 0));
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::PaneTabBorder);
  const QRect tab = bar->tabRect(0);
  const int midRow = offset.y() + tab.center().y();

  // The tab paints its right border inside tabRect, a few pixels before the
  // right edge (the stylesheet's tab margin): find that exact column.
  int borderColumn = -1;
  for (int x = tab.right() - 8; x <= tab.right(); ++x) {
    if (QColor(image.pixel(offset.x() + x, midRow)) == border) {
      borderColumn = x;
    }
  }
  QVERIFY2(borderColumn >= 0, "the selected tab's right border was not found");

  // The pane frame's top edge is the bar's last row; both the vertical border
  // and the horizontal frame line must read as the same opaque border shade.
  const int paneRow = offset.y() + bar->height() - 1;
  QCOMPARE(QColor(image.pixel(offset.x() + borderColumn, paneRow)), border);
  QCOMPARE(QColor(image.pixel(offset.x() + borderColumn + 2, paneRow)), border);
  QCOMPARE(QColor(image.pixel(image.width() / 2, paneRow)), border);
}

void TabWidgetTest::activeTabBorderReachesThePaneWhenTheBarIsTaller() {
  // A taller strip leaves empty rows below the tabs; the selected tab's right
  // border has to continue through them and meet the pane frame.
  CommonUi::TabWidget tabs;
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.addTab(new QLabel(QStringLiteral("Two")), QStringLiteral("Second"));
  tabs.tabBar()->setMinimumHeight(46);
  tabs.resize(420, 220);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  QTabBar *bar = tabs.tabBar();
  const QRect tab = bar->tabRect(0);
  QVERIFY(bar->height() > tab.bottom() + 1);

  const QImage image = tabs.grab().toImage();
  const QPoint offset = bar->mapTo(&tabs, QPoint(0, 0));
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::PaneTabBorder);
  const int right = offset.x() + tab.right() - 4;

  for (int y = tab.bottom(); y < offset.y() + bar->height(); ++y) {
    QCOMPARE(QColor(image.pixel(right, y)), border);
  }
}

void TabWidgetTest::paneFrameHasRoundedOnePixelCorners() {
  CommonUi::TabWidget tabs;
  tabs.addTab(new QWidget, QStringLiteral("First"));
  tabs.addTab(new QWidget, QStringLiteral("Second"));
  tabs.resize(320, 180);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  constexpr int kRadius = 4;
  const QImage image = tabs.grab().toImage();
  const int right = image.width() - 1;
  const int bottom = image.height() - 1;
  const int paneTop = tabs.tabBar()->geometry().bottom();
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::PaneTabBorder);
  const QColor windowBackground =
      CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
  const auto isAntialiasedEdge = [&](const QImage &rendered, int x, int y) {
    const QColor pixel(rendered.pixel(x, y));
    return pixel != windowBackground && pixel != border;
  };

  // The arc supplies the tangent pixels, while the extreme corner pixels stay
  // clear; this catches both square joins and missing corner strokes.
  QVERIFY(isAntialiasedEdge(image, 0, bottom - kRadius));
  QVERIFY(isAntialiasedEdge(image, kRadius, bottom));
  QCOMPARE(QColor(image.pixel(0, bottom - kRadius - 1)), border);
  QCOMPARE(QColor(image.pixel(kRadius + 1, bottom)), border);
  QVERIFY(QColor(image.pixel(0, bottom)) != border);
  QVERIFY(isAntialiasedEdge(image, right, bottom - kRadius));
  QVERIFY(isAntialiasedEdge(image, right - kRadius, bottom));
  QVERIFY(QColor(image.pixel(right, bottom)) != border);
  QCOMPARE(QColor(image.pixel(right - kRadius, paneTop)), border);
  QVERIFY(isAntialiasedEdge(image, right, paneTop + kRadius));
  QVERIFY(QColor(image.pixel(right, paneTop)) != border);

  // Straight panel edges occupy one pixel row or column.
  const int sideY = paneTop + kRadius + 8;
  QCOMPARE(QColor(image.pixel(0, sideY)), border);
  QVERIFY(QColor(image.pixel(1, sideY)) != border);
  QCOMPARE(QColor(image.pixel(right, sideY)), border);
  QVERIFY(QColor(image.pixel(right - 1, sideY)) != border);
  QCOMPARE(QColor(image.pixel(image.width() / 2, bottom)), border);
  QVERIFY(QColor(image.pixel(image.width() / 2, bottom - 1)) != border);

  // When the selected tab is not first, the top-left panel corner rounds too.
  tabs.setCurrentIndex(1);
  QApplication::processEvents();
  const QImage secondTabImage = tabs.grab().toImage();
  QVERIFY(QColor(secondTabImage.pixel(kRadius, paneTop)) == border);
  QVERIFY(isAntialiasedEdge(secondTabImage, 0, paneTop + kRadius));
  QCOMPARE(QColor(secondTabImage.pixel(0, paneTop)), border);
}

void TabWidgetTest::firstTabBorderJoinsThePaneLeftEdge() {
  CommonUi::TabWidget tabs;
  tabs.addTab(new QWidget, QStringLiteral("First"));
  tabs.addTab(new QWidget, QStringLiteral("Second"));
  tabs.tabBar()->setMinimumHeight(46);
  tabs.resize(320, 180);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  const QImage image = tabs.grab().toImage();
  const QTabBar *bar = tabs.tabBar();
  const QRect firstTab = bar->tabRect(0);
  const QPoint offset = bar->mapTo(&tabs, QPoint(0, 0));
  const int paneRow = offset.y() + bar->height() - 1;
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::PaneTabBorder);

  QVERIFY(bar->height() > firstTab.bottom() + 1);
  for (int y = offset.y() + firstTab.bottom() - 1; y <= paneRow; ++y) {
    QCOMPARE(QColor(image.pixel(offset.x(), y)), border);
  }
}

void TabWidgetTest::inactiveTabBottomDoesNotDoubleThePaneFrame() {
  CommonUi::TabWidget tabs;
  tabs.addTab(new QWidget, QStringLiteral("First"));
  tabs.addTab(new QWidget, QStringLiteral("Inactive"));
  tabs.resize(360, 180);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  const QImage image = tabs.grab().toImage();
  const QTabBar *bar = tabs.tabBar();
  const QRect inactiveTab = bar->tabRect(1);
  const QPoint offset = bar->mapTo(&tabs, QPoint(0, 0));
  const int sampleX = offset.x() + inactiveTab.left() + 8;
  const int paneRow = offset.y() + bar->height() - 1;

  // The pane line replaces the inactive tab's bottom edge at that row; the
  // tab fill above it and pane fill below it remain single unlined pixels.
  QCOMPARE(QColor(image.pixel(sampleX, paneRow)),
           CommonUi::themeColor(CommonUi::ColorRole::PaneTabBorder));
  QCOMPARE(QColor(image.pixel(sampleX, paneRow - 1)),
           CommonUi::themeColor(CommonUi::ColorRole::Surface));
  QCOMPARE(QColor(image.pixel(sampleX, paneRow + 1)),
           CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
}

void TabWidgetTest::tabAffordancesAreOptIn() {
  CommonUi::TabWidget tabs;
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.resize(420, 200);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  QVERIFY(!tabs.closeButtonsVisible());
  QVERIFY(!tabs.addTabButtonVisible());
  // Neither affordance is there until a consumer asks for it.
  QVERIFY(!tabs.tabBar()->tabButton(0, QTabBar::RightSide));
  QVERIFY(tabs.tabBar()->addButton());
  QVERIFY(!tabs.tabBar()->addButton()->isVisible());
  QVERIFY(!tabs.newTabButtonRect().isValid());
}

void TabWidgetTest::closeButtonsSitInsideTheTab() {
  CommonUi::TabWidget tabs;
  tabs.setCloseButtonsVisible(true);
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.resize(420, 200);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  CommonUi::TabBar *bar = tabs.tabBar();
  QVERIFY(tabs.closeButtonsVisible());
  QWidget *container = bar->tabButton(0, QTabBar::RightSide);
  QVERIFY(container);
  auto *close = container->findChild<QToolButton *>(QStringLiteral("tabCloseButton"));
  QVERIFY(close);
  QCOMPARE(close->toolButtonStyle(), Qt::ToolButtonIconOnly);
  const QImage closeImage = close->grab().toImage();
  int glyphPixels = 0;
  const QColor background = closeImage.pixelColor(0, 0);
  for (int y = 0; y < closeImage.height(); ++y) {
    for (int x = 0; x < closeImage.width(); ++x) {
      if (closeImage.pixelColor(x, y) != background) {
        ++glyphPixels;
      }
    }
  }
  QVERIFY2(glyphPixels > 3, "the close glyph should be painted in its button");

  // The glyph keeps a margin from the tab's right border instead of looking
  // clipped against the corner.
  const QRect tab = bar->tabRect(0);
  const QRect glyph(container->mapTo(bar, close->pos()), close->size());
  QVERIFY(container->geometry().right() < tab.right());
  QVERIFY(tab.right() - glyph.right() >= 4);
  // And the tab reserves the slot: the label still fits without eliding.
  QVERIFY(tab.width() >= bar->fontMetrics().horizontalAdvance(QStringLiteral("First")) + 40);

  QSignalSpy closeSpy(&tabs, &QTabWidget::tabCloseRequested);
  QTest::mouseClick(close, Qt::LeftButton);
  QCOMPARE(closeSpy.count(), 1);
  QCOMPARE(closeSpy.first().at(0).toInt(), 0);

  // A tab added later gets its own button without a second opt-in.
  tabs.addTab(new QLabel(QStringLiteral("Two")), QStringLiteral("Second"));
  QApplication::processEvents();
  QVERIFY(bar->tabButton(1, QTabBar::RightSide));

  // Turning the buttons off again leaves plain tabs.
  tabs.setCloseButtonsVisible(false);
  QApplication::processEvents();
  QVERIFY(!bar->tabButton(0, QTabBar::RightSide));
  QVERIFY(!bar->tabButton(1, QTabBar::RightSide));
}

void TabWidgetTest::addButtonFollowsLastTabAndIsCentered() {
  CommonUi::TabWidget tabs;
  tabs.setAddTabButtonVisible(true);
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.addTab(new QLabel(QStringLiteral("Two")), QStringLiteral("Second"));
  tabs.resize(420, 200);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  CommonUi::TabBar *bar = tabs.tabBar();
  QToolButton *add = bar->addButton();
  QVERIFY(add);
  QVERIFY(add->isVisible());
  QVERIFY(!add->icon().isNull());

  // The "+" follows the last tab rather than sitting at the window's far right.
  const QRect addRect = bar->addTabButtonRect();
  QVERIFY(addRect.isValid());
  QVERIFY(bar->rect().contains(addRect));
  QVERIFY(addRect.left() > bar->tabRect(1).right());
  QVERIFY(addRect.left() - bar->tabRect(1).right() <= 8);
  QCOMPARE(tabs.newTabButtonRect().size(), addRect.size());

  // The system plus glyph is drawn centered in the button: compare a render
  // with and without the icon and check where the changed pixels sit.
  const QIcon icon = add->icon();
  const QImage withIcon = add->grab().toImage();
  add->setIcon(QIcon());
  const QImage withoutIcon = add->grab().toImage();
  add->setIcon(icon);

  QRect iconBox;
  for (int y = 0; y < withIcon.height(); ++y) {
    for (int x = 0; x < withIcon.width(); ++x) {
      if (withIcon.pixel(x, y) != withoutIcon.pixel(x, y)) {
        iconBox = iconBox.isNull() ? QRect(x, y, 1, 1) : iconBox.united(QRect(x, y, 1, 1));
      }
    }
  }
  QVERIFY(iconBox.isValid());
  const QRect buttonRect(QPoint(0, 0), add->size());
  QVERIFY2(qAbs(iconBox.center().x() - buttonRect.center().x()) <= 1,
           qPrintable(QStringLiteral("plus icon is not horizontally centered: %1 vs %2")
                          .arg(iconBox.center().x())
                          .arg(buttonRect.center().x())));
  QVERIFY2(qAbs(iconBox.center().y() - buttonRect.center().y()) <= 1,
           qPrintable(QStringLiteral("plus icon is not vertically centered: %1 vs %2")
                          .arg(iconBox.center().y())
                          .arg(buttonRect.center().y())));

  QSignalSpy addSpy(&tabs, &CommonUi::TabWidget::addTabRequested);
  QTest::mouseClick(add, Qt::LeftButton);
  QCOMPARE(addSpy.count(), 1);

  // Adding a tab moves the "+" past it.
  tabs.addTab(new QLabel(QStringLiteral("Three")), QStringLiteral("Third"));
  QApplication::processEvents();
  QVERIFY(bar->addTabButtonRect().left() > bar->tabRect(2).right());
}

void TabWidgetTest::tabBarNeverTakesFocus() {
  // The native style underlines the focused tab's title; the shared bar stays
  // out of the focus chain so no app shows that.
  CommonUi::TabWidget tabs;
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.resize(420, 200);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QCOMPARE(tabs.tabBar()->focusPolicy(), Qt::NoFocus);
  tabs.setFocus();
  QApplication::processEvents();
  QVERIFY(!tabs.tabBar()->hasFocus());
}

void TabWidgetTest::arrowKeysStillSwitchTabs() {
  // Taking the bar out of the focus chain must not cost keyboard tab switching:
  // with the widget focused, Left/Right walk the tabs and wrap at either end.
  CommonUi::TabWidget tabs;
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.addTab(new QLabel(QStringLiteral("Two")), QStringLiteral("Second"));
  tabs.addTab(new QLabel(QStringLiteral("Three")), QStringLiteral("Third"));
  tabs.resize(420, 200);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  tabs.activateWindow();
  tabs.setFocus();
  QTRY_VERIFY(tabs.hasFocus());
  QCOMPARE(tabs.currentIndex(), 0);

  QTest::keyClick(&tabs, Qt::Key_Right);
  QCOMPARE(tabs.currentIndex(), 1);
  QTest::keyClick(&tabs, Qt::Key_Left);
  QCOMPARE(tabs.currentIndex(), 0);
  QTest::keyClick(&tabs, Qt::Key_Left);
  QCOMPARE(tabs.currentIndex(), 2);
  QTest::keyClick(&tabs, Qt::Key_Right);
  QCOMPARE(tabs.currentIndex(), 0);
}

void TabWidgetTest::tabsUseTheSharedTabLook() {
  CommonUi::TabWidget tabs;
  tabs.addTab(new QLabel(QStringLiteral("One")), QStringLiteral("First"));
  tabs.addTab(new QLabel(QStringLiteral("Two")), QStringLiteral("Second"));
  tabs.setCurrentIndex(0);
  tabs.resize(420, 200);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  QApplication::processEvents();

  const QImage image = tabs.grab().toImage();
  const QPoint offset = tabs.tabBar()->mapTo(&tabs, QPoint(0, 0));
  const QRect selected = tabs.tabBar()->tabRect(0);
  const QRect unselected = tabs.tabBar()->tabRect(1);
  // Sample inside the tab's horizontal padding, so no label pixel interferes.
  const auto tabColor = [&](const QRect &tab) {
    return QColor(image.pixel(offset.x() + tab.left() + 6, offset.y() + tab.center().y()));
  };

  QCOMPARE(tabColor(selected), CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
  QCOMPARE(tabColor(unselected), CommonUi::themeColor(CommonUi::ColorRole::Surface));

  const QColor selectedTop = QColor(image.pixel(
      offset.x() + selected.center().x(), offset.y() + selected.top() + 1));
  QCOMPARE(selectedTop, CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
  QVERIFY(selectedTop != CommonUi::themeColor(CommonUi::ColorRole::Accent));
}

QTEST_MAIN(TabWidgetTest)
#include "tab_widget_test.moc"
