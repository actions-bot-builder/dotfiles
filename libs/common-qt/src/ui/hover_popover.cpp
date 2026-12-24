#include "common-qt/hover_popover.h"

#include <common-qt/popover_card.h>
#include <QApplication>
#include <QEvent>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

namespace CommonUi {

namespace {

// A hidden popover can have pending layout updates inside its content widget.
// Refresh child layouts first so the frame measures the new label sizes on this show.
void activatePopoverLayouts(QWidget *widget) {
  for (QWidget *child : widget->findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) {
    if (!child->isWindow()) {
      activatePopoverLayouts(child);
    }
  }
  if (QLayout *layout = widget->layout()) {
    layout->invalidate();
    layout->activate();
  }
}

} // namespace

HoverPopover::HoverPopover(QWidget *parent)
    : QFrame(parent, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus),
      m_hideTimer(new QTimer(this)) {
  setAttribute(Qt::WA_TranslucentBackground);
  // The frame paints only inside its arcs: nothing may fill the square window
  // behind them, or the four corners show the palette's window colour.
  setAttribute(Qt::WA_NoSystemBackground);
  setAttribute(Qt::WA_ShowWithoutActivating);
  connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
    if (state != Qt::ApplicationActive) {
      hide();
    }
  });
  m_hideTimer->setSingleShot(true);
  connect(m_hideTimer, &QTimer::timeout, this, &QWidget::hide);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
}

void HoverPopover::setContentWidget(QWidget *content) {
  if (!content) {
    return;
  }
  QLayout *contentLayout = layout();
  if (QLayoutItem *item = contentLayout->itemAt(0)) {
    auto *oldContent = item->widget();
    if (oldContent == content) {
      return;
    }
    contentLayout->removeWidget(oldContent);
    oldContent->hide();
    oldContent->deleteLater();
  }
  content->setAttribute(Qt::WA_TranslucentBackground);
  content->setAutoFillBackground(false);
  contentLayout->addWidget(content);
}

void HoverPopover::showAt(const QPoint &globalPosition, const QPoint &offset) {
  activatePopoverLayouts(this);
  QSize popupSize = sizeHint();
  if (!popupSize.isValid()) {
    popupSize = size();
  }
  popupSize = popupSize.expandedTo(minimumSizeHint())
                  .expandedTo(minimumSize())
                  .boundedTo(maximumSize());

  QScreen *screen = QGuiApplication::screenAt(globalPosition);
  if (!screen) {
    screen = QGuiApplication::primaryScreen();
  }
  const QRect bounds = screen ? screen->availableGeometry()
                              : QRect(0, 0, 1920, 1080);
  const int margin = 10;
  const int width = qMin(popupSize.width(), qMax(1, bounds.width() - 2 * margin));
  const int height = qMin(popupSize.height(), qMax(1, bounds.height() - 2 * margin));
  resize(width, height);

  int x = globalPosition.x() + offset.x();
  int y = globalPosition.y() + offset.y();
  if (x + width > bounds.right() - margin) {
    x = globalPosition.x() - width - qAbs(offset.x() - 4);
  }
  if (y + height > bounds.bottom() - margin) {
    y = globalPosition.y() - height - qAbs(offset.y() - 4);
  }
  x = qBound(bounds.left() + margin, x,
             qMax(bounds.left() + margin, bounds.right() - width - margin + 1));
  y = qBound(bounds.top() + margin, y,
             qMax(bounds.top() + margin, bounds.bottom() - height - margin + 1));

  move(x, y);
  cancelHide();
  show();
  raise();
}

void HoverPopover::paintEvent(QPaintEvent *) {
  paintPopoverFrame(this, QColor());
}

void HoverPopover::showEvent(QShowEvent *event) {
  QFrame::showEvent(event);
  if (parentWidget()) {
    qApp->installEventFilter(this);
  }
}

void HoverPopover::hideEvent(QHideEvent *event) {
  qApp->removeEventFilter(this);
  cancelHide();
  QFrame::hideEvent(event);
}

bool HoverPopover::eventFilter(QObject *watched, QEvent *event) {
  const QEvent::Type type = event->type();
  if (type != QEvent::WindowDeactivate && type != QEvent::Hide) {
    return QFrame::eventFilter(watched, event);
  }
  if (QWidget *parent = parentWidget()) {
    if (type == QEvent::WindowDeactivate && watched == parent->window()) {
      hide();
    } else if (type == QEvent::Hide) {
      if (const auto *widget = qobject_cast<const QWidget *>(watched);
          widget && (widget == parent || widget->isAncestorOf(parent))) {
        hide();
      }
    }
  }
  return QFrame::eventFilter(watched, event);
}

void HoverPopover::hideAfter(int delayMsec) {
  m_hideTimer->start(qMax(0, delayMsec));
}

void HoverPopover::cancelHide() { m_hideTimer->stop(); }

}
