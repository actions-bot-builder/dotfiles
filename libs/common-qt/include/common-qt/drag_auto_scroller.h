#pragma once

#include <QObject>
#include <QPointer>

class QAbstractItemView;
class QTimer;

namespace CommonUi {

/// Auto-scrolls an item view while a drag hovers near its top or bottom edge.
class DragAutoScroller : public QObject {
  Q_OBJECT

public:
  /// Attaches a scroller to `view`'s viewport. Returns the scroller, owned by
  /// the view. Calling it twice returns the existing one.
  static DragAutoScroller *install(QAbstractItemView *view);

  /// Distance from the viewport edge, in pixels, where scrolling starts.
  void setEdgeMargin(int margin);
  int edgeMargin() const { return m_edgeMargin; }

  /// Scrollbar units moved per timer tick.
  void setStep(int step);
  int step() const { return m_step; }

  /// Timer interval in milliseconds.
  void setInterval(int intervalMs);
  int interval() const { return m_intervalMs; }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  explicit DragAutoScroller(QAbstractItemView *view);

  void updateDirection(const QPoint &position);
  void stop();

  QPointer<QAbstractItemView> m_view;
  QTimer *m_timer = nullptr;
  int m_direction = 0;
  int m_edgeMargin = 50;
  int m_step = 18;
  int m_intervalMs = 35;
};

}