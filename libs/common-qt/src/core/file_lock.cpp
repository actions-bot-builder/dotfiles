#include <common-qt/file_lock.h>

#include <common-qt/prelude.h>

#include <cerrno>
#include <utility>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace CommonUi {
namespace {

#ifdef Q_OS_UNIX
int openLockFile(const QString &path) {
  if (path.trimmed().isEmpty()) {
    return -1;
  }
  const QFileInfo info(path);
  if (!QDir().mkpath(info.absolutePath())) {
    return -1;
  }
  return ::open(QFile::encodeName(path).constData(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
}
#endif

}
FileLock::FileLock(const QString &path, bool blocking) {
#ifdef Q_OS_UNIX
  const int fd = openLockFile(path);
  if (fd < 0) {
    return;
  }
  const int flags = blocking ? LOCK_EX : (LOCK_EX | LOCK_NB);
  int result = 0;
  do {
    result = ::flock(fd, flags);
  } while (result != 0 && errno == EINTR);
  if (result != 0) {
    ::close(fd);
    return;
  }
  m_fd = fd;
#else
  if (path.trimmed().isEmpty()) {
    return;
  }
  if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
    return;
  }
  m_lockFile = std::make_unique<QLockFile>(path);
  m_lockFile->setStaleLockTime(0);
  if (!m_lockFile->tryLock(blocking ? -1 : 0)) {
    m_lockFile.reset();
  }
#endif
}

FileLock::FileLock(FileLock &&other) noexcept
    : m_fd(other.m_fd), m_lockFile(std::move(other.m_lockFile)) {
  other.m_fd = -1;
}

FileLock &FileLock::operator=(FileLock &&other) noexcept {
  if (this != &other) {
    release();
    m_fd = other.m_fd;
    m_lockFile = std::move(other.m_lockFile);
    other.m_fd = -1;
  }
  return *this;
}

FileLock::~FileLock() { release(); }

void FileLock::release() {
#ifdef Q_OS_UNIX
  if (m_fd >= 0) {
    ::flock(m_fd, LOCK_UN);
    ::close(m_fd);
  }
#else
  if (m_lockFile) {
    m_lockFile->unlock();
    m_lockFile.reset();
  }
#endif
  m_fd = -1;
}

}
