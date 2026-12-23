#include "controller.h"
#include "quit_signal.h"

#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <cstdio>

namespace {

void printUsage()
{
    std::fprintf(stderr,
                 "Usage: osd-overlay (--mic | --media) [--show]\n"
                 "  --mic     microphone mute overlay (pipe /tmp/mic_osd_pipe)\n"
                 "  --media   media banner overlay (pipe /tmp/ql_osd_pipe)\n"
                 "  --show    start visible and stay up (debugging)\n");
}

/// Pin the pieces of Qt startup the overlay does not need, unless the user asked otherwise.
///
/// Both are measured, not guessed: without QT_QPA_PLATFORM a stray X11 session makes Qt load
/// the xcb plugin and the banner becomes a normal window, and the default platform style
/// drags in the KDE style plugin, which costs private memory and startup time even though
/// every pixel here is painted by hand.
void applyStartupEnvironment()
{
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "wayland");
    }
    if (!qEnvironmentVariableIsSet("QT_STYLE_OVERRIDE")) {
        qputenv("QT_STYLE_OVERRIDE", "Fusion");
    }
}

} // namespace

int main(int argc, char *argv[])
{
    applyStartupEnvironment();

    QApplication app(argc, argv);
    // Same branding font as every other app in the suite.
    CommonUi::applyBrandingFont(&app);
    QApplication::setApplicationName(QStringLiteral("osd-overlay"));
    QApplication::setApplicationDisplayName(QStringLiteral("OSD Overlay"));
    QApplication::setQuitOnLastWindowClosed(false);

    bool mic = false;
    bool media = false;
    bool forceShow = false;

    for (int index = 1; index < argc; ++index) {
        const QString argument = QString::fromLocal8Bit(argv[index]);
        if (argument == QLatin1String("--mic") || argument == QLatin1String("mic")) {
            mic = true;
        } else if (argument == QLatin1String("--media") || argument == QLatin1String("media")) {
            media = true;
        } else if (argument == QLatin1String("--show") || argument == QLatin1String("--test")) {
            forceShow = true;
        } else if (argument == QLatin1String("-h") || argument == QLatin1String("--help")) {
            printUsage();
            return 0;
        } else {
            std::fprintf(stderr, "osd-overlay: unknown argument '%s'\n", argv[index]);
            printUsage();
            return 2;
        }
    }

    if (mic == media) {
        printUsage();
        return 2;
    }

    installQuitSignalHandlers();

    OsdController controller;
    QString error;
    if (!controller.start(mic ? OsdController::Mode::Mic : OsdController::Mode::Media,
                          forceShow,
                          &error)) {
        std::fprintf(stderr, "osd-overlay: %s\n", qUtf8Printable(error));
        // A second instance is a no-op, not a failure: the caller's message still reaches
        // the overlay that already owns the pipe.
        return error.contains(QLatin1String("already running")) ? 0 : 1;
    }

    return app.exec();
}
