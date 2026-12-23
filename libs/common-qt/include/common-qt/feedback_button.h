#pragma once

#include <common-qt/style_contract.h>

#include <QPushButton>
#include <QString>
#include <QTimer>

#include <optional>

namespace CommonUi {

/// A button that briefly shows feedback after being clicked.
class FeedbackButton : public QPushButton {
  Q_OBJECT
public:
  explicit FeedbackButton(const QString &text, const QString &feedbackText,
                          int resetTimeoutMs = 1500, QWidget *parent = nullptr);

  QString feedbackText() const { return m_feedbackText; }
  void setFeedbackText(const QString &text);

  /// Delay before the idle text returns; a non-positive value keeps the
  /// feedback until the next click or reset().
  int resetTimeoutMs() const { return m_resetTimeoutMs; }
  void setResetTimeoutMs(int msec);

  bool isShowingFeedback() const { return m_showingFeedback; }

  /// Theme style variant applied while feedback is visible; no value keeps the
  /// idle one.
  void setFeedbackVariant(std::optional<StyleVariant> variant);

public slots:
  /// Shows `text` (the configured feedback text when empty) for `timeoutMs`
  /// (the configured delay when negative).
  void showFeedback(const QString &text = QString(), int timeoutMs = -1);

  /// Restores the idle text and variant immediately.
  void reset();

private:
  void applyVariant(std::optional<StyleVariant> variant);

  QString m_idleText;
  QString m_feedbackText;
  std::optional<StyleVariant> m_feedbackVariant;
  std::optional<StyleVariant> m_idleVariant;
  int m_resetTimeoutMs = 1500;
  int m_idleMinimumWidth = 0;
  bool m_showingFeedback = false;
  QTimer m_resetTimer;
};

}
