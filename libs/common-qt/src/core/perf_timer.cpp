#include <common-qt/perf_timer.h>

namespace CommonUi {

namespace {
QLoggingCategory &perfCategory() {
  // QtInfoMsg, not the default QtDebugMsg: the timer logs at info level, and a
  // category whose default severity filters it out would make the opt-in
  // switch appear broken.
  static QLoggingCategory category("commonui.perf", QtInfoMsg);
  return category;
}
} // namespace

bool perfLoggingEnabled(const char *environmentVariable) {
  return !qEnvironmentVariableIsEmpty(environmentVariable);
}

PerfTimer::PerfTimer(const char *label, const char *environmentVariable)
    : m_label(QString::fromUtf8(label)), m_enabled(perfLoggingEnabled(environmentVariable)) {
  m_timer.start();
  // A disabled timer still starts, so elapsedMs() stays meaningful to a caller
  // that always measures and only sometimes logs.
}

PerfTimer::~PerfTimer() {
  if (m_enabled) {
    qCInfo(perfCategory()).noquote() << m_label << m_timer.elapsed() << "ms" << m_details.join(' ');
  }
}

void PerfTimer::detail(const QString &key, const QVariant &value) {
  if (m_enabled) {
    m_details.append(QStringLiteral("%1=%2").arg(key, value.toString()));
  }
}

} // namespace CommonUi
