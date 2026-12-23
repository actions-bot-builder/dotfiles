#pragma once

#include <common-qt/path_utils.h>

#include <QDateTime>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QString>
#include <sys/time.h>

#include <utility>

namespace CommonUi {

namespace PathUtils {

/// Explicitly sets the file modification time using direct utimes() and QFile::setFileTime fallback.
inline bool setFileModificationTime(const QString &filePath, const QDateTime &mtime) {
  if (!mtime.isValid() || filePath.isEmpty()) {
    return false;
  }
  const QByteArray pathEncoded = QFile::encodeName(filePath);
  qint64 epochSec = mtime.toSecsSinceEpoch();
  qint64 usec = mtime.toMSecsSinceEpoch() % 1000 * 1000;
  if (usec < 0) {
    // Keep both fields non-negative for timestamps before the epoch.
    usec += 1000000;
    --epochSec;
  }
  struct timeval tv[2];
  tv[0].tv_sec = static_cast<time_t>(epochSec);
  tv[0].tv_usec = static_cast<suseconds_t>(usec);
  tv[1] = tv[0];
  if (utimes(pathEncoded.constData(), tv) == 0) {
    return true;
  }
  QFile file(filePath);
  if (file.open(QIODevice::ReadWrite)) {
    return file.setFileTime(mtime, QFileDevice::FileModificationTime);
  }
  return false;
}

}
/// RAII guard that records a file's modification time on construction and
/// restores it on destruction unless dismiss() is called.
class FileMtimeGuard {
public:
  explicit FileMtimeGuard(QString filePath)
      : m_filePath(std::move(filePath)) {
    if (!m_filePath.isEmpty()) {
      const QFileInfo fi(m_filePath);
      m_originalMtime = fi.lastModified();
    }
  }

  ~FileMtimeGuard() {
    if (m_active && m_originalMtime.isValid() && !m_filePath.isEmpty()) {
      PathUtils::setFileModificationTime(m_filePath, m_originalMtime);
    }
  }

  FileMtimeGuard(const FileMtimeGuard &) = delete;
  FileMtimeGuard &operator=(const FileMtimeGuard &) = delete;

  FileMtimeGuard(FileMtimeGuard &&other) noexcept
      : m_filePath(std::move(other.m_filePath)),
        m_originalMtime(other.m_originalMtime),
        m_active(other.m_active) {
    other.m_active = false;
  }

  FileMtimeGuard &operator=(FileMtimeGuard &&other) noexcept {
    if (this != &other) {
      if (m_active && m_originalMtime.isValid() && !m_filePath.isEmpty()) {
        PathUtils::setFileModificationTime(m_filePath, m_originalMtime);
      }
      m_filePath = std::move(other.m_filePath);
      m_originalMtime = other.m_originalMtime;
      m_active = other.m_active;
      other.m_active = false;
    }
    return *this;
  }

  void dismiss() { m_active = false; }
  QDateTime originalMtime() const { return m_originalMtime; }

private:
  QString m_filePath;
  QDateTime m_originalMtime;
  bool m_active = true;
};

}