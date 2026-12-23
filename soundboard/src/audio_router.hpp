#pragma once

#include "soundboard_core.hpp"

#include <QMutex>
#include <QThread>

#include <atomic>
#include <functional>

// Routes MIDI sound mappings to audio output devices.

class AudioRouter final : public QThread {
    Q_OBJECT

public:
    struct CommandResult {
        int exitCode = -1;
        QString standardOutput;
        QString standardError;
    };
    using CommandRunner =
        std::function<CommandResult(const QString &, const QStringList &, int)>;

    explicit AudioRouter(QObject *parent = nullptr);
    explicit AudioRouter(CommandRunner commandRunner, QObject *parent = nullptr);
    ~AudioRouter() override;

    QString destination() const;
    void setDestination(const QString &mode);
    QString ensureAllRoutes();
    QString updateRoutesOnce();
    static void ensureAudioEnvironment();

public slots:
    void stop();

signals:
    void routingActive(bool active);
    void errorMessage(const QString &message);
    void routingMessage(const QString &message);

protected:
    void run() override;

private:
    static CommandResult runCommand(const QString &program, const QStringList &arguments,
                                    int timeoutMs = 10000);
    CommandResult executeCommand(const QString &program, const QStringList &arguments,
                                 int timeoutMs = 10000) const;
    static QString validatePorts(const QString &outputs, const QString &inputs);
    QString ensureAllRoutes(const QString &mode);
    QString ensureLink(const AudioLink &link) const;
    void reportFailure(const QString &error);
    void reportSuccess(bool destinationUpdated);

    mutable QMutex destinationMutex_;
    QString destination_ = QStringLiteral("GAME_SB_VOICE_DISCORD");
    quint64 destinationRevision_ = 0;
    quint64 appliedDestinationRevision_ = 0;
    bool destinationApplied_ = false;
    CommandRunner commandRunner_;
    std::atomic_bool stopping_ = false;
    int failureCount_ = 0;
    bool wasActive_ = false;
    QString lastError_;
};