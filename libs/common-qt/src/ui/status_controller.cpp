#include "common-qt/status_controller.h"

#include <QLabel>

#include "common-qt/theme.h"

namespace CommonUi {

namespace {

// The ink role behind each severity: the lighter end of each accent, so the
// text stays readable on the surface it sits on.
ColorRole severityRole(StatusController::Severity severity) {
  switch (severity) {
  case StatusController::Severity::Success:
    return ColorRole::SuccessText;
  case StatusController::Severity::Error:
    return ColorRole::ErrorText;
  case StatusController::Severity::Warning:
    return ColorRole::WarningText;
  case StatusController::Severity::Neutral:
    break;
  }
  return ColorRole::SecondaryText;
}

}
StatusController::StatusController(QLabel *label, QObject *parent)
    : StatusController(label, TextStyle{}, parent) {}

StatusController::StatusController(QLabel *label, const TextStyle &base, QObject *parent)
    : QObject(parent), m_label(label), m_base(base) {
  m_revertTimer.setSingleShot(true);
  connect(&m_revertTimer, &QTimer::timeout, this, &StatusController::revert);
}

void StatusController::setDefaultText(const QString &text) {
  m_defaultText = text;
  // A message that is still counting down outranks the idle text: a list
  // refresh must not wipe the report of an action the user just took. The
  // running timer reverts to this new text when it expires.
  if (m_messageVisible) {
    return;
  }
  revert();
}

void StatusController::showSuccess(const QString &text, int timeoutMs) {
  show(text, Severity::Success, timeoutMs);
}

void StatusController::showError(const QString &text, int timeoutMs) {
  show(text, Severity::Error, timeoutMs);
}

void StatusController::showWarning(const QString &text, int timeoutMs) {
  show(text, Severity::Warning, timeoutMs);
}

void StatusController::showNeutral(const QString &text, int timeoutMs) {
  show(text, Severity::Neutral, timeoutMs);
}

void StatusController::revert() {
  ++m_messageSequence;
  m_revertTimer.stop();
  m_messageVisible = false;
  apply(m_defaultText, severityRole(Severity::Neutral));
  emit reverted();
}

void StatusController::show(const QString &text, Severity severity, int timeoutMs) {
  const quint64 sequence = ++m_messageSequence;
  m_revertTimer.stop();
  m_messageVisible = true;
  apply(text, severityRole(severity));
  emit messageShown(severity);
  // A messageShown handler can synchronously display a newer message. Its
  // timeout owns the label now, so this older call must not restart the timer.
  if (m_messageSequence != sequence) {
    return;
  }
  if (timeoutMs > 0) {
    m_revertTimer.start(timeoutMs);
  }
}

void StatusController::apply(const QString &text, ColorRole role) {
  if (!m_label) {
    return;
  }
  // The severity is the only thing that changes as messages come and go; the
  // typography is the base style's, and both are resolved by the theme.
  setTextStyle(m_label, {role, m_base.scale, m_base.bold, m_base.monospace});
  m_label->setText(text);
}

}
