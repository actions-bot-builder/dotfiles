#include "main_window.hpp"
#include "styles.hpp"

#include <common-qt/ui.h>
#include <common-qt/window_chrome.h>

#include <common-qt/widgets.h>
#include <QLocalSocket>
#include <QTextStream>

#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>

namespace {
const QString kSocketName = QStringLiteral("midi-soundboard-singleton");

void installLogging()
{
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &,
                              const QString &message) {
        QFile file(QStringLiteral("/tmp/midi-soundboard.log"));
        if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            QTextStream stream(&file);
            stream << "[midi-soundboard] " << message << '\n';
        }
        if (type == QtFatalMsg)
            std::abort();
    });
}

bool sendIpc(const QByteArray &message, QByteArray *response = nullptr)
{
    QLocalSocket socket;
    socket.connectToServer(kSocketName);
    if (!socket.waitForConnected(500))
        return false;
    socket.write(message);
    socket.waitForBytesWritten(500);
    if (socket.waitForReadyRead(1000) && response)
        *response = socket.readAll();
    socket.disconnectFromServer();
    return true;
}

bool hasArgument(const QStringList &arguments, const QString &argument)
{
    return arguments.contains(argument);
}

bool runHeadlessCompanion()
{
    const QString executable = QFileInfo(QStringLiteral("/proc/self/exe")).symLinkTarget();
    if (executable.isEmpty())
        return false;
    const QByteArray companion = QFileInfo(executable)
                                     .dir()
                                     .filePath(QStringLiteral("midi-soundboard-router"))
                                     .toLocal8Bit();
    execl(companion.constData(), companion.constData(), nullptr);
    return false;
}
} // namespace

int main(int argc, char **argv)
{
    const QStringList arguments = [&] {
        QStringList result;
        for (int index = 1; index < argc; ++index)
            result.append(QString::fromLocal8Bit(argv[index]));
        return result;
    }();

    prctl(PR_SET_NAME, "midi-soundboard", 0, 0, 0);
    qputenv("PULSE_APP_NAME", "midi-soundboard");
    qputenv("ALSA_PLUGIN_APPLICATION_NAME", "midi-soundboard");
    qputenv("PIPEWIRE_PROPS",
            R"({"application.name":"midi-soundboard","media.name":"midi-soundboard"})");
    qputenv("PIPEWIRE_NODE", "Soundboard_Sink");
    qputenv("PW_NODE", "Soundboard_Sink");
    std::signal(SIGINT, SIG_DFL);
    installLogging();

    if (hasArgument(arguments, QStringLiteral("--hidden")))
        return runHeadlessCompanion() ? 0 : 1;

    QApplication application(argc, argv);
    // Same theme as the other native apps, so inputs, buttons and lists share one
    // look and one set of heights.
    CommonUi::applyTheme(&application, applicationExtraRules());
    CommonUi::enableThemedApplicationWindowChrome(&application);
    CommonUi::applyBrandingFont(&application);
    application.setApplicationName(QStringLiteral("midi-soundboard"));
    application.setDesktopFileName(QStringLiteral("midi-soundboard"));
    CommonUi::setApplicationIcon(&application, QStringLiteral("midi-soundboard"));

    const QList<QPair<QString, QByteArray>> commands{
        {QStringLiteral("--toggle-single"), QByteArrayLiteral("TOGGLE_SINGLE")},
        {QStringLiteral("--toggle-dest"), QByteArrayLiteral("TOGGLE_DEST")},
        {QStringLiteral("--cycle-profile"), QByteArrayLiteral("CYCLE_PROFILE")}};
    for (const auto &[argument, message] : commands) {
        if (hasArgument(arguments, argument) && sendIpc(message))
            return 0;
    }

    QByteArray response;
    if (sendIpc(QByteArrayLiteral("GUI"), &response)
        && response != QByteArrayLiteral("SHUTDOWN_ACK"))
        return 0;

    // The socket is the window's IPC channel, so it lives here instead of in
    // MainWindow: the shared class owns the handover, the shutdown race and the
    // reply to a launcher that is only asking to bring the GUI up.
    CommonUi::SingleInstance singleInstance(QStringLiteral("midi-soundboard"));
    MainWindow window;
    CommonUi::enableThemedWindowChrome(&window);
    singleInstance.listen(
        [&window](const QString &) {
            window.showNormal();
            window.raise();
            window.activateWindow();
        },
        [&window](const QString &payload) -> std::optional<QString> {
            if (payload == QLatin1String("GUI")) {
                window.showNormal();
                window.raise();
                window.activateWindow();
                return QStringLiteral("KEEP_ALIVE");
            }
            if (payload == QLatin1String("HIDDEN")) {
                return QStringLiteral("KEEP_ALIVE");
            }
            if (payload == QLatin1String("TOGGLE_SINGLE")) {
                window.toggleSingleInstance();
                return QStringLiteral("OK");
            }
            if (payload == QLatin1String("TOGGLE_DEST")) {
                window.toggleDestination();
                return QStringLiteral("OK");
            }
            if (payload == QLatin1String("CYCLE_PROFILE")) {
                window.cycleProfile();
                return QStringLiteral("OK");
            }
            return std::nullopt;
        });
    window.show();
    return application.exec();
}
