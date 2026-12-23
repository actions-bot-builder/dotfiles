#include "common-qt/escape_handler.h"

#include <common-qt/widgets.h>

namespace CommonUi {

EscapeHandler::EscapeHandler(QWidget *target, Options options)
    : QObject(target), m_options(std::move(options)), m_target(target) {
  auto *shortcut = new QShortcut(QKeySequence(Qt::Key_Escape), target);
  shortcut->setObjectName(QStringLiteral("commonUiEscapeHandler"));
  connect(shortcut, &QShortcut::activated, this, &EscapeHandler::handleEscape);
  m_shortcut = shortcut;
}

EscapeHandler::~EscapeHandler() {
  delete m_shortcut;
}

EscapeHandler *EscapeHandler::install(QWidget *target, Options options) {
  if (!target) {
    return nullptr;
  }

  if (auto *existing = target->findChild<EscapeHandler *>(
          QString(), Qt::FindDirectChildrenOnly)) {
    delete existing;
  }

  return new EscapeHandler(target, std::move(options));
}

void EscapeHandler::reset() { m_lastEscape.invalidate(); }

void EscapeHandler::handleEscape() {
  if (m_lastEscape.isValid() &&
      m_lastEscape.elapsed() <= m_options.doubleEscapeTimeoutMs) {
    reset();
    if (m_options.onDoubleEscape) {
      m_options.onDoubleEscape();
    }
    return;
  }

  m_lastEscape.start();
  if (m_options.onSingleEscape && m_options.onSingleEscape()) {
    // A press that dismissed something must not prime the close.
    reset();
  }
}

}