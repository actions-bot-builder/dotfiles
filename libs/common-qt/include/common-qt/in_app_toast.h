#pragma once

#include <QFrame>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QtGlobal>

class QLabel;
class QEvent;

namespace CommonUi {

enum class ToastSeverity {
  Neutral,
  Success,
  Warning,
  Error,
};

/// A non-modal notification rendered inside a host window and dismissed after
/// a short delay. Repeated neutral posts update the existing neutral toast;
/// stacked posts stay visible alongside other active notifications.
class InAppToast final : public QFrame {
  Q_OBJECT
public:
  /// Posts a neutral toast at the host window's bottom-right corner. A repeated
  /// neutral post updates the existing neutral toast. Returns nullptr when the
  /// host is missing or both text fields are empty. Non-positive durations use
  /// the four-second default; longer durations are capped at one minute.
  static InAppToast *post(QWidget *host, const QString &title, const QString &message,
                          int durationMs = 4000);

  /// Posts a severity-coloured toast without replacing any active toast.
  static InAppToast *postStacked(QWidget *host, const QString &title,
                                 const QString &message, ToastSeverity severity,
                                 int durationMs = 4000);

  QString titleText() const { return m_title; }
  QString messageText() const { return m_message; }
  ToastSeverity severity() const { return m_severity; }

  /// Closes the toast immediately.
  void dismiss();

signals:
  void dismissed(InAppToast *toast);

protected:
  void paintEvent(QPaintEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  explicit InAppToast(QWidget *host);
  void setContent(const QString &title, const QString &message,
                  ToastSeverity severity);
  void present(int durationMs);
  void fitToHost();
  static void repositionForHost(QWidget *host);

  QPointer<QWidget> m_host;
  QLabel *m_iconLabel = nullptr;
  QLabel *m_titleLabel = nullptr;
  QLabel *m_messageLabel = nullptr;
  QString m_title;
  QString m_message;
  ToastSeverity m_severity = ToastSeverity::Neutral;
  QTimer m_timer;
  quint64 m_order = 0;
  bool m_stackable = false;
  bool m_dismissing = false;
};

} // namespace CommonUi
