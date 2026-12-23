#include <common-qt/perf_timer.h>

#include <QtTest>

#include <QRegularExpression>

namespace {

QStringList g_messages;

class ScopedEnvironmentVariable {
public:
  explicit ScopedEnvironmentVariable(const char *name)
      : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)), m_previous(qgetenv(name)) {}

  ~ScopedEnvironmentVariable() {
    if (m_wasSet) {
      qputenv(m_name.constData(), m_previous);
    } else {
      qunsetenv(m_name.constData());
    }
  }

  ScopedEnvironmentVariable(const ScopedEnvironmentVariable &) = delete;
  ScopedEnvironmentVariable &operator=(const ScopedEnvironmentVariable &) = delete;

  void set(const QByteArray &value) { qputenv(m_name.constData(), value); }
  void unset() { qunsetenv(m_name.constData()); }

private:
  QByteArray m_name;
  bool m_wasSet;
  QByteArray m_previous;
};

void captureMessage(QtMsgType, const QMessageLogContext &, const QString &message) {
  g_messages.append(message);
}

} // namespace

class PerfTimerTest : public QObject {
  Q_OBJECT

private slots:
  void init();

  void switchFollowsTheEnvironment();
  void disabledTimerStaysSilent();
  void enabledTimerLogsLabelAndDetails();
};

void PerfTimerTest::init() {
  g_messages.clear();
}

void PerfTimerTest::switchFollowsTheEnvironment() {
  ScopedEnvironmentVariable perfMode("COMMON_QT_TEST_PERF");
  perfMode.unset();
  QVERIFY(!CommonUi::perfLoggingEnabled("COMMON_QT_TEST_PERF"));
  perfMode.set("1");
  QVERIFY(CommonUi::perfLoggingEnabled("COMMON_QT_TEST_PERF"));
}

void PerfTimerTest::disabledTimerStaysSilent() {
  ScopedEnvironmentVariable perfMode("COMMON_QT_TEST_PERF");
  perfMode.unset();
  const QtMessageHandler previous = qInstallMessageHandler(captureMessage);
  {
    CommonUi::PerfTimer timer("disabled.scope", "COMMON_QT_TEST_PERF");
    timer.detail("rows", 3);
  }
  qInstallMessageHandler(previous);

  QVERIFY(g_messages.isEmpty());
}

void PerfTimerTest::enabledTimerLogsLabelAndDetails() {
  ScopedEnvironmentVariable perfMode("COMMON_QT_TEST_PERF");
  perfMode.set("1");

  const QtMessageHandler previous = qInstallMessageHandler(captureMessage);
  {
    CommonUi::PerfTimer timer("enabled.scope", "COMMON_QT_TEST_PERF");
    timer.detail("rows", 42);
    timer.detail("mode", QStringLiteral("sorted"));
  }
  qInstallMessageHandler(previous);

  QCOMPARE(g_messages.size(), 1);
  const QString &line = g_messages.constFirst();
  QVERIFY2(line.contains(QStringLiteral("enabled.scope")), qPrintable(line));
  QVERIFY2(line.contains(QStringLiteral("rows=42")), qPrintable(line));
  QVERIFY2(line.contains(QStringLiteral("mode=sorted")), qPrintable(line));
  QVERIFY2(line.contains(QRegularExpression(QStringLiteral("\\b\\d+ ms"))), qPrintable(line));
}

QTEST_MAIN(PerfTimerTest)
#include "perf_timer_test.moc"
