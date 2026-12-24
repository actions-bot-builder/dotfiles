#include "common-qt/hover_action_controller.h"

#include <common-qt/widgets.h>

namespace CommonUi {

HoverActionController::HoverActionController(QObject *parent) : QObject(parent) {
  m_timer = new QTimer(this);
  m_timer->setSingleShot(true);
  connect(m_timer, &QTimer::timeout, this, &HoverActionController::trigger);
}

HoverActionController::~HoverActionController() = default;

void HoverActionController::setDelayMs(int delayMs) {
  m_delayMs = qMax(0, delayMs);
}

void HoverActionController::watch(QWidget *target) {
  if (target) {
    target->installEventFilter(this);
  }
}

void HoverActionController::start(const QPoint &globalPos) {
  if (m_timer->isActive() && m_cancelHandler) {
    m_cancelHandler();
  }
  m_position = globalPos;
  m_timer->start(m_delayMs);
}

void HoverActionController::cancel() {
  m_timer->stop();
  if (m_cancelHandler) {
    m_cancelHandler();
  }
}

bool HoverActionController::isPending() const {
  return m_timer->isActive();
}

void HoverActionController::trigger() {
  if (m_callback) {
    m_callback(m_position);
  }
}

bool HoverActionController::eventFilter(QObject *watched, QEvent *event) {
  switch (event->type()) {
  case QEvent::Enter:
    start(QCursor::pos());
    break;
  case QEvent::MouseMove:
    if (m_timer->isActive()) {
      start(QCursor::pos());
    }
    break;
  case QEvent::Leave:
  case QEvent::Hide:
  case QEvent::WindowDeactivate:
    cancel();
    break;
  default:
    break;
  }
  return QObject::eventFilter(watched, event);
}

}
