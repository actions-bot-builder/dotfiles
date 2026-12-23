#include <common-qt/clipboard.h>

#include "../src/ui/notification_payload.h"

#include <QCoreApplication>
#include <QDBusMessage>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVariantMap>
#include <QtTest>

namespace {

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

  bool wasSet() const { return m_wasSet; }
  const QByteArray &previous() const { return m_previous; }
  void set(const QByteArray &value) { qputenv(m_name.constData(), value); }

private:
  QByteArray m_name;
  bool m_wasSet;
  QByteArray m_previous;
};

} // namespace

/// Neither delivery path is allowed to reach the person running the suite: the
/// CMake environment points D-Bus at a dead socket, and the fallback runs a
/// recording `notify-send` from a temporary PATH.
class NotificationTest : public QObject {
  Q_OBJECT

private slots:
  void postsTheFreedesktopContract();
  void fallsBackToNotifySend();
  void reportsFailureWhenNothingCanDeliver();
};

void NotificationTest::postsTheFreedesktopContract() {
  const QDBusMessage message = CommonUi::Notification::notificationMessage(
      QStringLiteral("mymedia"), QStringLiteral("Scan finished"),
      QStringLiteral("142 files"), QStringLiteral("dialog-information"));

  QCOMPARE(message.service(), QStringLiteral("org.freedesktop.Notifications"));
  QCOMPARE(message.path(), QStringLiteral("/org/freedesktop/Notifications"));
  QCOMPARE(message.interface(), QStringLiteral("org.freedesktop.Notifications"));
  QCOMPARE(message.member(), QStringLiteral("Notify"));

  const QList<QVariant> arguments = message.arguments();
  QCOMPARE(arguments.size(), 8);
  QCOMPARE(arguments.at(0).toString(), QStringLiteral("mymedia"));  // app_name
  QCOMPARE(arguments.at(1).value<uint>(), 0u);                      // replaces_id
  QCOMPARE(arguments.at(2).toString(), QStringLiteral("dialog-information"));  // app_icon
  QCOMPARE(arguments.at(3).toString(), QStringLiteral("Scan finished"));        // summary
  QCOMPARE(arguments.at(4).toString(), QStringLiteral("142 files"));            // body
  QVERIFY(arguments.at(5).value<QStringList>().isEmpty());                     // actions
  QVERIFY(arguments.at(6).value<QVariantMap>().isEmpty());                     // hints
  // -1 leaves the lifetime to the daemon, which is what KNotification's
  // CloseOnTimeout meant; a positive value would override the user's setting.
  QCOMPARE(arguments.at(7).toInt(), -1);
}

void NotificationTest::fallsBackToNotifySend() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString record = directory.filePath(QStringLiteral("arguments"));
  const QString script = directory.filePath(QStringLiteral("notify-send"));

  QFile scriptFile(script);
  QVERIFY(scriptFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
  // Write, then rename, so the test never reads a half-written record.
  scriptFile.write(
      QStringLiteral("#!/bin/sh\nprintf '%s\\n' \"$@\" > \"%1.tmp\"\nmv \"%1.tmp\" \"%1\"\n")
          .arg(record)
          .toUtf8());
  scriptFile.close();
  QVERIFY(QFile::setPermissions(script, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                            QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                            QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                            QFileDevice::ExeOther));

  ScopedEnvironmentVariable path("PATH");
  QByteArray isolatedPath = directory.path().toUtf8();
  if (path.wasSet() && !path.previous().isEmpty()) {
    isolatedPath.append(':');
    isolatedPath.append(path.previous());
  }
  path.set(isolatedPath);
  ScopedEnvironmentVariable forceHelper("COMMON_UI_FORCE_CLIPBOARD_HELPER");
  // The suite runs in test mode, which normally suppresses every helper; the
  // fallback is the behaviour under test here, so opt back in for this case.
  forceHelper.set("1");
  QCOMPARE(QStandardPaths::findExecutable(QStringLiteral("notify-send")), script);

  // The session bus address is a dead socket, so the bus call cannot deliver
  // and sendNotification() has to fall through to the helper.
  QVERIFY(CommonUi::Notification::sendNotification(QStringLiteral("Scan finished"),
                                                   QStringLiteral("142 files")));

  QFile recorded(record);
  QTRY_VERIFY_WITH_TIMEOUT(recorded.exists(), 2000);
  QVERIFY(recorded.open(QIODevice::ReadOnly));
  const QStringList recordedArguments =
      QString::fromUtf8(recorded.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);

  const QString applicationName = QCoreApplication::applicationName().isEmpty()
                                      ? QStringLiteral("common-qt")
                                      : QCoreApplication::applicationName();
  QCOMPARE(recordedArguments,
           CommonUi::Notification::notifySendArguments(
               applicationName, QStringLiteral("Scan finished"), QStringLiteral("142 files"),
               QStringLiteral("dialog-information")));
}

void NotificationTest::reportsFailureWhenNothingCanDeliver() {
  QTemporaryDir emptyDirectory;
  QVERIFY(emptyDirectory.isValid());

  ScopedEnvironmentVariable path("PATH");
  ScopedEnvironmentVariable forceHelper("COMMON_UI_FORCE_CLIPBOARD_HELPER");
  // No notify-send on PATH and no daemon on the dead bus address: the caller
  // must learn that the toast did not happen instead of a silent no-op.
  path.set(emptyDirectory.path().toUtf8());
  forceHelper.set("1");
  QVERIFY(QStandardPaths::findExecutable(QStringLiteral("notify-send")).isEmpty());
  QVERIFY(!CommonUi::Notification::sendNotification(QStringLiteral("title"),
                                                    QStringLiteral("body")));
}

QTEST_MAIN(NotificationTest)
#include "notification_test.moc"
