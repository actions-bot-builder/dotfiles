#pragma once

#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QDebug>

namespace CommonUi {

/// True when `environmentVariable` is present and non-empty. Cheap enough to
/// guard optional work in a hot path.
bool perfLoggingEnabled(const char *environmentVariable);

/// Scoped instrumentation for hot paths. When enabled, the destructor logs
/// `<label>: <ms>ms key=value ...` to the `commonui.perf` category.
///
/// Each caller chooses its opt-in variable (for example, `MYMEDIA_PERF=1`), so
/// one process keeps one switch. A disabled timer still starts a QElapsedTimer.
class PerfTimer {
public:
  PerfTimer(const char *label, const char *environmentVariable);
  PerfTimer(const PerfTimer &) = delete;
  PerfTimer &operator=(const PerfTimer &) = delete;
  ~PerfTimer();

  /// Appends one `key=value` pair to the log line. Ignored when disabled.
  void detail(const QString &key, const QVariant &value);

  qint64 elapsedMs() const { return m_timer.elapsed(); }

private:
  QString m_label;
  QElapsedTimer m_timer;
  QStringList m_details;
  bool m_enabled = false;
};

} // namespace CommonUi
