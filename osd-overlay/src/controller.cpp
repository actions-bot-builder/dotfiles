#include "controller.h"
#include <common-qt/prelude.h>
#include <common-qt/widgets.h>

#include "media_command.h"
#include "media_osd.h"
#include "mic_osd.h"
#include "pipe_source.h"
#include "quit_signal.h"


namespace {

/// The banner is on screen for at most 800 ms plus a 300 ms fade, so about a second after the
/// last keystroke there is nothing left to display. Quitting then keeps the process's private
/// memory out of the picture between keystrokes; the cost is one spawn per burst.
constexpr int kMediaIdleMs = 1500;

/// The mute square may only vanish with the process once its fade-out had time to finish.
/// While the microphone really is muted the process stays: showing that is the whole job.
constexpr int kMicIdleMs = 1000;

/// How quickly a TERM is turned into an orderly exit (see quit_signal.h).
constexpr int kShutdownPollMs = 100;

} // namespace

OsdController::OsdController(QObject *parent)
    : QObject(parent)
{
}

bool OsdController::start(Mode mode, bool forceShow, QString *error)
{
    mode_ = mode;
    forceShow_ = forceShow;

    const QString pipePath = mode == Mode::Mic ? QStringLiteral("/tmp/mic_osd_pipe")
                                               : QStringLiteral("/tmp/ql_osd_pipe");
    const QString lockPath = mode == Mode::Mic ? QStringLiteral("/tmp/mic_osd.lock")
                                               : QStringLiteral("/tmp/ql_osd.lock");

    pipe_ = new PipeSource(pipePath, lockPath, this);
    if (!pipe_->start(error)) {
        return false;
    }

    connect(pipe_, &PipeSource::lineReceived, this, [this](const QString &line) {
        if (mode_ == Mode::Mic) {
            handleMicLine(line);
        } else {
            handleMediaLine(line);
        }
    });

    idleTimer_ = new QTimer(this);
    idleTimer_->setSingleShot(true);
    idleTimer_->setInterval(mode == Mode::Mic ? kMicIdleMs : kMediaIdleMs);
    connect(idleTimer_, &QTimer::timeout, qApp, &QCoreApplication::quit);

    shutdownTimer_ = new QTimer(this);
    shutdownTimer_->setInterval(kShutdownPollMs);
    connect(shutdownTimer_, &QTimer::timeout, this, [this]() {
        if (quitRequested.load(std::memory_order_relaxed)) {
            // Returning from exec() destroys the controller, and with it the pipe source,
            // which unlinks the pipe and releases the lock.
            shutdownTimer_->stop();
            QCoreApplication::quit();
        }
    });
    shutdownTimer_->start();

    for (QScreen *screen : QGuiApplication::screens()) {
        if (mode == Mode::Mic) {
            auto *window = new MicOsd(screen);
            micWindows_.append(window);
            window->show();
        } else {
            mediaWindows_.append(new MediaOsd(screen));
        }
    }

    if (mode == Mode::Mic) {
        // setMicMuted() arms the idle timer when there is nothing to display; a muted
        // microphone cancels it because the square has to stay on screen.
        setMicMuted(forceShow || queryMicMuted());
    } else if (!forceShow_) {
        idleTimer_->start();
    }

    return true;
}

void OsdController::setMicMuted(bool muted)
{
    for (MicOsd *window : std::as_const(micWindows_)) {
        window->setMuted(muted);
    }

    if (forceShow_) {
        return;
    }
    if (muted) {
        idleTimer_->stop();
    } else {
        idleTimer_->start();
    }
}

void OsdController::handleMicLine(const QString &line)
{
    const QString command = line.trimmed().toUpper();
    if (command == QLatin1String("MUTED") || command == QLatin1String("1")
        || command == QLatin1String("TRUE")) {
        setMicMuted(true);
    } else if (command == QLatin1String("UNMUTED") || command == QLatin1String("0")
               || command == QLatin1String("FALSE")) {
        setMicMuted(false);
    }
}

void OsdController::handleMediaLine(const QString &line)
{
    const MediaCommand command = parseMediaCommand(line);
    if (command.type == MediaCommand::Type::None) {
        return;
    }

    if (!forceShow_) {
        idleTimer_->start();
    }

    for (MediaOsd *window : std::as_const(mediaWindows_)) {
        if (command.type == MediaCommand::Type::Song) {
            window->updateSong(command.title, command.artist, command.artUrl);
        } else {
            window->updateSeek(command.timeText,
                               command.title,
                               command.artist,
                               command.hasProgress,
                               command.progress,
                               command.artUrl);
        }
    }
}

bool OsdController::queryMicMuted()
{
    QProcess process;
    process.start(QStringLiteral("wpctl"),
                  {QStringLiteral("get-volume"), QStringLiteral("@DEFAULT_AUDIO_SOURCE@")});
    if (!process.waitForFinished(2000)) {
        return false;
    }
    const QString output = QString::fromLocal8Bit(process.readAllStandardOutput());
    return output.contains(QLatin1String("[MUTED]"));
}
