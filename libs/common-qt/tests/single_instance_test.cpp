#include <common-qt/single_instance.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QtTest>

namespace {

class ScopedEmptyRuntimeDirectory {
public:
  ScopedEmptyRuntimeDirectory()
      : m_wasSet(qEnvironmentVariableIsSet("XDG_RUNTIME_DIR")),
        m_previous(qgetenv("XDG_RUNTIME_DIR")) {
    qputenv("XDG_RUNTIME_DIR", "");
  }

  ~ScopedEmptyRuntimeDirectory() {
    m_wasSet ? qputenv("XDG_RUNTIME_DIR", m_previous)
             : qunsetenv("XDG_RUNTIME_DIR");
  }

private:
  bool m_wasSet;
  QByteArray m_previous;
};

} // namespace

class SingleInstanceTest : public QObject {
  Q_OBJECT

private slots:
  void hasPreviousWithoutServerReturnsFalse();
  void activation();
  void stopListeningLetsTheNextLaunchStart();
  void quitReleasesTheSocketBeforeTheShutdownHandlersRun();
  void stoppedInstanceIgnoresActivations();
  void buffersSplitActivationFrames();
  void responderAnswersRequests();
  void emptyRuntimeDirectoryUsesTemporaryLockPath();

private:
  static QString uniqueAppId(const QString &suffix) {
    return QStringLiteral("common-qt-test-%1-%2")
        .arg(QCoreApplication::applicationPid())
        .arg(suffix);
  }
};

void SingleInstanceTest::hasPreviousWithoutServerReturnsFalse() {
  CommonUi::SingleInstance client(uniqueAppId(QStringLiteral("none")));
  QVERIFY(!client.hasPrevious());
}

void SingleInstanceTest::activation() {
  for (const QString &payload : {QString(), QStringLiteral("mpv")}) {
    const QString appId = uniqueAppId(QStringLiteral("activation"));
    CommonUi::SingleInstance server(appId);
    int activations = 0;
    QString received;
    QVERIFY(server.listen([&](const QString &text) {
      ++activations;
      received = text;
    }));

    CommonUi::SingleInstance client(appId);
    QVERIFY(client.hasPrevious(payload));

    // Qt never emits readyRead() for a connection closed without data, so an
    // empty launch must still activate the running window.
    QTRY_COMPARE(received, payload);
    QTRY_COMPARE(activations, 1);
  }
}

// A relaunch during shutdown must not be handed to the dying process: once it
// stops listening, the next launch has to become the primary instance.
void SingleInstanceTest::stopListeningLetsTheNextLaunchStart() {
  const QString appId = uniqueAppId(QStringLiteral("stop"));
  CommonUi::SingleInstance first(appId);
  int activations = 0;
  QVERIFY(first.listen([&](const QString &) { ++activations; }));
  QVERIFY(first.isListening());

  first.stopListening();
  QVERIFY(!first.isListening());
  // Idempotent: called from aboutToQuit after the app may have stopped it.
  first.stopListening();

  CommonUi::SingleInstance second(appId);
  QVERIFY(!second.hasPrevious());
  QVERIFY(second.listen([&](const QString &) { ++activations; }));
  QCOMPARE(activations, 0);
}

// A relaunch that arrives while the old process is still draining its shutdown
// handlers must start a new instance. listen() has to release the socket on
// aboutToQuit, before those handlers run, which the direct invocation here
// checks: once the signal is emitted the socket is already gone.
void SingleInstanceTest::quitReleasesTheSocketBeforeTheShutdownHandlersRun() {
  const QString appId = uniqueAppId(QStringLiteral("quit"));
  CommonUi::SingleInstance server(appId);
  QVERIFY(server.listen([](const QString &) {}));
  QVERIFY(server.isListening());

  QVERIFY(QMetaObject::invokeMethod(QCoreApplication::instance(), "aboutToQuit"));
  QVERIFY(!server.isListening());

  CommonUi::SingleInstance relaunch(appId);
  QVERIFY(!relaunch.hasPrevious());
  QVERIFY(relaunch.listen([](const QString &) {}));
}

void SingleInstanceTest::stoppedInstanceIgnoresActivations() {
  const QString appId = uniqueAppId(QStringLiteral("ignore"));
  CommonUi::SingleInstance server(appId);
  int activations = 0;
  QVERIFY(server.listen([&](const QString &) { ++activations; }));
  server.stopListening();

  // The socket file is gone, so a client cannot even connect.
  CommonUi::SingleInstance client(appId);
  QVERIFY(!client.hasPrevious(QStringLiteral("activate")));
  QCOMPARE(activations, 0);
}

void SingleInstanceTest::buffersSplitActivationFrames() {
  const QString appId = uniqueAppId(QStringLiteral("split-frame"));
  CommonUi::SingleInstance server(appId);
  QString received;
  int activations = 0;
  QVERIFY(server.listen([&](const QString &payload) {
    received = payload;
    ++activations;
  }));

  QLocalSocket client;
  client.connectToServer(appId + QStringLiteral("-singleton"));
  QVERIFY(client.waitForConnected(500));
  client.write("LAU");
  QVERIFY(client.waitForBytesWritten(500));
  QTest::qWait(50);
  QCOMPARE(activations, 0);

  client.write("NCH\n");
  QVERIFY(client.waitForBytesWritten(500));
  QTRY_COMPARE(received, QStringLiteral("LAUNCH"));
  QTRY_COMPARE(activations, 1);
  client.disconnectFromServer();
}

void SingleInstanceTest::responderAnswersRequests() {
  const QString appId = uniqueAppId(QStringLiteral("responder"));
  CommonUi::SingleInstance server(appId);
  int activations = 0;
  QVERIFY(server.listen([&](const QString &) { ++activations; },
                        [](const QString &payload) -> std::optional<QString> {
                          if (payload == QStringLiteral("PING")) {
                            return QStringLiteral("PONG");
                          }
                          return std::nullopt;
                        }));

  QLocalSocket request;
  request.connectToServer(appId + QStringLiteral("-singleton"));
  QVERIFY(request.waitForConnected(500));
  request.write("PING\n");
  QVERIFY(request.waitForBytesWritten(500));
  // QTRY spins the event loop, which is also what lets the in-process server
  // read the request and answer it.
  QTRY_VERIFY(request.bytesAvailable() > 0);
  QCOMPARE(QString::fromUtf8(request.readAll()), QStringLiteral("PONG"));
  request.disconnectFromServer();

  // A request is answered, not treated as a launch.
  QCOMPARE(activations, 0);

  // Anything the responder declines falls through to window activation.
  CommonUi::SingleInstance launcher(appId);
  QVERIFY(launcher.hasPrevious(QStringLiteral("LAUNCH")));
  QTRY_COMPARE(activations, 1);
}

void SingleInstanceTest::emptyRuntimeDirectoryUsesTemporaryLockPath() {
  ScopedEmptyRuntimeDirectory runtimeEnvironment;
  const QString runtimeDirectory =
      QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
  if (!runtimeDirectory.isEmpty()) {
    QSKIP("Qt resolves a runtime directory despite an empty XDG_RUNTIME_DIR");
  }

  const QString appId = uniqueAppId(QStringLiteral("empty-runtime"));
  const QString lockPath = QDir(QDir::tempPath()).filePath(appId + QStringLiteral(".lock"));
  QFile::remove(lockPath);
  {
    CommonUi::SingleInstance instance(appId);
    QVERIFY(instance.listen([](const QString &) {}));
    QVERIFY(QFileInfo::exists(lockPath));
  }
  QVERIFY(!QFileInfo::exists(lockPath));
}

QTEST_GUILESS_MAIN(SingleInstanceTest)
#include "single_instance_test.moc"
