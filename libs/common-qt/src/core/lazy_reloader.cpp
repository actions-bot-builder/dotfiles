#include <common-qt/lazy_reloader.h>

#include <common-qt/debouncer.h>

namespace CommonUi {

LazyReloader::LazyReloader(int delayMs, std::function<void()> reload, QObject *parent)
    : QObject(parent), m_debouncer(new Debouncer(delayMs, this)), m_reload(std::move(reload)) {}

void LazyReloader::trigger() {
  if (!m_debouncer || !m_reload) {
    return;
  }
  m_debouncer->call(m_reload);
}

bool LazyReloader::cancel() {
  return m_debouncer && m_debouncer->cancel();
}

bool LazyReloader::isPending() const {
  return m_debouncer && m_debouncer->isPending();
}

void LazyReloader::setDelay(int delayMs) {
  if (m_debouncer) {
    m_debouncer->setInterval(delayMs);
  }
}

int LazyReloader::delay() const {
  return m_debouncer ? m_debouncer->interval() : 0;
}

}