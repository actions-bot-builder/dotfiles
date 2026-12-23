#pragma once

#include <QtCore/qtsan_impl.h>

#include <utility>

namespace CommonUi::detail {

// Qt's queue publishes the callable under an internal lock. Make that
// handoff visible when TSan instruments our code but the Qt library is stock.
template <typename Callable> class QtQueuedCallable {
public:
  explicit QtQueuedCallable(Callable callable) : m_callable(std::move(callable)) {
    QtTsan::futexRelease(this);
  }

  QtQueuedCallable(QtQueuedCallable &&other) : m_callable(std::move(other.m_callable)) {
    QtTsan::futexRelease(this);
  }

  ~QtQueuedCallable() { QtTsan::futexAcquire(this); }

  void operator()() {
    QtTsan::futexAcquire(this);
    m_callable();
  }

private:
  Callable m_callable;
};

}