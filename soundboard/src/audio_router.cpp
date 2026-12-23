#include "audio_router.hpp"

#include <common-qt/prelude.h>

namespace {
constexpr int kCheckIntervalMs = 1000;
constexpr int kFailureAlertAfter = 5;

QString linkLabel(const AudioLink &link)
{
    return link.first + QStringLiteral(" -> ") + link.second;
}
} // namespace

AudioRouter::AudioRouter(QObject *parent)
    : QThread(parent)
{
}

AudioRouter::AudioRouter(CommandRunner commandRunner, QObject *parent)
    : QThread(parent)
    , commandRunner_(std::move(commandRunner))
{
}

AudioRouter::~AudioRouter()
{
    stop();
}

QString AudioRouter::destination() const
{
    const QMutexLocker lock(&destinationMutex_);
    return destination_;
}

void AudioRouter::setDestination(const QString &mode)
{
    {
        const QMutexLocker lock(&destinationMutex_);
        if (destination_ == mode)
            return;
        destination_ = mode;
        ++destinationRevision_;
    }
    failureCount_ = 0;
    lastError_.clear();
    emit routingMessage(QStringLiteral("Updating soundboard virtual-microphone route..."));
}

AudioRouter::CommandResult AudioRouter::runCommand(const QString &program,
                                                   const QStringList &arguments,
                                                   int timeoutMs)
{
    QProcess process;
    process.start(program, arguments, QIODevice::ReadOnly);
    if (!process.waitForStarted(timeoutMs))
        return {-1, {}, process.errorString()};
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished();
        return {-1, QString::fromUtf8(process.readAllStandardOutput()),
                QStringLiteral("%1 timed out").arg(program)};
    }
    return {process.exitCode(), QString::fromUtf8(process.readAllStandardOutput()),
            QString::fromUtf8(process.readAllStandardError())};
}

AudioRouter::CommandResult AudioRouter::executeCommand(const QString &program,
                                                       const QStringList &arguments,
                                                       int timeoutMs) const
{
    return commandRunner_ ? commandRunner_(program, arguments, timeoutMs)
                          : runCommand(program, arguments, timeoutMs);
}

QString AudioRouter::validatePorts(const QString &outputs, const QString &inputs)
{
    static const QStringList requiredOutputs{
        QStringLiteral("easyeffects_source:capture_FL"),
        QStringLiteral("easyeffects_source:capture_FR"),
        QStringLiteral("Soundboard_Sink:monitor_FL"),
        QStringLiteral("Soundboard_Sink:monitor_FR")};
    static const QStringList requiredInputs{
        QStringLiteral("Virtual_Mic_Sink:playback_FL"),
        QStringLiteral("Virtual_Mic_Sink:playback_FR"),
        QStringLiteral("Game_Voice_Mic_Sink:playback_FL"),
        QStringLiteral("Game_Voice_Mic_Sink:playback_FR"),
        QStringLiteral("easyeffects_sink:playback_FL"),
        QStringLiteral("easyeffects_sink:playback_FR")};
    QStringList missing;
    for (const QString &port : requiredOutputs) {
        if (!outputs.contains(port))
            missing.append(port);
    }
    for (const QString &port : requiredInputs) {
        if (!inputs.contains(port))
            missing.append(port);
    }
    return missing.isEmpty()
               ? QString{}
               : QStringLiteral("Required PipeWire ports are unavailable: %1")
                     .arg(missing.join(QStringLiteral(", ")));
}

QString AudioRouter::ensureLink(const AudioLink &link) const
{
    const CommandResult result = executeCommand(QStringLiteral("pw-link"),
                                                {link.first, link.second});
    if (result.exitCode == 0)
        return {};
    const QString detail = (result.standardError + result.standardOutput).trimmed();
    if (detail.contains(QStringLiteral("exist"), Qt::CaseInsensitive)
        || detail.contains(QStringLiteral("already"), Qt::CaseInsensitive))
        return {};
    return QStringLiteral("Could not link %1: %2")
        .arg(linkLabel(link), detail.isEmpty() ? QString::number(result.exitCode) : detail);
}

QString AudioRouter::ensureAllRoutes()
{
    return ensureAllRoutes(destination());
}

QString AudioRouter::ensureAllRoutes(const QString &mode)
{
    const CommandResult outputs = executeCommand(QStringLiteral("pw-link"),
                                                 {QStringLiteral("-o")});
    const CommandResult inputs = executeCommand(QStringLiteral("pw-link"),
                                                {QStringLiteral("-i")});
    if (outputs.exitCode != 0)
        return outputs.standardError.trimmed().isEmpty()
                   ? QStringLiteral("pw-link -o failed")
                   : outputs.standardError.trimmed();
    if (inputs.exitCode != 0)
        return inputs.standardError.trimmed().isEmpty()
                   ? QStringLiteral("pw-link -i failed")
                   : inputs.standardError.trimmed();
    if (const QString error = validatePorts(outputs.standardOutput, inputs.standardOutput);
        !error.isEmpty())
        return error;

    const CommandResult linksResult = executeCommand(QStringLiteral("pw-link"),
                                                     {QStringLiteral("-l")});
    if (linksResult.exitCode != 0)
        return linksResult.standardError.trimmed().isEmpty()
                   ? QStringLiteral("pw-link -l failed")
                   : linksResult.standardError.trimmed();

    const QVector<AudioLink> active = parseActiveLinks(linksResult.standardOutput);
    const QVector<AudioLink> required = requiredLinks(mode);
    for (const AudioLink &managed : allManagedLinks()) {
        if (stopping_)
            return QStringLiteral("Routing was stopped.");
        if (active.contains(managed) && !required.contains(managed))
            executeCommand(QStringLiteral("pw-link"),
                           {QStringLiteral("-d"), managed.first, managed.second});
    }
    for (const AudioLink &needed : required) {
        if (stopping_)
            return QStringLiteral("Routing was stopped.");
        if (!active.contains(needed)) {
            const QString error = ensureLink(needed);
            if (!error.isEmpty())
                return error;
        }
    }
    return {};
}

QString AudioRouter::updateRoutesOnce()
{
    QString mode;
    quint64 revision = 0;
    {
        const QMutexLocker lock(&destinationMutex_);
        mode = destination_;
        revision = destinationRevision_;
    }

    const QString error = ensureAllRoutes(mode);
    if (!error.isEmpty()) {
        reportFailure(error);
        return error;
    }

    bool destinationUpdated = false;
    {
        const QMutexLocker lock(&destinationMutex_);
        if (revision == destinationRevision_
            && (!destinationApplied_ || appliedDestinationRevision_ != revision)) {
            destinationApplied_ = true;
            appliedDestinationRevision_ = revision;
            destinationUpdated = true;
        }
    }
    reportSuccess(destinationUpdated);
    return {};
}

void AudioRouter::reportFailure(const QString &error)
{
    ++failureCount_;
    lastError_ = error;
    if (failureCount_ < kFailureAlertAfter) {
        emit routingMessage(
            QStringLiteral("Audio route changed; repairing automatically (%1/%2)...")
                .arg(failureCount_)
                .arg(kFailureAlertAfter));
        return;
    }
    if (wasActive_) {
        wasActive_ = false;
        emit routingActive(false);
    }
    if (failureCount_ == kFailureAlertAfter)
        emit errorMessage(QStringLiteral("Audio routing could not be repaired automatically. ")
                          + error);
}

void AudioRouter::reportSuccess(bool destinationUpdated)
{
    const bool recovered = !wasActive_ || failureCount_ > 0;
    failureCount_ = 0;
    lastError_.clear();
    if (!wasActive_) {
        wasActive_ = true;
        emit routingActive(true);
    }
    if (destinationUpdated)
        emit routingMessage(QStringLiteral("Audio routing updated."));
    else if (recovered)
        emit routingMessage(
            QStringLiteral("Audio routing is active and follows the current output device."));
}

void AudioRouter::run()
{
    stopping_ = false;
    failureCount_ = 0;
    wasActive_ = false;
    ensureAudioEnvironment();
    while (!stopping_) {
        if (!stopping_)
            updateRoutesOnce();
        for (int elapsed = 0; elapsed < kCheckIntervalMs && !stopping_; elapsed += 50)
            msleep(50);
    }
    if (wasActive_)
        emit routingActive(false);
}

void AudioRouter::stop()
{
    stopping_ = true;
    if (isRunning() && !wait(4000)) {
        requestInterruption();
        wait(1000);
    }
}

void AudioRouter::ensureAudioEnvironment()
{
    const CommandResult sinks = runCommand(QStringLiteral("pactl"),
                                           {QStringLiteral("list"), QStringLiteral("short"),
                                            QStringLiteral("sinks")},
                                           5000);
    if (!sinks.standardOutput.contains(QStringLiteral("Game_Voice_Mic_Sink"))) {
        runCommand(QStringLiteral("pactl"),
                   {QStringLiteral("load-module"), QStringLiteral("module-null-sink"),
                    QStringLiteral("sink_name=Game_Voice_Mic_Sink"),
                    QStringLiteral("sink_properties=device.description=Game Voice Mic")},
                   5000);
    }

    const CommandResult sources = runCommand(QStringLiteral("pactl"),
                                             {QStringLiteral("list"), QStringLiteral("short"),
                                              QStringLiteral("sources")},
                                             5000);
    for (const QString &line : sources.standardOutput.split(QLatin1Char('\n'))) {
        if (line.contains(QStringLiteral("AmazonBasics"))
            || line.contains(QStringLiteral("alsa_input.usb"))) {
            const QStringList parts = line.simplified().split(QLatin1Char(' '));
            if (parts.size() >= 2)
                runCommand(QStringLiteral("pactl"),
                           {QStringLiteral("set-default-source"), parts.at(1)}, 5000);
            break;
        }
    }

    static const QStringList monitors{
        QStringLiteral("Game_Voice_Mic_Sink:monitor_FL"),
        QStringLiteral("Game_Voice_Mic_Sink:monitor_FR"),
        QStringLiteral("Virtual_Mic_Sink:monitor_FL"),
        QStringLiteral("Virtual_Mic_Sink:monitor_FR")};
    static const QStringList easyEffectsInputs{
        QStringLiteral("ee_sie_equalizer:input_FL"),
        QStringLiteral("ee_sie_equalizer:input_FR")};
    for (const QString &monitor : monitors) {
        for (const QString &input : easyEffectsInputs)
            runCommand(QStringLiteral("pw-link"),
                       {QStringLiteral("-d"), monitor, input}, 2000);
    }

    runCommand(QStringLiteral("wpctl"),
               {QStringLiteral("set-mute"), QStringLiteral("@DEFAULT_AUDIO_SOURCE@"),
                QStringLiteral("0")},
               5000);
    runCommand(QStringLiteral("wpctl"),
               {QStringLiteral("set-volume"), QStringLiteral("@DEFAULT_AUDIO_SOURCE@"),
                QStringLiteral("1.0")},
               5000);

    static const QStringList targets{QStringLiteral("Game_Voice_Mic_Sink"),
                                     QStringLiteral("Virtual_Mic_Sink"),
                                     QStringLiteral("Virtual_Mic_Source"),
                                     QStringLiteral("Game_Voice_Mic_Sink.monitor"),
                                     QStringLiteral("Virtual_Mic_Sink.monitor")};
    for (const QString &target : targets) {
        runCommand(QStringLiteral("pactl"),
                   {QStringLiteral("set-sink-mute"), target, QStringLiteral("0")}, 5000);
        runCommand(QStringLiteral("pactl"),
                   {QStringLiteral("set-sink-volume"), target, QStringLiteral("100%")}, 5000);
        runCommand(QStringLiteral("pactl"),
                   {QStringLiteral("set-source-mute"), target, QStringLiteral("0")}, 5000);
        runCommand(QStringLiteral("pactl"),
                   {QStringLiteral("set-source-volume"), target, QStringLiteral("100%")}, 5000);
    }
}