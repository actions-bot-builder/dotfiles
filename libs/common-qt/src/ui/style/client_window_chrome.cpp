// Shared client-drawn titlebar, controls and resize frame for themed windows.
#include "client_window_chrome.h"

#include <common-qt/window_chrome.h>
#include <common-qt/design_tokens.h>
#include <common-qt/theme.h>

#include <QApplication>
#include <QColor>
#include <QColorDialog>
#include <QDialog>
#include <QFileDialog>
#include <QEvent>
#include <QFont>
#include <QFontDialog>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QCursor>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QMainWindow>
#include <QMargins>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QResizeEvent>
#include <QSize>
#include <QStyle>
#include <QSurfaceFormat>
#include <QToolButton>
#include <QVariant>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>

#if defined(COMMONUI_HAVE_WAYLAND_WINDOW_TILING)
#include <QtWaylandClient/private/qwaylandwindow_p.h>
#endif

#if defined(COMMONUI_HAVE_WAYLAND_WINDOW_MENU)
#include <QtGui/qguiapplication_platform.h>
#include <QtGui/qpa/qplatformwindow_p.h>

#include <wayland-client.h>
#include <xdg-shell-client-protocol.h>
#endif

namespace CommonUi::StylePrivate {

namespace {

constexpr int kWindowCornerRadius = DesignTokens::Window::CornerRadius;
constexpr int kWindowResizeInset = DesignTokens::Window::ResizeInset;
constexpr int kTitleBarHeight = DesignTokens::Window::TitlebarHeight;
constexpr int kTitleBarSideInset = DesignTokens::Window::TitlebarSideInset;
constexpr int kWindowIconSize = DesignTokens::Window::IconSize;
constexpr int kButtonSize = DesignTokens::Window::ButtonSize;
// Every control keeps the title bar's own side padding on both sides of its
// mark. The padding is part of the adjacent highlight cells, so the hover band
// stays unbroken while the marks get an even gap between them.
constexpr int kButtonSidePadding = kTitleBarSideInset;
// A client-drawn window cannot paint past its own surface, so the frame floats
// this far inside the window and the margin around it carries a real drop
// shadow, the way a decorated window's shadow sits outside its frame.
constexpr int kWindowShadowDepth = DesignTokens::Window::ShadowDepth;
// Alpha at the frame itself; the fade reaches zero at the outer edge of the
// margin.
constexpr int kWindowShadowAlpha = DesignTokens::Window::ShadowAlpha;
constexpr char kChromeInstalledProperty[] = "_commonUiClientWindowChromeInstalled";
constexpr char kInstallerInstalledProperty[] = "_commonUiClientWindowChromeInstallerInstalled";
constexpr char kChromeRequestedProperty[] = "_commonUiClientWindowChromeRequested";
constexpr char kChromeDisabledProperty[] = "_commonUiClientWindowChromeDisabled";
constexpr char kBaseMarginsProperty[] = "_commonUiClientWindowBaseMargins";
constexpr int kResizeHandleCount = 4;

enum class ChromeButtonKind { Minimize, Maximize, Close };

Qt::Edges resizeEdgesAt(const QPointF &position, const QSize &size, int margin);
Qt::CursorShape cursorForEdges(Qt::Edges edges);

/// Asks the compositor for its own window menu -- the Move/Resize/More
/// Actions menu a decorated window shows when its title bar is right-clicked.
///
/// Qt has no API for it, but the protocol does: xdg_toplevel.show_window_menu
/// anchors the menu on the serial of the press that asked for it. Both halves
/// of that come from native interfaces -- the seat and its last serial from the
/// public QNativeInterface::QWaylandApplication, the role from QtGui's private
/// QWaylandWindow::surfaceRole(), which is what KDE's KWindowSystem uses too.
/// Going through the role instead of QtWayland's shell surface keeps this off
/// the QtWayland client's C++ internals; only the protocol struct is shared.
/// surfacePosition is in the window's own coordinates, which is the frame the
/// protocol places the menu in.
bool showNativeWindowMenu(QWidget *window, const QPointF &surfacePosition) {
#if defined(COMMONUI_HAVE_WAYLAND_WINDOW_MENU) && QT_CONFIG(wayland)
  QWindow *handle = window ? window->windowHandle() : nullptr;
  auto *waylandWindow =
      handle ? handle->nativeInterface<QNativeInterface::Private::QWaylandWindow>() : nullptr;
  auto *waylandApplication = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
  xdg_toplevel *toplevel = waylandWindow ? waylandWindow->surfaceRole<xdg_toplevel>() : nullptr;
  // Qt records the seat and the serial of an input event together, so a serial
  // that is not 0 always has the seat that delivered it beside it. A 0 serial
  // means no input has arrived yet, and the compositor would ignore the request.
  const uint serial = waylandApplication ? waylandApplication->lastInputSerial() : 0;
  wl_seat *seat = waylandApplication ? waylandApplication->lastInputSeat() : nullptr;
  if (!toplevel || !seat || serial == 0) {
    return false;
  }
  xdg_toplevel_show_window_menu(toplevel, seat, serial, qRound(surfacePosition.x()),
                                qRound(surfacePosition.y()));
  return true;
#else
  Q_UNUSED(window);
  Q_UNUSED(surfacePosition);
  return false;
#endif
}

/// A transparent strip along one window border.
///
/// The content widget of a QMainWindow fills the whole window, so the window
/// itself never receives the pointer near an edge and only the title bar could
/// start a resize. A strip per border gives every edge (and both ends of each
/// edge) the frame's own cursor and resize gesture, whatever fills the window.
class WindowResizeHandle final : public QWidget {
public:
  WindowResizeHandle(QWidget *window, QWidget *parent) : QWidget(parent), m_window(window) {
    setObjectName(QStringLiteral("commonUiClientResizeHandle"));
    setAttribute(Qt::WA_NoSystemBackground);
    setMouseTracking(true);
    // A border that asked for focus would take it from the field it edges.
    setFocusPolicy(Qt::NoFocus);
  }

  void setFrameMargin(int margin) { m_margin = margin; }

protected:
  void mouseMoveEvent(QMouseEvent *event) override {
    setCursor(cursorForEdges(edgesAt(event->position())));
    event->accept();
  }

  void leaveEvent(QEvent *event) override {
    if (testAttribute(Qt::WA_SetCursor)) {
      unsetCursor();
    }
    QWidget::leaveEvent(event);
  }

  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::RightButton && m_window) {
      // The top strip covers the bar's first pixels, and those belong to the
      // bar: a right-click there is the window menu, not the frame's.
      auto *bar = m_window->findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
      const QPoint position = mapTo(m_window, event->position().toPoint());
      if (bar && bar->rect().contains(bar->mapFrom(m_window, position))) {
        showNativeWindowMenu(m_window, QPointF(position));
      }
    }
    // The strip is the frame, not content: the press belongs to it even when
    // the platform declines the resize (offscreen, or a compositor that does
    // not hand resizing to the client).
    event->accept();
    if (event->button() == Qt::LeftButton && m_window) {
      if (QWindow *handle = m_window->windowHandle()) {
        handle->startSystemResize(edgesAt(event->position()));
      }
    }
  }

private:
  Qt::Edges edgesAt(const QPointF &position) const {
    if (!m_window) {
      return {};
    }
    return resizeEdgesAt(QPointF(mapTo(m_window, position.toPoint())), m_window->size(),
                         m_margin);
  }

  QPointer<QWidget> m_window;
  int m_margin = 0;
};

class WindowSurface final : public QWidget {
public:
  explicit WindowSurface(QWidget *parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
  }

  void setExpanded(bool expanded) {
    m_rounded = !expanded;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(themeColor(ColorRole::WindowBackground));
    const QRectF bounds = QRectF(rect()).adjusted(0.0, 0.0, -0.5, -0.5);
    const qreal radius = m_rounded ? kWindowCornerRadius : 0.0;
    painter.drawRoundedRect(bounds, radius, radius);
  }

private:
  bool m_rounded = true;
};

class WindowCornerClip final : public QWidget {
public:
  explicit WindowCornerClip(QWidget *parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_TranslucentBackground);
  }

  void setExpanded(bool expanded) {
    m_rounded = !expanded;
    update();
  }

  void setFrameMargin(int margin) {
    if (m_margin == margin) {
      return;
    }
    m_margin = margin;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    // A window too small to hold the shadow margin has no frame to round: the
    // clip would otherwise clear the content along with the corners.
    if (!m_rounded || width() <= 2 * m_margin || height() <= 2 * m_margin) {
      return;
    }
    QPainterPath bounds;
    bounds.addRect(QRectF(rect()));
    QPainterPath silhouette;
    const QRectF frame = QRectF(rect()).adjusted(m_margin, m_margin, -m_margin, -m_margin);
    silhouette.addRoundedRect(frame, kWindowCornerRadius, kWindowCornerRadius);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    // Preserve the original rounded curves instead of flattening them through
    // a boolean path subtraction before antialiased alpha clearing.
    bounds.setFillRule(Qt::OddEvenFill);
    bounds.addPath(silhouette);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
    painter.fillPath(bounds, Qt::black);
  }

private:
  bool m_rounded = true;
  int m_margin = 0;
};

/// The window's own shadow, cast from the frame into the transparent margin
/// around it.
///
/// A client-drawn window cannot paint past its own surface, so the frame sits
/// kWindowShadowDepth pixels inside the window and this overlay spends that
/// margin on a real drop shadow. It is painted last, after the corner clip has
/// cleared the square corners, and ignores the pointer so the resize strips
/// beneath it still take the edges.
class WindowEdgeShadow final : public QWidget {
public:
  explicit WindowEdgeShadow(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("commonUiClientWindowEdgeShadow"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_TranslucentBackground);
  }

  void setExpanded(bool expanded) {
    if (m_rounded == !expanded) {
      return;
    }
    m_rounded = !expanded;
    update();
  }

  void setFrameMargin(int margin) {
    if (m_margin == margin) {
      return;
    }
    m_margin = margin;
    m_bands = ShadowBands();
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    // A maximised window is flush with the screen edge: there is no backdrop
    // left to cast onto.
    if (!m_rounded || m_margin <= 0 || width() <= 2 * m_margin || height() <= 2 * m_margin) {
      return;
    }
    QPainter painter(this);
    if (m_bands.size != size() || m_bands.ratio != devicePixelRatioF()) {
      m_bands = buildBands();
    }
    painter.drawImage(QRect(0, 0, width(), m_margin), m_bands.top);
    painter.drawImage(QRect(0, height() - m_margin, width(), m_margin), m_bands.bottom);
    painter.drawImage(QRect(0, m_margin, m_margin, height() - 2 * m_margin), m_bands.left);
    painter.drawImage(QRect(width() - m_margin, m_margin, m_margin, height() - 2 * m_margin),
                      m_bands.right);
  }

private:
  struct ShadowBands {
    QSize size;
    qreal ratio = 0;
    QImage top;
    QImage bottom;
    QImage left;
    QImage right;
  };

  QImage makeBand(QSize logicalSize, qreal ratio) const {
      const QSize pixelSize = logicalSize * ratio;
      QImage image(pixelSize, QImage::Format_ARGB32_Premultiplied);
      image.setDevicePixelRatio(ratio);
      image.fill(Qt::transparent);
      return image;
  }

  ShadowBands buildBands() const {
    const qreal ratio = devicePixelRatioF();
    const int pixelMargin = qCeil(m_margin * ratio);
    ShadowBands bands{size(), ratio,
                      makeBand(QSize(width(), m_margin), ratio),
                      makeBand(QSize(width(), m_margin), ratio),
                      makeBand(QSize(m_margin, height() - 2 * m_margin), ratio),
                      makeBand(QSize(m_margin, height() - 2 * m_margin), ratio)};
    const int pixelWidth = qRound(width() * ratio);
    const int pixelHeight = qRound(height() * ratio);
    const qreal halfWidth = (width() - 2.0 * m_margin) / 2.0;
    const qreal halfHeight = (height() - 2.0 * m_margin) / 2.0;
    const auto shade = [this](qreal distance) {
      if (distance <= 0.0 || distance >= m_margin) return 0;
      const qreal fade = 1.0 - distance / m_margin;
      return qRound(kWindowShadowAlpha * fade * fade);
    };
    const auto paintPixel = [](QImage &image, int x, int y, int alpha) {
      if (alpha > 0) {
        reinterpret_cast<QRgb *>(image.scanLine(y))[x] = qRgba(0, 0, 0, alpha);
      }
    };
    for (int y = 0; y < pixelHeight; ++y) {
      const bool topBand = y < pixelMargin;
      const bool bottomBand = y >= pixelHeight - pixelMargin;
      if (!topBand && !bottomBand) continue;
      const int localY = topBand ? y : y - (pixelHeight - pixelMargin);
      const qreal local = (y + 0.5) / ratio - m_margin - halfHeight;
      for (int x = 0; x < pixelWidth; ++x) {
        const qreal horizontal = (x + 0.5) / ratio - m_margin - halfWidth;
        const qreal cx = qAbs(horizontal) - halfWidth + kWindowCornerRadius;
        const qreal cy = qAbs(local) - halfHeight + kWindowCornerRadius;
        const qreal distance = std::sqrt(qMax(cx, 0.0) * qMax(cx, 0.0)
                                         + qMax(cy, 0.0) * qMax(cy, 0.0))
                               + qMin(qMax(cx, cy), 0.0) - kWindowCornerRadius;
        paintPixel(topBand ? bands.top : bands.bottom, x, localY, shade(distance));
      }
    }
    for (int y = pixelMargin; y < pixelHeight - pixelMargin; ++y) {
      for (int x = 0; x < pixelMargin; ++x) {
        const qreal horizontal = (x + 0.5) / ratio - m_margin - halfWidth;
        const auto distance = std::abs(horizontal) - halfWidth;
        paintPixel(bands.left, x, y - pixelMargin, shade(distance));
        const int rightX = pixelWidth - pixelMargin + x;
        paintPixel(bands.right, x, y - pixelMargin,
                   shade(std::abs((rightX + 0.5) / ratio - m_margin - halfWidth) - halfWidth));
      }
    }
    return bands;
  }

  bool m_rounded = true;
  int m_margin = kWindowShadowDepth;
  ShadowBands m_bands;
};

class ChromeButton final : public QToolButton {
public:
  ChromeButton(ChromeButtonKind kind, QWidget *parent) : QToolButton(parent), m_kind(kind) {
    // As tall as the bar, so the hover highlight reads as a cell of the frame
    // rather than a chip floating on it; the glyph keeps a square box. Both
    // sides keep the same padding, so every mark is centred in its cell and
    // the close mark lines up with the icon at the far left.
    setFixedSize(kButtonSize + 2 * kButtonSidePadding, kTitleBarHeight);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setAutoRaise(true);
    setAttribute(Qt::WA_Hover);
    setAccessibleName(buttonName());
    setToolTip(buttonName());
  }

  void setMaximized(bool maximized) {
    if (m_kind != ChromeButtonKind::Maximize || m_maximized == maximized) {
      return;
    }
    m_maximized = maximized;
    setAccessibleName(buttonName());
    setToolTip(buttonName());
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    // The hover fill covers the whole cell, padding included, so the three
    // highlights meet without unlit bars between them. Only the mark is inset:
    // the gap belongs around the mark, not between the hover cells.
    const QRectF background(rect());
    const QRectF glyphArea =
        background.adjusted(kButtonSidePadding, 0, -kButtonSidePadding, 0);
    const bool hovered = underMouse() && rect().contains(mapFromGlobal(QCursor::pos()));
    const bool highlighted = hovered || isDown();
    const bool close = m_kind == ChromeButtonKind::Close;
    if (highlighted) {
      QColor fill = isDown() ? themeColor(ColorRole::SelectionHover)
                             : themeColor(ColorRole::Selection);
      // Close is the frame's one destructive control: it lights up in the
      // danger accent, while its neighbours share the selection highlight.
      if (close) {
        fill = themeColor(ColorRole::Error);
      }
      painter.fillRect(background, fill);
    }

    const QRectF square(glyphArea.center().x() - kButtonSize / 2.0,
                        glyphArea.center().y() - kButtonSize / 2.0, kButtonSize, kButtonSize);
    const QRectF buttonRect = square.adjusted(3.0, 3.0, -3.0, -3.0);

    const QColor ink = close && highlighted ? QColor(Qt::white)
                                            : themeColor(ColorRole::PrimaryText);
    painter.setPen(QPen(ink, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);

    const QPointF center = buttonRect.center();
    switch (m_kind) {
    case ChromeButtonKind::Minimize:
      painter.drawLine(QPointF(center.x() - 5.0, center.y() + 3.5),
                       QPointF(center.x() + 5.0, center.y() + 3.5));
      break;
    case ChromeButtonKind::Maximize:
      if (m_maximized) {
        painter.drawRoundedRect(QRectF(center.x() - 3.0, center.y() - 4.5, 8.0, 8.0), 2.0, 2.0);
        painter.drawLine(QPointF(center.x() - 5.0, center.y() - 2.0),
                         QPointF(center.x() - 5.0, center.y() + 4.5));
        painter.drawLine(QPointF(center.x() - 5.0, center.y() + 4.5),
                         QPointF(center.x() + 1.5, center.y() + 4.5));
      } else {
        painter.drawRoundedRect(QRectF(center.x() - 5.0, center.y() - 5.0, 10.0, 10.0), 2.0,
                                2.0);
      }
      break;
    case ChromeButtonKind::Close:
      painter.drawLine(QPointF(center.x() - 4.5, center.y() - 4.5),
                       QPointF(center.x() + 4.5, center.y() + 4.5));
      painter.drawLine(QPointF(center.x() + 4.5, center.y() - 4.5),
                       QPointF(center.x() - 4.5, center.y() + 4.5));
      break;
    }
  }

private:
  QString buttonName() const {
    switch (m_kind) {
    case ChromeButtonKind::Minimize:
      return tr("Minimize");
    case ChromeButtonKind::Maximize:
      return m_maximized ? tr("Restore") : tr("Maximize");
    case ChromeButtonKind::Close:
      return tr("Close");
    }
    return {};
  }

  ChromeButtonKind m_kind;
  bool m_maximized = false;
};

class ClientTitleBar final : public QWidget {
public:
  explicit ClientTitleBar(QWidget *window, QWidget *parent)
      : QWidget(parent), m_window(window),
        m_fullTitle(developmentWindowTitle(window->windowTitle())) {
    setObjectName(QStringLiteral("commonUiClientTitleBar"));
    setFixedHeight(kTitleBarHeight);

    m_icon = new QLabel(this);
    m_icon->setFixedSize(kWindowIconSize, kWindowIconSize);
    m_icon->setAlignment(Qt::AlignCenter);
    m_icon->setAttribute(Qt::WA_TransparentForMouseEvents);

    m_title = new QLabel(this);
    m_title->setAlignment(Qt::AlignCenter);
    m_title->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_title->setTextInteractionFlags(Qt::NoTextInteraction);
    QFont titleFont = window->font();
    titleFont.setPixelSize(scalePx(DesignTokens::Window::TitlebarFontSize));
    titleFont.setWeight(QFont::DemiBold);
    m_title->setFont(titleFont);

    auto *controls = new QWidget(this);
    auto *controlsLayout = new QHBoxLayout(controls);
    controlsLayout->setContentsMargins(0, 0, 0, 0);
    // The cells touch, so one highlight does not leave bars of title bar
    // showing between the controls.
    controlsLayout->setSpacing(0);
    auto *minimizeButton = new ChromeButton(ChromeButtonKind::Minimize, controls);
    auto *maximizeButton = new ChromeButton(ChromeButtonKind::Maximize, controls);
    auto *closeButton = new ChromeButton(ChromeButtonKind::Close, controls);
    controlsLayout->addWidget(minimizeButton);
    controlsLayout->addWidget(maximizeButton);
    controlsLayout->addWidget(closeButton);
    controls->setFixedSize(controlsLayout->sizeHint());
    m_controls = controls;
    m_maximizeButton = maximizeButton;

    connect(minimizeButton, &QToolButton::clicked, window, &QWidget::showMinimized);
    connect(maximizeButton, &QToolButton::clicked, window, [window]() {
      if (window->isMaximized() || window->isFullScreen()) {
        window->showNormal();
      } else {
        window->showMaximized();
      }
    });
    connect(closeButton, &QToolButton::clicked, window, &QWidget::close);
    connect(window, &QWidget::windowTitleChanged, this, [this](const QString &title) {
      m_fullTitle = developmentWindowTitle(title);
      updateTitle();
    });
    connect(window, &QWidget::windowIconChanged, this, [this](const QIcon &icon) {
      updateIcon(icon);
    });
    updateTitle();
    updateIcon(window->windowIcon());
    syncWindowState();
  }

  void setExpanded(bool expanded) {
    m_rounded = !expanded;
    update();
  }

  void syncWindowState() {
    m_maximizeButton->setMaximized(m_window && (m_window->isMaximized() || m_window->isFullScreen()));
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor fill = themeColor(ColorRole::ElevatedSurface);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    const qreal radius = m_rounded ? kWindowCornerRadius : 0.0;
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.0, 0.0, -0.5, -0.5), radius, radius);
    if (m_rounded) {
      painter.fillRect(QRect(0, kWindowCornerRadius, width(),
                             std::max(0, height() - kWindowCornerRadius)),
                       fill);
    }
  }

  void resizeEvent(QResizeEvent *) override {
    // The controls end flush on the frame edge, and the close mark keeps the
    // icon's own side padding from it, so the two line up. The title reserves
    // what the controls occupy so it cannot slide under them.
    constexpr int sideReserve = 3 * (kButtonSize + 2 * kButtonSidePadding);
    m_icon->move(kTitleBarSideInset, (height() - m_icon->height()) / 2);
    m_controls->move(std::max(0, width() - m_controls->width()),
                     (height() - m_controls->height()) / 2);
    // Keep the title centred while the centred span can hold it; on a narrow
    // bar the wide control cells would elide it to a couple of letters, so it
    // falls back to the span between the icon and the controls instead.
    const int centredWidth = std::max(0, width() - 2 * sideReserve);
    const QFontMetrics metrics(m_title->font());
    if (metrics.horizontalAdvance(m_fullTitle) <= centredWidth) {
      m_title->setGeometry((width() - centredWidth) / 2, 0, centredWidth, height());
    } else {
      const int left = 2 * kTitleBarSideInset + kWindowIconSize;
      const int freeWidth = std::max(0, width() - m_controls->width() - left);
      m_title->setGeometry(left, 0, freeWidth, height());
    }
    updateTitle();
  }

  /// Dragging anywhere on the bar moves the window; resizing is the frame's
  /// border strips, which cover the bar's own edges and sit above it.
  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::RightButton && m_window) {
      showNativeWindowMenu(m_window, QPointF(mapTo(m_window, event->position().toPoint())));
      event->accept();
      return;
    }
    if (event->button() == Qt::LeftButton && m_window && !m_window->isMaximized()
        && !m_window->isFullScreen()) {
      if (QWindow *handle = m_window->windowHandle()) {
        handle->startSystemMove();
      }
    }
    event->accept();
  }

  void mouseDoubleClickEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton && m_window) {
      if (m_window->isMaximized() || m_window->isFullScreen()) {
        m_window->showNormal();
      } else {
        m_window->showMaximized();
      }
    }
    event->accept();
  }

private:
  void updateTitle() {
    const QFontMetrics metrics(m_title->font());
    m_title->setText(metrics.elidedText(m_fullTitle, Qt::ElideMiddle, m_title->width()));
    m_title->setToolTip(m_fullTitle);
  }

  void updateIcon(const QIcon &icon) {
    const QIcon effectiveIcon = icon.isNull() ? QApplication::windowIcon() : icon;
    m_icon->setPixmap(effectiveIcon.pixmap(m_icon->size()));
  }

  QPointer<QWidget> m_window;
  QLabel *m_icon = nullptr;
  QLabel *m_title = nullptr;
  QWidget *m_controls = nullptr;
  ChromeButton *m_maximizeButton = nullptr;
  QString m_fullTitle;
  bool m_rounded = true;
};

Qt::Edges resizeEdgesAt(const QPointF &position, const QSize &size, int margin) {
  const qreal edge = margin + kWindowResizeInset;
  Qt::Edges edges;
  if (position.x() < edge) {
    edges |= Qt::LeftEdge;
  } else if (position.x() >= size.width() - edge) {
    edges |= Qt::RightEdge;
  }
  if (position.y() < edge) {
    edges |= Qt::TopEdge;
  } else if (position.y() >= size.height() - edge) {
    edges |= Qt::BottomEdge;
  }
  return edges;
}

Qt::CursorShape cursorForEdges(Qt::Edges edges) {
  if ((edges & Qt::TopEdge) && (edges & Qt::LeftEdge)) {
    return Qt::SizeFDiagCursor;
  }
  if ((edges & Qt::BottomEdge) && (edges & Qt::RightEdge)) {
    return Qt::SizeFDiagCursor;
  }
  if ((edges & Qt::TopEdge) && (edges & Qt::RightEdge)) {
    return Qt::SizeBDiagCursor;
  }
  if ((edges & Qt::BottomEdge) && (edges & Qt::LeftEdge)) {
    return Qt::SizeBDiagCursor;
  }
  if (edges & (Qt::LeftEdge | Qt::RightEdge)) {
    return Qt::SizeHorCursor;
  }
  if (edges & (Qt::TopEdge | Qt::BottomEdge)) {
    return Qt::SizeVerCursor;
  }
  return Qt::ArrowCursor;
}

class WindowFrameController final : public QObject {
public:
  /// `reservesTitleBar` is set for every window whose layout has to make room
  /// for the bar; a QMainWindow with a menu widget already puts the bar in that
  /// host, above its content.
  WindowFrameController(QWidget *window, ClientTitleBar *titleBar, WindowSurface *surface,
                        bool usesMenuWidget, bool reservesTitleBar)
      : QObject(window), m_window(window), m_titleBar(titleBar), m_surface(surface),
        m_shadow(new WindowEdgeShadow(window)), m_cornerClip(new WindowCornerClip(window)),
        m_usesMenuWidget(usesMenuWidget),
        // The bar sits between the frame's top border and the window's own
        // layout, so it is reserved in the window's margins. A spacer inserted
        // into that layout would be offset by the layout's own margins (the bar
        // over the first row) and would reorder a grid or form dialog.
        m_titleBarReserve(reservesTitleBar ? kTitleBarHeight : 0),
        // A window without a layout has nothing to inset, so it keeps the frame
        // on its edges rather than hiding content under the shadow margin. A
        // platform dialog can be polished before its layout exists; the frame
        // margin is taken again when the layout arrives.
        m_baseMargins(window->contentsMargins()),
        m_frameMargin(window->layout() ? kWindowShadowDepth : 0),
        // The frame is added to a window that was built without it: the margin
        // it spends on the shadow, and the bar above the content, come out of
        // the window's own area unless the window grows by them. Growing it
        // keeps the content the size the app laid out -- a window with a fixed
        // size would otherwise squeeze its rows into the frame.
        m_growDelta(QSize(2 * m_frameMargin, 2 * m_frameMargin + kTitleBarHeight)) {
    setObjectName(QStringLiteral("commonUiClientWindowFrameController"));
    // removeChrome() runs without a controller pointer; remember what the app's
    // own margins were so taking the chrome away can put them back.
    window->setProperty(kBaseMarginsProperty, QVariant::fromValue(m_baseMargins));
    m_cornerClip->setObjectName(QStringLiteral("commonUiClientWindowCornerClip"));
    for (WindowResizeHandle *&handle : m_resizeHandles) {
      handle = new WindowResizeHandle(window, window);
    }
    window->installEventFilter(this);
    updateTitleBarGeometry();
    updateSurface();
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (watched != m_window) {
      return false;
    }

    switch (event->type()) {
    case QEvent::Show:
      refreshFrameMargin();
      if (!m_grewForChrome && !m_growDelta.isEmpty()) {
        m_grewForChrome = true;
        growForChrome();
      }
      break;
    case QEvent::Resize:
      updateTitleBarGeometry();
      updateSurface();
      break;
    case QEvent::ChildAdded:
      // Content created after the chrome went in (a central widget, a dialog's
      // layout) is stacked above the strips; put the border back on top.
      refreshFrameMargin();
      raiseResizeHandles();
      raiseOverlays();
      break;
    case QEvent::WindowStateChange:
      updateTitleBarGeometry();
      updateSurface();
      m_titleBar->syncWindowState();
      break;
    default:
      break;
    }
    return false;
  }

private:
  /// A dialog can be polished while its constructor is still running, before
  /// it sets the layout the frame margin depends on. Take the margin and the
  /// growth it needs once the layout appears, so its content is inset instead
  /// of sitting flush against the shadow.
  void refreshFrameMargin() {
    if (!m_window) {
      return;
    }
    const int margin = m_window->layout() ? kWindowShadowDepth : 0;
    if (margin == m_frameMargin) {
      return;
    }
    m_frameMargin = margin;
    m_appliedMargin = -1;
    m_growDelta = QSize(2 * m_frameMargin, 2 * m_frameMargin + kTitleBarHeight);
    updateTitleBarGeometry();
    updateSurface();
  }

  /// A window the app sized keeps that content size, so the frame is added
  /// around it. A window with a fixed size (a message box, a timer dialog) has
  /// to move its own constraint with it: resizing it would be clamped and the
  /// content squeezed instead.
  void growForChrome() {
    if (!m_window) {
      return;
    }
    const QSize target = m_window->size() + m_growDelta;
    if (m_window->minimumSize() == m_window->maximumSize()) {
      m_window->setFixedSize(target);
    } else {
      m_window->resize(target);
    }
  }

  /// The margin the frame keeps from the window's edges in the current state.
  /// Maximised, fullscreen, and tiled windows have none: their frame fills the
  /// area assigned by the compositor.
  int frameMargin() const {
    if (!m_window || isExpanded()) {
      return 0;
    }
    return m_frameMargin;
  }

  bool isMaximizedOrFullScreen() const {
    return m_window && (m_window->isMaximized() || m_window->isFullScreen());
  }

  bool isTiled() const {
#if defined(COMMONUI_HAVE_WAYLAND_WINDOW_TILING)
    QWindow *handle = m_window ? m_window->windowHandle() : nullptr;
    auto *waylandInterface =
        handle ? handle->nativeInterface<QNativeInterface::Private::QWaylandWindow>() : nullptr;
    auto *waylandWindow = static_cast<QtWaylandClient::QWaylandWindow *>(waylandInterface);
    return waylandWindow
           && waylandWindow->toplevelWindowTilingStates()
                  != QtWaylandClient::QWaylandWindow::WindowNoState;
#else
    return false;
#endif
  }

  bool isExpanded() const { return isMaximizedOrFullScreen() || isTiled(); }

  void updateTitleBarGeometry() {
    if (m_usesMenuWidget || !m_titleBar || !m_window) {
      return;
    }
    const int margin = frameMargin();
    m_titleBar->setGeometry(margin, margin, m_window->width() - 2 * margin, kTitleBarHeight);
    m_titleBar->raise();
  }

  void updateSurface() {
    if (!m_window) {
      return;
    }
    const bool expanded = isExpanded();
    const int margin = frameMargin();
    updateContentMargins(margin);
    updateResizeHandles(isMaximizedOrFullScreen(), margin);
    if (m_titleBar) {
      m_titleBar->setExpanded(expanded);
    }
    if (!m_surface) {
      return;
    }
    const QRect frame = m_window->rect().adjusted(margin, margin, -margin, -margin);
    m_surface->setGeometry(frame);
    m_surface->setExpanded(expanded);
    if (m_shadow) {
      m_shadow->setGeometry(m_window->rect());
      m_shadow->setFrameMargin(margin);
      m_shadow->setExpanded(expanded);
    }
    if (m_cornerClip) {
      m_cornerClip->setGeometry(m_window->rect());
      m_cornerClip->setFrameMargin(margin);
      m_cornerClip->setExpanded(expanded);
    }
    raiseOverlays();
  }

  /// The content fills the frame, so the layout gets the same margin back plus
  /// the title bar's height above it: the shadow must sit outside the frame,
  /// not over the widgets at its edges, and the bar not over its first row.
  void updateContentMargins(int margin) {
    if (!m_window || !m_window->layout() || m_appliedMargin == margin) {
      return;
    }
    m_appliedMargin = margin;
    m_window->setContentsMargins(m_baseMargins
                                 + QMargins(margin, margin + m_titleBarReserve, margin, margin));
  }

  /// Both overlays paint the frame over whatever fills the window. The corner
  /// clip goes first so it clears the square corners; the shadow goes last so
  /// the margin it casts into survives that clear.
  void raiseOverlays() {
    if (m_cornerClip) {
      m_cornerClip->raise();
    }
    if (m_shadow) {
      m_shadow->raise();
    }
  }

  /// The four strips start at the window's own edge so the shadow margin is
  /// draggable too, and reach the frame's border inside it. They sit between
  /// the rounded corners, so a corner press is owned by the top or bottom strip
  /// and still reports both of its edges.
  void updateResizeHandles(bool expanded, int margin) {
    if (!m_window) {
      return;
    }
    const QRect bounds = m_window->rect();
    const int band = margin + kWindowResizeInset;
    const int sideHeight = std::max(0, bounds.height() - 2 * band);
    const QRect regions[kResizeHandleCount] = {
        QRect(bounds.left(), bounds.top(), bounds.width(), band),
        QRect(bounds.left(), bounds.bottom() + 1 - band, bounds.width(), band),
        QRect(bounds.left(), bounds.top() + band, band, sideHeight),
        QRect(bounds.right() + 1 - band, bounds.top() + band, band, sideHeight),
    };
    for (int index = 0; index < kResizeHandleCount; ++index) {
      m_resizeHandles[index]->setFrameMargin(margin);
      m_resizeHandles[index]->setGeometry(regions[index]);
      m_resizeHandles[index]->setVisible(!expanded);
      m_resizeHandles[index]->raise();
    }
  }

  void raiseResizeHandles() {
    for (WindowResizeHandle *handle : m_resizeHandles) {
      if (handle) {
        handle->raise();
      }
    }
  }

  QPointer<QWidget> m_window;
  QPointer<ClientTitleBar> m_titleBar;
  QPointer<WindowSurface> m_surface;
  QPointer<WindowEdgeShadow> m_shadow;
  QPointer<WindowCornerClip> m_cornerClip;
  WindowResizeHandle *m_resizeHandles[kResizeHandleCount] = {};
  bool m_usesMenuWidget = false;
  int m_titleBarReserve = 0;
  QMargins m_baseMargins;
  int m_frameMargin = 0;
  QSize m_growDelta;
  bool m_grewForChrome = false;
  int m_appliedMargin = -1;
};

/// Gives the window's surface an alpha channel, rebuilding the native window
/// once when it was created without one.
///
/// Qt creates the platform window before it sends the polish event the chrome
/// installs from, and a surface's alpha channel is fixed at creation. Without
/// it the compositor gets an opaque surface, and the transparent margin the
/// frame casts its shadow into is composited solid black.
void ensureTranslucentSurface(QWidget *window) {
  QWindow *handle = window->windowHandle();
  if (!handle || handle->format().alphaBufferSize() > 0) {
    return;
  }
  QSurfaceFormat format = handle->format();
  format.setAlphaBufferSize(8);
  handle->destroy();
  handle->setFormat(format);
  handle->create();
}

/// True for the helper window KDE's platform theme creates for its native
/// file picker. It is not a QFileDialog, so keep it out of application chrome.
///
/// KDE's plasma-integration implements QFileDialog's native helper as a plain
/// QDialog (KDEPlatformFileDialog, derived from KDEPlatformFileDialogBase)
/// rather than a QFileDialog.
bool isPlatformFileDialogWindow(const QWidget *window) {
  return window && window->inherits("KDEPlatformFileDialogBase");
}

void installOnWindow(QWidget *window) {
  // File pickers belong to the desktop platform theme. This installer adds
  // app-owned title bars and frames, so leave both Qt's widget fallback and
  // KDE's native helper alone.
  if (!window || qobject_cast<QFileDialog *>(window) || isPlatformFileDialogWindow(window)) {
    return;
  }
  const auto *colorDialog = qobject_cast<QColorDialog *>(window);
  const auto *fontDialog = qobject_cast<QFontDialog *>(window);
  const bool widgetDialog = qobject_cast<QDialog *>(window)
                            && (!colorDialog
                                || colorDialog->testOption(QColorDialog::DontUseNativeDialog))
                            && (!fontDialog || fontDialog->testOption(QFontDialog::DontUseNativeDialog));
  // Only the windows an application actually shows are decorated on their own:
  // a QMainWindow, or a QDialog. Any widget built without a parent is a
  // Qt::Window as well -- a splitter before the layout that holds it, a
  // popover's content, a container waiting to be placed -- and decorating one
  // leaves the title bar and resize strips inside that layout once it is
  // parented (a QSplitter even counts them as panes and collapses the last
  // one). A custom QWidget window asks through enableThemedWindowChrome().
  const bool applicationWindow =
      (qobject_cast<QMainWindow *>(window) && window->isWindow()) || widgetDialog;
  if (!window->isWindow()
      || (window->windowType() != Qt::Window && window->windowType() != Qt::Dialog
          && window->windowType() != Qt::Tool)
      || window->isVisible()
      || window->property(kChromeDisabledProperty).toBool()
      || (!applicationWindow && !window->property(kChromeRequestedProperty).toBool())
      || window->property(kChromeInstalledProperty).toBool()) {
    return;
  }
  window->setProperty(kChromeInstalledProperty, true);

  window->setWindowFlag(Qt::FramelessWindowHint, true);
  window->setAttribute(Qt::WA_TranslucentBackground, true);
  window->setAttribute(Qt::WA_NoSystemBackground, true);
  window->setAttribute(Qt::WA_OpaquePaintEvent, false);
  window->setAttribute(Qt::WA_StyledBackground, false);
  window->setBackgroundRole(QPalette::Window);
  window->setAutoFillBackground(false);
  ensureTranslucentSurface(window);

  auto *surface = new WindowSurface(window);
  surface->setObjectName(QStringLiteral("commonUiClientWindowSurface"));
  surface->lower();

  if (auto *mainWindow = qobject_cast<QMainWindow *>(window)) {
    QWidget *existingMenuWidget = mainWindow->menuWidget();
    if (existingMenuWidget) {
      existingMenuWidget->setParent(nullptr);
    }
    auto *host = new QWidget(mainWindow);
    host->setObjectName(QStringLiteral("commonUiClientChromeHost"));
    host->setContentsMargins(0, 0, 0, 0);
    host->setBackgroundRole(QPalette::Window);
    host->setAutoFillBackground(false);
    auto *layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *titleBar = new ClientTitleBar(window, host);
    layout->addWidget(titleBar);
    if (existingMenuWidget) {
      existingMenuWidget->setParent(host);
      layout->addWidget(existingMenuWidget);
    }
    mainWindow->setMenuWidget(host);
    new WindowFrameController(window, titleBar, surface, true, false);
    return;
  }

  auto *titleBar = new ClientTitleBar(window, window);
  new WindowFrameController(window, titleBar, surface, false, true);
}

/// Undoes installOnWindow. A widget can be a top-level window for a moment
/// while it is being built (a popover's content is created parentless and then
/// added to a layout), and the polish pass would otherwise decorate it: once it
/// is parented it carries the title bar inside the popover.
void removeChrome(QWidget *window) {
  if (!window || !window->property(kChromeInstalledProperty).toBool()) {
    return;
  }
  window->setProperty(kChromeInstalledProperty, false);
  const QVariant baseMargins = window->property(kBaseMarginsProperty);
  if (baseMargins.canConvert<QMargins>()) {
    window->setContentsMargins(baseMargins.value<QMargins>());
  }
  window->setProperty(kBaseMarginsProperty, QVariant());
  // A main window's chrome took over its menu widget; give the menu back
  // instead of deleting it along with the host.
  if (auto *mainWindow = qobject_cast<QMainWindow *>(window)) {
    if (auto *host =
            mainWindow->findChild<QWidget *>(QStringLiteral("commonUiClientChromeHost"))) {
      QWidget *menu = nullptr;
      for (QWidget *child : host->findChildren<QWidget *>(
               QString(), Qt::FindDirectChildrenOnly)) {
        if (child->objectName() != QStringLiteral("commonUiClientTitleBar")) {
          menu = child;
        }
      }
      if (menu) {
        menu->setParent(nullptr);
        mainWindow->setMenuWidget(menu);
      }
      host->deleteLater();
    }
  }
  for (const char *name : {"commonUiClientWindowFrameController", "commonUiClientTitleBar",
                           "commonUiClientWindowSurface", "commonUiClientWindowEdgeShadow",
                           "commonUiClientWindowCornerClip", "commonUiClientResizeHandle"}) {
    for (QObject *child : window->findChildren<QObject *>(QLatin1String(name))) {
      // Hidden now, deleted on the next pass: a popover shown in this same call
      // stack must not paint a title bar for one frame.
      if (auto *widget = qobject_cast<QWidget *>(child)) {
        widget->hide();
      }
      child->deleteLater();
    }
  }
  window->setAttribute(Qt::WA_TranslucentBackground, false);
  window->setAttribute(Qt::WA_NoSystemBackground, false);
}

class ClientWindowChromeInstaller final : public QObject {
public:
  explicit ClientWindowChromeInstaller(QObject *parent) : QObject(parent) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() != QEvent::Polish && event->type() != QEvent::DynamicPropertyChange
        && event->type() != QEvent::ParentChange) {
      return false;
    }
    auto *window = qobject_cast<QWidget *>(watched);
    if (!window) {
      return false;
    }
    if (event->type() == QEvent::ParentChange && !window->isWindow()) {
      // It turned out to be a child: a decorated window cannot become one.
      removeChrome(window);
      return false;
    }
    installOnWindow(window);
    return false;
  }
};

} // namespace

void installClientWindowChrome(QApplication *application, QObject *owner) {
  if (!application || !owner || owner->property(kInstallerInstalledProperty).toBool()) {
    return;
  }
  owner->setProperty(kInstallerInstalledProperty, true);

  for (QWidget *widget : application->allWidgets()) {
    installOnWindow(widget);
  }
  application->installEventFilter(new ClientWindowChromeInstaller(owner));
}

void installClientWindowChromeFor(QWidget *window) { installOnWindow(window); }

} // namespace CommonUi::StylePrivate

namespace CommonUi {

QString formatDevWindowTitle(const QString &title, bool developmentBuild) {
  static const QString suffix = QStringLiteral(" (DEVELOPMENT)");
  if (!developmentBuild || title.isEmpty() || title.endsWith(suffix)) {
    return title;
  }
  return title + suffix;
}

bool isDevelopmentBuild() {
#if defined(DOTFILES_DEV_BUILD) && DOTFILES_DEV_BUILD
  return true;
#else
  return false;
#endif
}

QString developmentWindowTitle(const QString &title) {
  return formatDevWindowTitle(title, isDevelopmentBuild());
}

void enableThemedWindowChrome(QWidget *window) {
  if (window) {
    window->setProperty("_commonUiClientWindowChromeDisabled", false);
    window->setProperty("_commonUiClientWindowChromeRequested", true);
    StylePrivate::installClientWindowChromeFor(window);
  }
}

void disableThemedWindowChrome(QWidget *window) {
  if (window && !window->property("_commonUiClientWindowChromeInstalled").toBool()) {
    window->setProperty("_commonUiClientWindowChromeDisabled", true);
  }
}

void enableThemedApplicationWindowChrome(QApplication *application) {
  if (application) {
    application->setProperty("_commonUiThemedApplicationWindows", true);
    if (QStyle *style = application->style()) {
      StylePrivate::installClientWindowChrome(application, style);
    }
  }
}

} // namespace CommonUi
