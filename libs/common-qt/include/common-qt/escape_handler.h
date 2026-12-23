#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <functional>

class QShortcut;
class QWidget;

namespace CommonUi {

class EscapeHandler : public QObject {
  Q_OBJECT
public:
  struct Options {
    /// First Escape of a sequence; returning true means something was
    /// dismissed, which restarts the double-press window instead of counting
    /// toward the close. May be empty.
    std::function<bool()> onSingleEscape;
    /// Second Escape inside the window. May be empty.
    std::function<void()> onDoubleEscape;
    /// Maximum gap between the two presses, in milliseconds.
    int doubleEscapeTimeoutMs = 600;
  };

  /// Installs on `target`, which owns the returned handler.
  /// Re-installing removes the previous bindings.
  static EscapeHandler *install(QWidget *target, Options options);

  ~EscapeHandler() override;

  QWidget *target() const { return m_target.data(); }

  /// Forgets the current press, e.g. after the window was reactivated.
  void reset();

protected:
  EscapeHandler(QWidget *target, Options options);

private:
  void handleEscape();

  Options m_options;
  QPointer<QWidget> m_target;
  QPointer<QShortcut> m_shortcut;
  QElapsedTimer m_lastEscape;
};

}