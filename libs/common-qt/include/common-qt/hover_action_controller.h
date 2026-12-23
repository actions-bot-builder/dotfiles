#pragma once

#include <QObject>
#include <QPoint>

#include <functional>
#include <utility>

class QTimer;
class QWidget;

namespace CommonUi {

/// One delayed-hover gesture. `watch()` starts the delay on Enter, restarts it
/// on MouseMove and cancels it on Leave; delegates that already track hover can
/// drive `start()`/`cancel()` themselves. The callback receives the latest
/// global cursor position.
class HoverActionController : public QObject {
  Q_OBJECT
public:
  using Callback = std::function<void(const QPoint &globalPos)>;

  explicit HoverActionController(QObject *parent = nullptr);
  ~HoverActionController() override;

  void setDelayMs(int delayMs);
  int delayMs() const { return m_delayMs; }
  void setCallback(Callback callback) { m_callback = std::move(callback); }
  /// Runs when the gesture is cancelled or restarted, e.g. to hide a tooltip.
  void setCancelHandler(std::function<void()> handler) {
    m_cancelHandler = std::move(handler);
  }

  /// Installs the event filter on `target`, which must outlive this controller.
  void watch(QWidget *target);

  void start(const QPoint &globalPos);
  void cancel();
  bool isPending() const;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void trigger();

  QTimer *m_timer = nullptr;
  int m_delayMs = 500;
  QPoint m_position;
  Callback m_callback;
  std::function<void()> m_cancelHandler;
};

}