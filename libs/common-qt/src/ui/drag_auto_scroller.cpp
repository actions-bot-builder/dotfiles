#include "common-qt/drag_auto_scroller.h"

#include <common-qt/widgets.h>

namespace CommonUi {

DragAutoScroller::DragAutoScroller(QAbstractItemView *view) : QObject(view), m_view(view) {
  m_timer = new QTimer(this);
  m_timer->setInterval(m_intervalMs);
  connect(m_timer, &QTimer::timeout, this, [this]() {
    if (!m_view || m_direction == 0) {
      stop();
      return;
    }
    if (QScrollBar *bar = m_view->verticalScrollBar()) {
      bar->setValue(bar->value() + m_direction * m_step);
    }
  });
}

DragAutoScroller *DragAutoScroller::install(QAbstractItemView *view) {
  if (!view) {
    return nullptr;
  }
  if (auto *existing = view->findChild<DragAutoScroller *>(QString(), Qt::FindDirectChildrenOnly)) {
    return existing;
  }

  auto *scroller = new DragAutoScroller(view);
  if (QWidget *viewport = view->viewport()) {
    viewport->installEventFilter(scroller);
  }
  return scroller;
}

void DragAutoScroller::setEdgeMargin(int margin) {
  m_edgeMargin = qMax(0, margin);
}

void DragAutoScroller::setStep(int step) {
  m_step = qMax(1, step);
}

void DragAutoScroller::setInterval(int intervalMs) {
  m_intervalMs = qMax(1, intervalMs);
  m_timer->setInterval(m_intervalMs);
}

bool DragAutoScroller::eventFilter(QObject *watched, QEvent *event) {
  switch (event->type()) {
  case QEvent::DragEnter:
  case QEvent::DragMove:
    if (m_view && watched == m_view->viewport()) {
      updateDirection(static_cast<QDragMoveEvent *>(event)->position().toPoint());
    }
    break;
  case QEvent::DragLeave:
  case QEvent::Drop:
    if (m_view && watched == m_view->viewport()) {
      stop();
    }
    break;
  default:
    // Every other event, including the ones a widget receives while it is being
    // destroyed, must not read m_view: QPointer's downcast to QAbstractItemView
    // is undefined behaviour once the object's dynamic type is already QWidget.
    break;
  }
  return false;
}

void DragAutoScroller::updateDirection(const QPoint &position) {
  if (!m_view || !m_view->viewport()) {
    return;
  }
  const int height = m_view->viewport()->height();
  if (position.y() < m_edgeMargin) {
    m_direction = -1;
  } else if (position.y() > height - m_edgeMargin) {
    m_direction = 1;
  } else {
    m_direction = 0;
  }

  if (m_direction == 0) {
    m_timer->stop();
  } else if (!m_timer->isActive()) {
    m_timer->start();
  }
}

void DragAutoScroller::stop() {
  m_direction = 0;
  m_timer->stop();
}

}