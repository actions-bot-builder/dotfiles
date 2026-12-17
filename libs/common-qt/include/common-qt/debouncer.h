#pragma once

#include <QObject>
#include <QTimer>
#include <functional>

namespace CommonUi {

class Debouncer : public QObject {
  Q_OBJECT
public:
  explicit Debouncer(int intervalMsec, QObject *parent = nullptr);

  void setInterval(int intervalMsec);
  int interval() const { return m_timer.interval(); }
  bool isPending() const { return m_timer.isActive(); }
  void call(std::function<void()> callback);
  bool cancel();

private:
  QTimer m_timer;
  std::function<void()> m_callback;
};

}