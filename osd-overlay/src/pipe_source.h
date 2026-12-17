#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <atomic>

class QThread;

/// Reads newline-delimited commands from the named pipe used by the shell helpers.
///
/// The pipe and a lock file keep the historical paths (`/tmp/mic_osd_pipe`,
/// `/tmp/mic_osd.lock`, ...), so the shell renderers and this binary are interchangeable.
///
/// Reading happens on a dedicated thread that blocks in `poll()` on the pipe. Qt's
/// `QSocketNotifier` cannot be used here: it is level-triggered through the event
/// dispatcher's own epoll set, and a pipe held open with `O_RDWR` (which is what keeps the
/// reader alive across writer open/close cycles) never reports hang-up, so the notifier
/// stops firing and commands are silently dropped.
class PipeSource : public QObject
{
    Q_OBJECT

public:
    PipeSource(QString path, QString lockPath, QObject *parent = nullptr);
    ~PipeSource() override;

    /// Takes the singleton lock, creates the pipe and starts the reader thread.
    bool start(QString *error);

signals:
    /// Emitted from the reader thread; the connection to the controller is queued.
    void lineReceived(const QString &line);

private:
    /// Body of the reader thread; its buffer is thread-local by construction.
    void readLoop();

    bool acquireLock(QString *error);

    QString path_;
    QString lockPath_;

    /// Kept open for the whole lifetime: the advisory lock belongs to the file
    /// descriptor, so closing it (or being killed) releases it.
    int lockFd_ = -1;
    int pipeFd_ = -1;
    /// Only this process's own pipe may be unlinked at exit.
    bool ownsPipe_ = false;
    QThread *reader_ = nullptr;
    std::atomic<bool> running_{false};
};
