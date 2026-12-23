#include "pipe_source.h"
#include <common-qt/prelude.h>


#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

/// How long a relaunch waits for a dying instance to drop the lock and its pipe.
/// The shell helpers poll for the pipe for about a second before giving up, so this
/// has to stay clearly below that: 12 x 50 ms.
constexpr int kLockAttempts = 12;
constexpr auto kLockRetry = std::chrono::milliseconds(50);

/// Poll period of the reader thread. `poll()` wakes immediately when a writer pushes
/// data, so this only bounds how long shutdown takes.
constexpr int kPollTimeoutMs = 100;

constexpr int kReadChunkSize = 4096;

} // namespace

PipeSource::PipeSource(QString path, QString lockPath, QObject *parent)
    : QObject(parent)
    , path_(std::move(path))
    , lockPath_(std::move(lockPath))
{
}

PipeSource::~PipeSource()
{
    running_ = false;
    if (reader_) {
        if (!reader_->wait(kPollTimeoutMs * 10)) {
            reader_->terminate();
            reader_->wait();
        }
        delete reader_;
        reader_ = nullptr;
    }

    if (pipeFd_ >= 0) {
        ::close(pipeFd_);
        pipeFd_ = -1;
    }
    if (ownsPipe_) {
        ::unlink(QFile::encodeName(path_).constData());
        ownsPipe_ = false;
    }
    // The lock file itself is left in place: the lock lives on the descriptor, and
    // deleting the path would let a starting instance lock a different inode than a
    // running one.
    if (lockFd_ >= 0) {
        ::close(lockFd_);
        lockFd_ = -1;
    }
}

bool PipeSource::acquireLock(QString *error)
{
    const QByteArray nativeLock = QFile::encodeName(lockPath_);

    // O_RDWR because fcntl record locks are granted for reading *and* writing.
    lockFd_ = ::open(nativeLock.constData(), O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (lockFd_ < 0) {
        *error = QStringLiteral("Could not open %1: %2")
                     .arg(lockPath_, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }

    // Unlike QLockFile, a POSIX record lock (what the Python renderers take with
    // fcntl.lockf) needs no pid file and no stale-lock heuristic: the kernel drops it as
    // soon as the owner exits, however it exits.
    struct flock writeLock {};
    writeLock.l_type = F_WRLCK;
    writeLock.l_whence = SEEK_SET;

    for (int attempt = 0; attempt < kLockAttempts; ++attempt) {
        if (::fcntl(lockFd_, F_SETLK, &writeLock) == 0) {
            return true;
        }
        if (errno != EAGAIN && errno != EACCES) {
            *error = QStringLiteral("Could not lock %1: %2")
                         .arg(lockPath_, QString::fromLocal8Bit(std::strerror(errno)));
            return false;
        }
        QThread::msleep(static_cast<unsigned long>(kLockRetry.count()));
    }

    *error = QStringLiteral("OSD already running. Exiting.");
    return false;
}

bool PipeSource::start(QString *error)
{
    if (!acquireLock(error)) {
        return false;
    }

    const QByteArray nativePath = QFile::encodeName(path_);
    ::unlink(nativePath.constData());
    if (::mkfifo(nativePath.constData(), 0666) != 0) {
        *error = QStringLiteral("Could not create %1: %2")
                     .arg(path_, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    ::chmod(nativePath.constData(), 0666);

    // O_RDWR keeps the reader alive across writer open/close cycles: with O_RDONLY the
    // descriptor sees EOF and hangs up every time a helper closes the pipe.
    pipeFd_ = ::open(nativePath.constData(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (pipeFd_ < 0) {
        *error = QStringLiteral("Could not open %1: %2")
                     .arg(path_, QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    ownsPipe_ = true;

    running_ = true;
    reader_ = QThread::create([this]() { readLoop(); });
    reader_->setObjectName(QStringLiteral("osd-pipe-reader"));
    reader_->start();
    return true;
}

void PipeSource::readLoop()
{
    QByteArray buffer;
    char chunk[kReadChunkSize];

    while (running_) {
        struct pollfd watch {};
        watch.fd = pipeFd_;
        watch.events = POLLIN;

        const int ready = ::poll(&watch, 1, kPollTimeoutMs);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        if (ready == 0 || !(watch.revents & POLLIN)) {
            continue;
        }

        const ssize_t count = ::read(pipeFd_, chunk, sizeof(chunk));
        if (count <= 0) {
            continue;
        }

        buffer.append(chunk, static_cast<int>(count));
        int newline = buffer.indexOf('\n');
        while (newline >= 0) {
            const QString line = QString::fromUtf8(buffer.left(newline)).trimmed();
            buffer.remove(0, newline + 1);
            if (!line.isEmpty()) {
                emit lineReceived(line);
            }
            newline = buffer.indexOf('\n');
        }
    }
}
