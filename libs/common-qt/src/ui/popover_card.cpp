#include "common-qt/popover_card.h"

#include <common-qt/widgets.h>
#include <QWindow>

#include "style/style_private.h"

namespace CommonUi {

void paintPopoverFrame(QWidget *widget, const QColor &borderColor, qreal radius,
                       qreal borderWidth) {
  QPainter painter(widget);
  const QWindow *handle = widget->windowHandle();
  const bool alphaWindow = widget->testAttribute(Qt::WA_TranslucentBackground)
      && (!handle || handle->format().alphaBufferSize() > 0);
  if (alphaWindow) {
    // Start from a cleared window: a popup can be shown over leftover window
    // contents, and anything left in the four corners paints a square around
    // the rounded surface. An opaque window is left alone - clearing it there
    // would turn those corners black instead.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(widget->rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
  }
  const QColor border = borderColor.isValid() ? borderColor : themeColor(ColorRole::Border);
  StylePrivate::drawPopoverPanel(&painter, widget->rect(), border, radius, borderWidth);
}

PopoverCard::PopoverCard(QWidget *parent) : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint) {
  setAttribute(Qt::WA_TranslucentBackground);
  // Only the rounded frame is painted; the window behind its corners stays
  // transparent instead of showing the palette's window fill.
  setAttribute(Qt::WA_NoSystemBackground);
}

void PopoverCard::setBorderColor(ColorRole role) {
  m_borderRole = role;
  setProperty(CommonUi::StyleProperties::PopoverBorderEnabled, true);
  update();
}

void PopoverCard::showBelow(QWidget *anchor) {
  if (!anchor) {
    return;
  }

  const QPoint anchorTop = anchor->mapToGlobal(QPoint(0, 0));
  QRect geometry(anchorTop.x(), anchorTop.y() + anchor->height() + 4, width(), height());

  if (QScreen *screen = anchor->screen()) {
    const QRect available = screen->availableGeometry();
    if (geometry.right() > available.right()) {
      geometry.moveRight(available.right() - 8);
    }
    if (geometry.left() < available.left()) {
      geometry.moveLeft(available.left() + 8);
    }
    // No room underneath: open upwards instead of off-screen.
    if (geometry.bottom() > available.bottom()) {
      geometry.moveBottom(anchorTop.y() - 4);
    }
  }

  setGeometry(geometry);
  show();
  raise();
}

void PopoverCard::showAt(const QPoint &globalPos) {
  QScreen *screen = QGuiApplication::screenAt(globalPos);
  if (!screen) {
    screen = QGuiApplication::primaryScreen();
  }
  QRect geometry(globalPos, size());
  if (screen) {
    const QRect available = screen->availableGeometry();
    if (geometry.right() > available.right()) {
      geometry.moveRight(available.right() - 8);
    }
    if (geometry.left() < available.left()) {
      geometry.moveLeft(available.left() + 8);
    }
    if (geometry.bottom() > available.bottom()) {
      geometry.moveBottom(available.bottom() - 8);
    }
    if (geometry.top() < available.top()) {
      geometry.moveTop(available.top() + 8);
    }
  }
  setGeometry(geometry);
  show();
  raise();
}

void PopoverCard::paintEvent(QPaintEvent *) {
  const QColor border = property(CommonUi::StyleProperties::PopoverBorderEnabled).toBool()
                            ? themeColor(m_borderRole)
                            : QColor();
  paintPopoverFrame(this, border);
}

}
