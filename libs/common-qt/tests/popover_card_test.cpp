#include <common-qt/hover_popover.h>
#include <common-qt/popover_card.h>
#include <common-qt/tag_popup.h>
#include <common-qt/text_popover.h>
#include <common-qt/window_chrome.h>

#include <QGuiApplication>
#include <QLabel>
#include <QScreen>
#include <QVBoxLayout>
#include <QtTest>

class PopoverCardTest : public QObject {
  Q_OBJECT

private slots:
  void showBelowStaysOnScreenAndFlipsUp();
  void showAtClampsToScreen();
  void nullAnchorIsIgnored();
  void reusedHoverPopoverFitsChangedContent();
  void hoverPopoverPaintsItsOwnPanel();
  void hoverPopoverHidesWhenOwnerDeactivates();
  void hoverPopoverHidesWhenAnAncestorIsHidden();
  void replacingContentTwiceBeforeEventDeliveryKeepsOnlyTheLastWidget();
  void defaultPopoverHasAOnePixelOutline();
  void tagPopupUsesSharedPopoverBorder();
  void textPopoverLeavesItsTextBackgroundTransparent();
  void hoverPopoverNeverGetsWindowChrome();
};

// A popover's content is built parentless, so it is a top-level window for a
// moment. The app-wide chrome installer must not decorate it: once the content
// is parented it would carry the app's title bar inside the popover.
void PopoverCardTest::hoverPopoverNeverGetsWindowChrome() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::enableThemedApplicationWindowChrome(qApp);

  const auto expectNoChrome = [](QWidget *popover) {
    QVERIFY(popover->isWindow());
    QVERIFY(!popover->findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar")));
    QVERIFY(!popover->findChild<QWidget *>(QStringLiteral("commonUiClientWindowSurface")));
    QVERIFY(!popover->findChild<QWidget *>(QStringLiteral("commonUiClientTitleBarSpace")));
    QVERIFY(!popover->findChild<QWidget *>(QStringLiteral("commonUiClientResizeHandle")));
    const QImage image = popover->grab().toImage();
    QVERIFY(!image.isNull());
    // The frame's own hairline still paints: nothing sits above it.
    QCOMPARE(image.pixelColor(image.width() / 2, 0),
             CommonUi::themeColor(CommonUi::ColorRole::Border));
  };

  CommonUi::TextPopover text;
  text.showText(QStringLiteral("Window chrome must not reach a hover card."), QPoint(120, 120));
  QVERIFY(QTest::qWaitForWindowExposed(&text));
  QCoreApplication::processEvents();
  expectNoChrome(&text);

  CommonUi::PopoverCard card;
  auto *label = new QLabel(QStringLiteral("Last read: chapter 42"), &card);
  label->setGeometry(12, 10, 200, 20);
  card.resize(224, 40);
  card.show();
  QVERIFY(QTest::qWaitForWindowExposed(&card));
  QCoreApplication::processEvents();
  expectNoChrome(&card);
}

void PopoverCardTest::defaultPopoverHasAOnePixelOutline() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::PopoverCard card;
  card.resize(120, 70);
  card.show();
  QVERIFY(QTest::qWaitForWindowExposed(&card));
  const QImage image = card.grab().toImage();
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::Border);
  QCOMPARE(image.pixelColor(image.width() / 2, 0), border);
  QVERIFY(image.pixelColor(image.width() / 2, 1) != border);
  QCOMPARE(image.pixelColor(image.width() / 2, image.height() / 2),
           CommonUi::themeColor(CommonUi::ColorRole::Surface));
}

void PopoverCardTest::tagPopupUsesSharedPopoverBorder() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::TagPopupBox popup({QStringLiteral("ANIME")}, {}, nullptr, false,
                              QStringLiteral("Filter tags"));
  popup.show();
  QVERIFY(QTest::qWaitForWindowExposed(&popup));
  const QImage image = popup.grab().toImage();
  QCOMPARE(image.pixelColor(image.width() / 2, 0),
           CommonUi::themeColor(CommonUi::ColorRole::Border));
}

void PopoverCardTest::textPopoverLeavesItsTextBackgroundTransparent() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::TextPopover popup;
  popup.showText(QStringLiteral("Text on a transparent label background."), QPoint(100, 100));
  QCoreApplication::processEvents();
  auto *label = popup.findChild<QLabel *>();
  QVERIFY(label);
  QVERIFY(label->testAttribute(Qt::WA_TranslucentBackground));
  QVERIFY(!label->autoFillBackground());
}

void PopoverCardTest::showBelowStaysOnScreenAndFlipsUp() {
  QScreen *screen = QGuiApplication::primaryScreen();
  QVERIFY(screen);
  const QRect available = screen->availableGeometry();

  QWidget anchor;
  anchor.resize(100, 30);
  anchor.move(available.left() + 20, available.bottom() - 40);
  anchor.show();
  QVERIFY(QTest::qWaitForWindowExposed(&anchor));

  CommonUi::PopoverCard card;
  card.resize(200, 150);
  card.showBelow(&anchor);

  QVERIFY(card.isVisible());
  QVERIFY(available.contains(card.geometry()));
  // No room underneath an anchor at the screen bottom: the card opens above it.
  QVERIFY(card.geometry().bottom() < anchor.mapToGlobal(QPoint(0, 0)).y());
  card.close();
}

void PopoverCardTest::showAtClampsToScreen() {
  QScreen *screen = QGuiApplication::primaryScreen();
  QVERIFY(screen);
  const QRect available = screen->availableGeometry();

  CommonUi::PopoverCard card;
  card.resize(200, 150);
  card.showAt(QPoint(available.right(), available.bottom()));

  QVERIFY(card.isVisible());
  QVERIFY(available.contains(card.geometry()));
  card.close();
}

void PopoverCardTest::nullAnchorIsIgnored() {
  CommonUi::PopoverCard card;
  card.showBelow(nullptr);
  QVERIFY(!card.isVisible());
}

void PopoverCardTest::reusedHoverPopoverFitsChangedContent() {
  CommonUi::HoverPopover popup;
  auto *content = new QWidget;
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(10, 8, 10, 8);
  layout->setSpacing(3);
  auto *heading = new QLabel(QStringLiteral("In playlists:"), content);
  layout->addWidget(heading);
  auto *label = new QLabel(content);
  layout->addWidget(label);
  popup.setContentWidget(content);

  const QString fiveLines = QStringLiteral("First\nSecond\nThird\nFourth\nFifth");
  for (const QString &text : {fiveLines, QStringLiteral("First"), fiveLines}) {
    popup.hide();
    // Like the delay between hovers, let Qt finish hiding the previous popup.
    QCoreApplication::processEvents();
    label->setText(text);
    popup.showAt(QPoint(100, 100));
    const int expectedHeight = layout->contentsMargins().top() + heading->sizeHint().height() +
                               layout->spacing() + label->sizeHint().height() +
                               layout->contentsMargins().bottom();
    QCOMPARE(popup.height(), expectedHeight);
    QCoreApplication::processEvents();
  }
}

void PopoverCardTest::hoverPopoverPaintsItsOwnPanel() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::HoverPopover popup;
  auto *label = new QLabel(QStringLiteral("Hover help"));
  label->setMargin(12);
  popup.setContentWidget(label);
  popup.showAt(QPoint(100, 100));
  QVERIFY(QTest::qWaitForWindowExposed(&popup));

  const QImage image = popup.grab().toImage();
  QCOMPARE(image.pixelColor(image.width() / 2, 0),
           CommonUi::themeColor(CommonUi::ColorRole::Border));
  QCOMPARE(image.pixelColor(8, image.height() / 2),
           CommonUi::themeColor(CommonUi::ColorRole::Surface));
  QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
}

void PopoverCardTest::hoverPopoverHidesWhenOwnerDeactivates() {
  QWidget owner;
  owner.show();
  QVERIFY(QTest::qWaitForWindowExposed(&owner));
  CommonUi::HoverPopover popup(&owner);
  popup.setContentWidget(new QLabel(QStringLiteral("Hover help")));
  popup.showAt(owner.mapToGlobal(owner.rect().center()));
  QVERIFY(popup.isVisible());

  QEvent deactivate(QEvent::WindowDeactivate);
  QCoreApplication::sendEvent(&owner, &deactivate);
  QVERIFY(!popup.isVisible());

  popup.showAt(owner.mapToGlobal(owner.rect().center()));
  QVERIFY(popup.isVisible());
  popup.hideAfter(0);
  QTRY_VERIFY(!popup.isVisible());
}

void PopoverCardTest::hoverPopoverHidesWhenAnAncestorIsHidden() {
  QWidget owner;
  QWidget ancestor(&owner);
  QWidget parent(&ancestor);
  owner.show();
  QVERIFY(QTest::qWaitForWindowExposed(&owner));
  CommonUi::HoverPopover popup(&parent);
  popup.setContentWidget(new QLabel(QStringLiteral("Hover help")));
  popup.showAt(parent.mapToGlobal(parent.rect().center()));
  QVERIFY(popup.isVisible());

  ancestor.hide();
  QVERIFY(!popup.isVisible());
}

void PopoverCardTest::replacingContentTwiceBeforeEventDeliveryKeepsOnlyTheLastWidget() {
  CommonUi::HoverPopover popup;
  popup.setContentWidget(new QLabel(QStringLiteral("First")));
  popup.setContentWidget(new QLabel(QStringLiteral("Second")));
  auto *last = new QLabel(QStringLiteral("Third"));
  popup.setContentWidget(last);
  popup.showAt(QPoint(100, 100));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

  QCOMPARE(popup.findChildren<QLabel *>(), QList<QLabel *>{last});
  QVERIFY(last->isVisible());
}

QTEST_MAIN(PopoverCardTest)
#include "popover_card_test.moc"
