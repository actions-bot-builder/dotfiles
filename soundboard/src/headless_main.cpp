#include "audio_router.hpp"
#include "soundboard_core.hpp"

#include <QCoreApplication>
#include <QLocalServer>
#include <QLocalSocket>

namespace {
const QString kSocketName = QStringLiteral("midi-soundboard-singleton");

bool notifyExistingInstance()
{
    QLocalSocket socket;
    socket.connectToServer(kSocketName);
    if (!socket.waitForConnected(500))
        return false;
    socket.write("HIDDEN");
    socket.waitForBytesWritten(500);
    socket.disconnectFromServer();
    return true;
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    application.setApplicationName(QStringLiteral("midi-soundboard"));
    if (notifyExistingInstance())
        return 0;

    AppConfig config;
    ConfigStore::load(ConfigStore::defaultPath(), config);
    QLocalServer server;
    QLocalServer::removeServer(kSocketName);
    if (!server.listen(kSocketName))
        return 1;

    AudioRouter router;
    router.setDestination(config.destinationSink);
    QObject::connect(&server, &QLocalServer::newConnection, &application, [&] {
        while (QLocalSocket *socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::readyRead, &application, [&, socket] {
                const QByteArray message = socket->readAll();
                if (message == "GUI") {
                    socket->write("SHUTDOWN_ACK");
                    socket->waitForBytesWritten(500);
                    application.quit();
                } else if (message == "HIDDEN") {
                    socket->write("KEEP_ALIVE");
                    socket->flush();
                }
                socket->disconnectFromServer();
            });
        }
    });

    router.start();
    const int result = application.exec();
    router.stop();
    return result;
}