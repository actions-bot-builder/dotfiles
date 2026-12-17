#pragma once

#include <QObject>

#include <functional>

namespace CommonUi {

class Debouncer;

/// Restarts a single-shot timer on every trigger(), so a burst of scroll or
/// resize events yields one reload. The timer's lifetime and the "already
/// queued" check stay out of the view.
class LazyReloader : public QObject {
  Q_OBJECT
public:
  explicit LazyReloader(int delayMs, std::function<void()> reload,
                        QObject *parent = nullptr);

  void trigger();
  bool cancel();
  bool isPending() const;

  void setDelay(int delayMs);
  int delay() const;

private:
  Debouncer *m_debouncer = nullptr;
  std::function<void()> m_reload;
};

}