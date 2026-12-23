#pragma once

#include <common-qt/small_button.h>
#include <common-qt/style_contract.h>
#include <QString>
#include <QTimer>

#include <optional>

namespace CommonUi {

/// A button for two-step destructive actions.
class ConfirmButton : public SmallButton {
  Q_OBJECT
public:
  explicit ConfirmButton(const QString &text, const QString &confirmText,
                         int confirmTimeoutMs = 3000, QWidget *parent = nullptr);

  QString confirmText() const { return m_confirmText; }
  void setConfirmText(const QString &text);

  /// Auto-revert delay; a non-positive value keeps the confirmation until the
  /// next click or reset().
  int confirmTimeoutMs() const { return m_confirmTimeoutMs; }
  void setConfirmTimeoutMs(int msec);

  bool isConfirming() const { return m_confirming; }

  /// Value passed back with confirmedWithContext(); lets one button serve a
  /// changing target (the selected row) without rewiring the signal.
  QString context() const { return m_context; }
  void setContext(const QString &context) { m_context = context; }

  /// Theme style variant applied while confirming; no value keeps the idle one.
  /// Defaults to Danger.
  void setConfirmVariant(std::optional<StyleVariant> variant);
  std::optional<StyleVariant> confirmVariant() const { return m_confirmVariant; }

public slots:
  void reset();

signals:
  void confirmed();
  /// confirmed() plus the context set for this click.
  void confirmedWithContext(const QString &context);

private:
  void handleClicked();
  void applyVariant(std::optional<StyleVariant> variant);

  QString m_idleText;
  QString m_confirmText;
  std::optional<StyleVariant> m_confirmVariant = StyleVariant::Danger;
  QString m_context;
  std::optional<StyleVariant> m_idleVariant;
  int m_confirmTimeoutMs = 3000;
  int m_idleMinimumWidth = 0;
  bool m_confirming = false;
  QTimer m_revertTimer;
};

}
