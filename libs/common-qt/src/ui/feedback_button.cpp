#include <common-qt/feedback_button.h>

#include <common-qt/theme.h>

#include <QStyle>

namespace CommonUi {

FeedbackButton::FeedbackButton(const QString &text, const QString &feedbackText,
                               int resetTimeoutMs, QWidget *parent)
    : QPushButton(text, parent), m_idleText(text), m_feedbackText(feedbackText),
      m_resetTimeoutMs(resetTimeoutMs) {
  m_resetTimer.setSingleShot(true);
  connect(&m_resetTimer, &QTimer::timeout, this, &FeedbackButton::reset);
  connect(this, &QPushButton::clicked, this, [this]() { showFeedback(); });
}

void FeedbackButton::setFeedbackText(const QString &text) {
  m_feedbackText = text;
  if (m_showingFeedback) {
    setText(text);
  }
}

void FeedbackButton::setResetTimeoutMs(int msec) {
  m_resetTimeoutMs = msec;
  if (m_showingFeedback) {
    if (m_resetTimeoutMs > 0) {
      m_resetTimer.start(m_resetTimeoutMs);
    } else {
      m_resetTimer.stop();
    }
  }
}

void FeedbackButton::setFeedbackVariant(std::optional<StyleVariant> variant) {
  m_feedbackVariant = variant;
}

void FeedbackButton::showFeedback(const QString &text, int timeoutMs) {
  if (!m_showingFeedback) {
    m_idleVariant = styleVariant(this);
    m_idleMinimumWidth = minimumWidth();
    m_showingFeedback = true;
    // Keep the button's width: a shorter or longer result label must not move
    // the toolbar around it.
    setMinimumWidth(qMax(m_idleMinimumWidth, width()));
  }

  setText(text.isEmpty() ? m_feedbackText : text);
  applyVariant(m_feedbackVariant);

  const int delay = timeoutMs >= 0 ? timeoutMs : m_resetTimeoutMs;
  m_resetTimer.stop();
  if (delay > 0) {
    m_resetTimer.start(delay);
  }
}

void FeedbackButton::reset() {
  m_resetTimer.stop();
  if (!m_showingFeedback) {
    return;
  }
  m_showingFeedback = false;
  setText(m_idleText);
  setMinimumWidth(m_idleMinimumWidth);
  applyVariant(m_idleVariant);
}

void FeedbackButton::applyVariant(std::optional<StyleVariant> variant) {
  if (variant) {
    setStyleVariant(this, *variant);
  } else {
    clearStyleVariant(this);
  }
}

}
