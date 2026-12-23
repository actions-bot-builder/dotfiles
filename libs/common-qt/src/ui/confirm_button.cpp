#include <common-qt/confirm_button.h>

#include <common-qt/theme.h>

#include <QStyle>

namespace CommonUi {

ConfirmButton::ConfirmButton(const QString &text, const QString &confirmText,
                             int confirmTimeoutMs, QWidget *parent)
    : SmallButton(text, parent), m_idleText(text), m_confirmText(confirmText),
      m_confirmTimeoutMs(confirmTimeoutMs) {
  m_revertTimer.setSingleShot(true);
  connect(&m_revertTimer, &QTimer::timeout, this, &ConfirmButton::reset);
  connect(this, &QPushButton::clicked, this, &ConfirmButton::handleClicked);
}

void ConfirmButton::setConfirmText(const QString &text) {
  m_confirmText = text;
  if (m_confirming) {
    setText(text);
  }
}

void ConfirmButton::setConfirmTimeoutMs(int msec) {
  m_confirmTimeoutMs = msec;
  if (m_confirming) {
    if (m_confirmTimeoutMs > 0) {
      m_revertTimer.start(m_confirmTimeoutMs);
    } else {
      m_revertTimer.stop();
    }
  }
}

void ConfirmButton::setConfirmVariant(std::optional<StyleVariant> variant) {
  m_confirmVariant = variant;
  if (m_confirming) {
    applyVariant(m_confirmVariant);
  }
}

void ConfirmButton::handleClicked() {
  if (m_confirming) {
    reset();
    emit confirmed();
    emit confirmedWithContext(m_context);
    return;
  }

  m_confirming = true;
  m_idleVariant = styleVariant(this);
  m_idleMinimumWidth = minimumWidth();

  const int idleWidth = qMax(width(), sizeHint().width());
  setText(m_confirmText);
  // Columns and toolbars are laid out around the button: freezing its width
  // keeps a longer confirmation label from nudging its neighbours.
  setMinimumWidth(qMax(m_idleMinimumWidth, qMax(idleWidth, sizeHint().width())));
  applyVariant(m_confirmVariant);

  if (m_confirmTimeoutMs > 0) {
    m_revertTimer.start(m_confirmTimeoutMs);
  }
}

void ConfirmButton::reset() {
  m_revertTimer.stop();
  if (!m_confirming) {
    return;
  }
  m_confirming = false;
  setText(m_idleText);
  setMinimumWidth(m_idleMinimumWidth);
  applyVariant(m_idleVariant);
}

void ConfirmButton::applyVariant(std::optional<StyleVariant> variant) {
  if (variant) {
    setStyleVariant(this, *variant);
  } else {
    clearStyleVariant(this);
  }
}

}
