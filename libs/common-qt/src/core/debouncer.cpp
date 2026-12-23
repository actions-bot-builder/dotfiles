#include "common-qt/debouncer.h"

#include <utility>

namespace CommonUi {

Debouncer::Debouncer(int intervalMsec, QObject *parent) : QObject(parent) {
  m_timer.setSingleShot(true);
  setInterval(intervalMsec);
  connect(&m_timer, &QTimer::timeout, this, [this]() {
    auto callback = std::move(m_callback);
    m_callback = {};
    if (callback) {
      callback();
    }
  });
}

void Debouncer::setInterval(int intervalMsec) {
  m_timer.setInterval(qMax(0, intervalMsec));
  if (m_timer.interval() == 0) {
    cancel();
  }
}

void Debouncer::call(std::function<void()> callback) {
  m_callback = std::move(callback);
  if (m_timer.interval() == 0) {
    // No delay to wait for: run the callback now instead of arming a timer.
    // cancel() would clear the callback, so stop the timer directly.
    m_timer.stop();
    auto immediateCallback = std::move(m_callback);
    m_callback = {};
    if (immediateCallback) {
      immediateCallback();
    }
    return;
  }
  m_timer.start();
}

bool Debouncer::cancel() {
  const bool wasPending = m_timer.isActive();
  m_timer.stop();
  m_callback = {};
  return wasPending;
}

}