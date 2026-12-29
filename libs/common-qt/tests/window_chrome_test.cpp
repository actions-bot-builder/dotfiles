// The client-drawn frame's resize borders. A window's content fills it edge to
// edge, so these borders are the only place the pointer can start a resize
// outside the title bar: a title bar alone cannot offer the side and bottom
// edges.
#include <common-qt/design_tokens.h>
#include <common-qt/overlay_panel.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>
#include <common-qt/window_chrome.h>

#include <QApplication>
#include <QCursor>
#include <QDialog>
#include <QEvent>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest>

namespace {

const QString kResizeHandle = QStringLiteral("commonUiClientResizeHandle");

QMouseEvent mouseEvent(QEvent::Type type, QWidget *target, const QPoint &position,
                       Qt::MouseButton button, Qt::MouseButtons buttons) {
  return QMouseEvent(type, QPointF(position), QPointF(target->mapToGlobal(position)), button,
                     buttons, Qt::NoModifier);
}

/// Counts the presses a content widget receives, so a border press can prove it
/// never reached the content underneath.
class PressCounter final : public QObject {
public:
  int presses = 0;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    Q_UNUSED(watched);
    if (event->type() == QEvent::MouseButtonPress) {
      ++presses;
    }
    return false;
  }
};

struct BorderCase {
  QPoint point;
  Qt::CursorShape cursor;
  const char *description;
};

QList<BorderCase> borderCases(QWidget *window) {
  const int right = window->width() - 3;
  const int bottom = window->height() - 3;
  const int middleX = window->width() / 2;
  const int middleY = window->height() / 2;
  return {
      {QPoint(2, middleY), Qt::SizeHorCursor, "left"},
      {QPoint(right, middleY), Qt::SizeHorCursor, "right"},
      {QPoint(middleX, 2), Qt::SizeVerCursor, "top"},
      {QPoint(middleX, bottom), Qt::SizeVerCursor, "bottom"},
      {QPoint(2, 2), Qt::SizeFDiagCursor, "top-left corner"},
      {QPoint(right, bottom), Qt::SizeFDiagCursor, "bottom-right corner"},
      {QPoint(right, 2), Qt::SizeBDiagCursor, "top-right corner"},
      {QPoint(2, bottom), Qt::SizeBDiagCursor, "bottom-left corner"},
  };
}

/// Every probe hits the strip that owns its border, and that strip reports the
/// cursor the edge deserves.
void verifyBorders(QWidget *window, const char *kind) {
  const QList<BorderCase> cases = borderCases(window);
  for (const BorderCase &border : cases) {
    QWidget *hit = window->childAt(border.point);
    QVERIFY2(hit, qPrintable(QStringLiteral("%1 window: nothing under %2,%3")
                                 .arg(QString::fromLatin1(kind))
                                 .arg(border.point.x())
                                 .arg(border.point.y())));
    QVERIFY2(hit->objectName() == kResizeHandle,
             qPrintable(QStringLiteral("%1 window: the %2 border belongs to %3, not to the frame")
                            .arg(QString::fromLatin1(kind), QString::fromLatin1(border.description),
                                 hit->metaObject()->className())));
    QCOMPARE(hit->parentWidget(), window);

    const QPoint local = hit->mapFrom(window, border.point);
    QMouseEvent move = mouseEvent(QEvent::MouseMove, hit, local, Qt::NoButton, Qt::NoButton);
    QCoreApplication::sendEvent(hit, &move);
    QVERIFY2(hit->cursor().shape() == border.cursor,
             qPrintable(QStringLiteral("%1 window: the %2 border shows cursor %3, expected %4")
                            .arg(QString::fromLatin1(kind), QString::fromLatin1(border.description))
                            .arg(int(hit->cursor().shape()))
                            .arg(int(border.cursor))));
  }
}

} // namespace

class WindowChromeTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QLocale::setDefault(QLocale::c());
    CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
    CommonUi::setUiScaleFactor(1.0);
    CommonUi::installProxyStyle(qApp);
    CommonUi::enableThemedApplicationWindowChrome(qApp);
  }

  /// Development builds append the marker to the chrome title only; the
  /// widget's own windowTitle() keeps its plain app-visible value.
  void formatDevWindowTitleAddsSuffixOnlyForDevelopmentBuilds() {
    QCOMPARE(CommonUi::formatDevWindowTitle(QStringLiteral("MyMedia"), false),
             QStringLiteral("MyMedia"));
    QCOMPARE(CommonUi::formatDevWindowTitle(QStringLiteral("MyMedia"), true),
             QStringLiteral("MyMedia (DEVELOPMENT)"));
    QCOMPARE(CommonUi::formatDevWindowTitle(QString(), true), QString());
    QCOMPARE(CommonUi::formatDevWindowTitle(QStringLiteral("MyMedia (DEVELOPMENT)"), true),
             QStringLiteral("MyMedia (DEVELOPMENT)"));
    QCOMPARE(CommonUi::developmentWindowTitle(QStringLiteral("MyMedia")),
             CommonUi::isDevelopmentBuild() ? QStringLiteral("MyMedia (DEVELOPMENT)")
                                            : QStringLiteral("MyMedia"));
  }

  /// A QMainWindow's central widget spans the whole window, which is why the
  /// left border (and every other one) used to be unreachable: only the title
  /// bar's top strip could start a resize. Follows a resize, too.
  void mainWindowBordersResize() {
    QMainWindow window;
    window.setWindowTitle(QStringLiteral("Frame"));
    window.resize(420, 300);
    auto *content = new QWidget(&window);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new QLabel(QStringLiteral("content"), content));
    window.setCentralWidget(content);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();

    // The frame floats inside the window by the margin its shadow is cast
    // into, so the content is inset with it.
    const int frameMargin = window.centralWidget()->geometry().left();
    QVERIFY(frameMargin > 0);
    QCOMPARE(window.centralWidget()->geometry().width(), window.width() - 2 * frameMargin);
    verifyBorders(&window, "main window");

    // The title bar's middle is the drag area, not a border: it keeps the plain
    // cursor and leaves every edge to the strips above it.
    QWidget *titleBar = window.findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
    QVERIFY(titleBar);
    QCOMPARE(titleBar->objectName(), QStringLiteral("commonUiClientTitleBar"));
    const QPoint barPosition = titleBar->geometry().center();
    QMouseEvent barMove = mouseEvent(QEvent::MouseMove, titleBar,
                                     titleBar->mapFrom(&window, barPosition), Qt::NoButton,
                                     Qt::NoButton);
    QCoreApplication::sendEvent(titleBar, &barMove);
    QCOMPARE(titleBar->cursor().shape(), Qt::ArrowCursor);

    window.resize(500, 360);
    QApplication::processEvents();
    verifyBorders(&window, "resized main window");
  }

  /// Close is the frame's destructive control: under the pointer its cell
  /// fills with the danger accent and the mark turns white, unlike the
  /// selection highlight and cream ink its neighbours keep.
  void closeButtonHoverUsesDangerAccent() {
    QMainWindow window;
    window.resize(420, 300);
    window.setCentralWidget(new QWidget(&window));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();

    QWidget *titleBar = window.findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
    QVERIFY(titleBar);
    QToolButton *close = nullptr;
    const QList<QToolButton *> buttons = titleBar->findChildren<QToolButton *>();
    for (QToolButton *button : buttons) {
      if (button->accessibleName() == QStringLiteral("Close")) {
        close = button;
      }
    }
    QVERIFY(close);

    QCursor::setPos(close->mapToGlobal(close->rect().center()));
    QEvent enter(QEvent::Enter);
    QCoreApplication::sendEvent(close, &enter);
    QApplication::processEvents();

    const QImage image = window.grab().toImage();
    const QPoint cell = close->mapTo(&window, QPoint(0, 0));
    // The fill covers the whole cell, padding included; the point sits on the
    // cross itself, three pixels left and up from the mark's centre.
    QCOMPARE(image.pixelColor(cell + QPoint(0, close->height() / 2)),
             CommonUi::themeColor(CommonUi::ColorRole::Error));
    QCOMPARE(image.pixelColor(cell + QPoint(close->width() / 2 - 3, close->height() / 2 - 3)),
             QColor(Qt::white));
  }

  /// A menu widget moves the title bar into a host inside the window; the
  /// borders must still be the topmost widget along the frame.
  void menuBarWindowBordersResize() {
    QMainWindow window;
    window.resize(420, 300);
    window.menuBar()->setNativeMenuBar(false);
    window.menuBar()->addAction(QStringLiteral("File"));
    window.setCentralWidget(new QWidget(&window));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();

    QVERIFY(window.findChild<QWidget *>(QStringLiteral("commonUiClientChromeHost")));
    verifyBorders(&window, "main window with a menu bar");
  }

  /// The border owns the press: it starts the resize instead of selecting the
  /// row or focusing the field it edges.
  void borderPressDoesNotReachTheContent() {
    QMainWindow window;
    window.resize(420, 300);
    auto *content = new QWidget(&window);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *label = new QLabel(QStringLiteral("content"), content);
    layout->addWidget(label);
    window.setCentralWidget(content);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();

    PressCounter counter;
    label->installEventFilter(&counter);

    QWidget *leftBorder = window.childAt(QPoint(2, window.height() / 2));
    QVERIFY(leftBorder);
    QCOMPARE(leftBorder->objectName(), kResizeHandle);
    QMouseEvent press = mouseEvent(QEvent::MouseButtonPress, leftBorder,
                                   leftBorder->mapFrom(&window,
                                                       QPoint(2, window.height() / 2)),
                                   Qt::LeftButton, Qt::LeftButton);
    QCoreApplication::sendEvent(leftBorder, &press);
    QVERIFY2(press.isAccepted(), "the frame dropped the press it owns");
    QCOMPARE(counter.presses, 0);

    // The content keeps its own presses away from the border.
    QWidget *body = window.childAt(QPoint(window.width() / 2, window.height() / 2));
    QVERIFY(body);
    QVERIFY(body->objectName() != kResizeHandle);
    QMouseEvent contentPress =
        mouseEvent(QEvent::MouseButtonPress, body,
                   body->mapFrom(&window, QPoint(window.width() / 2, window.height() / 2)),
                   Qt::LeftButton, Qt::LeftButton);
    QCoreApplication::sendEvent(body, &contentPress);
    QCOMPARE(counter.presses, 1);
  }

  /// Dialogs take the other chrome path (the bar is reserved in the window's
  /// margins instead of living in a menu widget) and still fill the frame.
  void dialogBordersResize() {
    QDialog dialog;
    dialog.setWindowTitle(QStringLiteral("Settings"));
    dialog.resize(360, 220);
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new QLabel(QStringLiteral("content"), &dialog));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QApplication::processEvents();

    verifyBorders(&dialog, "dialog");
  }

  /// The frame fills its rounded rectangle symmetrically: every straight edge
  /// pixel is opaque, and the title bar reaches the same right edge as the
  /// menu bar and content below it instead of overhanging a translucent seam.
  void frameEdgesAreOpaqueAndSymmetric() {
    const auto verify = [](QWidget *window, const char *kind) {
      const QImage image = window->grab().toImage();
      QWidget *titleBar = window->findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
      QVERIFY(titleBar);
      const int margin = titleBar->mapTo(window, QPoint(0, 0)).x();
      const int radius = CommonUi::DesignTokens::Window::CornerRadius;
      QVERIFY(margin > 0);
      const QRect frame = window->rect().adjusted(margin, margin, -margin, -margin);
      QVERIFY(frame.width() > 2 * radius);
      QVERIFY(frame.height() > 2 * radius);

      const auto opaque = [&](const QPoint &point, const char *where) {
        const QColor colour = image.pixelColor(point);
        QVERIFY2(colour.alpha() == 255,
                 qPrintable(QStringLiteral("%1 window: %2 frame edge at %3,%4 is translucent "
                                           "(alpha %5)")
                                .arg(QString::fromLatin1(kind), QString::fromLatin1(where))
                                .arg(point.x())
                                .arg(point.y())
                                .arg(colour.alpha())));
      };

      for (int y = frame.top() + radius; y <= frame.bottom() - radius; ++y) {
        opaque(QPoint(frame.left(), y), "left");
        opaque(QPoint(frame.right(), y), "right");
      }
      for (int x = frame.left() + radius; x <= frame.right() - radius; ++x) {
        opaque(QPoint(x, frame.top()), "top");
        opaque(QPoint(x, frame.bottom()), "bottom");
      }

      // The title bar and the first row under it (the menu bar on a main
      // window) must paint to the same right edge on both sides.
      const int barTop = titleBar->mapTo(window, QPoint(0, 0)).y();
      const int barMiddle = barTop + titleBar->height() / 2;
      const int belowBar = barTop + titleBar->height() + 1;
      opaque(QPoint(frame.left(), barMiddle), "left titlebar");
      opaque(QPoint(frame.right(), barMiddle), "right titlebar");
      if (belowBar < frame.bottom() - radius) {
        opaque(QPoint(frame.left(), belowBar), "left below titlebar");
        opaque(QPoint(frame.right(), belowBar), "right below titlebar");
        QCOMPARE(image.pixelColor(frame.right(), belowBar),
                 image.pixelColor(frame.left(), belowBar));
      }
    };

    QMainWindow mainWindow;
    mainWindow.setWindowTitle(QStringLiteral("Frame"));
    mainWindow.resize(420, 300);
    mainWindow.menuBar()->setNativeMenuBar(false);
    mainWindow.menuBar()->addAction(QStringLiteral("File"));
    auto *content = new QWidget(&mainWindow);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new QLabel(QStringLiteral("content"), content));
    mainWindow.setCentralWidget(content);
    mainWindow.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mainWindow));
    QApplication::processEvents();
    verify(&mainWindow, "main window");

    QDialog dialog;
    dialog.setWindowTitle(QStringLiteral("Settings"));
    dialog.resize(360, 220);
    auto *dialogLayout = new QVBoxLayout(&dialog);
    dialogLayout->setContentsMargins(0, 0, 0, 0);
    dialogLayout->addWidget(new QLabel(QStringLiteral("content"), &dialog));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QApplication::processEvents();
    verify(&dialog, "dialog");
  }

  /// The drop shadow follows the rounded silhouette around all four corners.
  /// Leaving the corner notch unshadowed exposed a pale square patch outside
  /// the curve, and the right side shadow must mirror the left.
  void cornerShadowCoversRoundedNotches() {
    const auto verify = [](QWidget *window, const char *kind) {
      const QImage image = window->grab().toImage();
      QWidget *titleBar = window->findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
      QVERIFY(titleBar);
      const int margin = titleBar->mapTo(window, QPoint(0, 0)).x();
      const int radius = CommonUi::DesignTokens::Window::CornerRadius;
      QVERIFY(margin > 0);
      const QRect frame = window->rect().adjusted(margin, margin, -margin, -margin);
      const QPoint corners[4] = {frame.topLeft(), frame.topRight(), frame.bottomLeft(),
                                 frame.bottomRight()};
      const int referenceAlpha = image.pixelColor(corners[0]).alpha();
      for (const QPoint &corner : corners) {
        const QColor pixel = image.pixelColor(corner);
        QVERIFY2(pixel.alpha() > 0,
                 qPrintable(QStringLiteral("%1 window: corner notch at %2,%3 has no shadow")
                                .arg(QString::fromLatin1(kind))
                                .arg(corner.x())
                                .arg(corner.y())));
        QVERIFY2(pixel.alpha() < 255,
                 qPrintable(QStringLiteral("%1 window: corner notch at %2,%3 is opaque")
                                .arg(QString::fromLatin1(kind))
                                .arg(corner.x())
                                .arg(corner.y())));
        QVERIFY2(pixel.red() == 0 && pixel.green() == 0 && pixel.blue() == 0,
                 qPrintable(QStringLiteral("%1 window: corner shadow at %2,%3 is not black")
                                .arg(QString::fromLatin1(kind))
                                .arg(corner.x())
                                .arg(corner.y())));
        QCOMPARE(pixel.alpha(), referenceAlpha);
      }
      // The inner curve stays opaque: only the notch outside it is shadowed.
      const QPoint opaqueCorners[4] = {
          frame.topLeft() + QPoint(radius - 2, radius - 2),
          frame.topRight() + QPoint(-(radius - 2), radius - 2),
          frame.bottomLeft() + QPoint(radius - 2, -(radius - 2)),
          frame.bottomRight() + QPoint(-(radius - 2), -(radius - 2))};
      for (const QPoint &point : opaqueCorners) {
        QCOMPARE(image.pixelColor(point).alpha(), 255);
      }
      // The outer window corners stay clear so the frame still floats on its
      // shadow.
      QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
      QCOMPARE(image.pixelColor(image.width() - 1, 0).alpha(), 0);
      QCOMPARE(image.pixelColor(0, image.height() - 1).alpha(), 0);
      QCOMPARE(image.pixelColor(image.width() - 1, image.height() - 1).alpha(), 0);
    };

    QMainWindow mainWindow;
    mainWindow.setWindowTitle(QStringLiteral("Frame"));
    mainWindow.resize(420, 300);
    mainWindow.menuBar()->setNativeMenuBar(false);
    mainWindow.menuBar()->addAction(QStringLiteral("File"));
    auto *content = new QWidget(&mainWindow);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new QLabel(QStringLiteral("content"), content));
    mainWindow.setCentralWidget(content);
    mainWindow.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mainWindow));
    QApplication::processEvents();
    verify(&mainWindow, "main window");

    QDialog dialog;
    dialog.setWindowTitle(QStringLiteral("Settings"));
    dialog.resize(360, 220);
    auto *dialogLayout = new QVBoxLayout(&dialog);
    dialogLayout->setContentsMargins(0, 0, 0, 0);
    dialogLayout->addWidget(new QLabel(QStringLiteral("content"), &dialog));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QApplication::processEvents();
    verify(&dialog, "dialog");
  }

  /// A full-window overlay is a plain child painted into the host's surface.
  /// Given a native window of its own, hiding it leaves the frameless
  /// translucent host with that surface's damage and pointer routing: the
  /// frame's shadow comes back broken and the whole window stops responding.
  void overlayPanelSharesTheHostSurface() {
    QMainWindow window;
    window.setWindowTitle(QStringLiteral("Overlay"));
    window.resize(480, 340);
    window.setCentralWidget(new QWidget(&window));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();

    CommonUi::OverlayPanel panel(&window);
    panel.panelLayout()->addWidget(new QLabel(QStringLiteral("Media folders"), panel.panel()));
    panel.showOver(QStringLiteral("Movies"));
    QApplication::processEvents();
    QVERIFY(panel.isVisible());

    // A child reports no handle of its own unless it became a native window.
    QVERIFY(window.windowHandle());
    QVERIFY2(!panel.windowHandle(),
             "the overlay became a native window instead of painting into the host's surface");

    // Closing it gives the frame back: the border strips are topmost again and
    // still own their presses.
    QVERIFY(panel.closePopup());
    QApplication::processEvents();
    QWidget *leftBorder = window.childAt(QPoint(2, window.height() / 2));
    QVERIFY(leftBorder);
    QCOMPARE(leftBorder->objectName(), kResizeHandle);
    QMouseEvent press = mouseEvent(QEvent::MouseButtonPress, leftBorder,
                                   leftBorder->mapFrom(&window,
                                                       QPoint(2, window.height() / 2)),
                                   Qt::LeftButton, Qt::LeftButton);
    QCoreApplication::sendEvent(leftBorder, &press);
    QVERIFY(press.isAccepted());
  }

  /// A window with a fixed size (pie_menu's timer dialog, a message box) has to
  /// keep the content area it asked for: the frame moves the constraint with
  /// it instead of squeezing its rows into the margin it reserves.
  void fixedSizeDialogKeepsItsContentArea() {
    QDialog dialog;
    dialog.setWindowTitle(QStringLiteral("Timer"));
    dialog.setFixedSize(300, 120);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(QStringLiteral("60  7m  0s"), &dialog));
    layout->addWidget(new QPushButton(QStringLiteral("Start"), &dialog));
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QApplication::processEvents();

    QWidget *titleBar = dialog.findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
    QVERIFY(titleBar);
    const int frameMargin = titleBar->geometry().left();
    QVERIFY(frameMargin > 0);
    QCOMPARE(dialog.contentsRect().size(), QSize(300, 120));
    QCOMPARE(dialog.size(), QSize(300, 120) + QSize(2 * frameMargin, 2 * frameMargin + 24));
    // The app asked for a fixed size, and it stays fixed.
    QCOMPARE(dialog.minimumSize(), dialog.size());
    QCOMPARE(dialog.maximumSize(), dialog.size());
  }

  /// A maximized window has no border to drag, and the strips must not cover
  /// the content there.
  void maximizedWindowHasNoBorders() {
    QMainWindow window;
    window.resize(420, 300);
    auto *content = new QWidget(&window);
    window.setCentralWidget(content);
    window.showMaximized();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();
    if (!window.isMaximized()) {
      QSKIP("the offscreen platform did not maximize the window");
    }

    for (const BorderCase &border : borderCases(&window)) {
      QWidget *hit = window.childAt(border.point);
      QVERIFY2(!hit || hit->objectName() != kResizeHandle,
               qPrintable(QStringLiteral("maximized window kept a %1 border")
                              .arg(QString::fromLatin1(border.description))));
    }
    window.showNormal();
    QApplication::processEvents();
    verifyBorders(&window, "restored main window");
  }

  /// Fullscreen hides the same strips as maximized: there is no frame to drag
  /// there, and a strip would still swallow presses meant for the content.
  void fullScreenWindowHasNoBorders() {
    QMainWindow window;
    window.resize(420, 300);
    window.setCentralWidget(new QWidget(&window));
    window.showFullScreen();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();
    if (!window.isFullScreen()) {
      QSKIP("the offscreen platform did not go fullscreen");
    }

    for (const BorderCase &border : borderCases(&window)) {
      QWidget *hit = window.childAt(border.point);
      QVERIFY2(!hit || hit->objectName() != kResizeHandle,
               qPrintable(QStringLiteral("fullscreen window kept a %1 border")
                              .arg(QString::fromLatin1(border.description))));
    }

    window.showNormal();
    QApplication::processEvents();
    verifyBorders(&window, "window restored from fullscreen");
  }
};

QTEST_MAIN(WindowChromeTest)
#include "window_chrome_test.moc"
