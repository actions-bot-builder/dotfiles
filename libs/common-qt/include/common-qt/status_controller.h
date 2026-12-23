#pragma once

#include <QColor>
#include <QObject>
#include <QString>
#include <QTimer>

#include "common-qt/theme.h"

class QLabel;

namespace CommonUi {

/// Drives a status label: temporary coloured messages that revert to a default
/// text, with one timer per label so a burst of updates cannot leave a stale
/// revert behind (as chained `QTimer::singleShot` callbacks do).
class StatusController : public QObject {
  Q_OBJECT
public:
  /// The colour a message is shown in, so a host can treat warnings and errors
  /// differently from ordinary progress text.
  enum class Severity { Neutral, Success, Warning, Error };

  /// Only overrides the label's colour, one role per severity.
  explicit StatusController(QLabel *label, QObject *parent = nullptr);

  /// `base` carries the label's typography (size, weight, monospace); the
  /// controller only ever overrides the colour, one role per severity. Pass a
  /// TextStyle such as `{ColorRole::SecondaryText, FontScale::Xs, true}`
  /// instead of a stylesheet: the label then follows the theme like every other
  /// piece of text.
  StatusController(QLabel *label, const TextStyle &base, QObject *parent = nullptr);

  /// Sets the idle text. It only replaces what the label shows when no
  /// message is up, so a list refresh cannot wipe a success or warning.
  void setDefaultText(const QString &text);
  QString defaultText() const { return m_defaultText; }

  /// A non-positive `timeoutMs` keeps the message up until the next one.
  void showSuccess(const QString &text, int timeoutMs = 3000);
  void showError(const QString &text, int timeoutMs = 5000);
  void showWarning(const QString &text, int timeoutMs = 4000);
  void showNeutral(const QString &text, int timeoutMs = 0);

  /// Restores the default text and colour immediately.
  void revert();

signals:
  /// Every message, including its severity, so the host can reveal a status
  /// bar for warnings and errors only.
  void messageShown(Severity severity);
  /// The message was dismissed or timed out and the idle text is back.
  void reverted();

private:
  void show(const QString &text, Severity severity, int timeoutMs);
  void apply(const QString &text, ColorRole role);

  QLabel *m_label = nullptr;
  QTimer m_revertTimer;
  TextStyle m_base;
  QString m_defaultText;
  bool m_messageVisible = false;
  quint64 m_messageSequence = 0;
};

}
