#pragma once

#include <QLockFile>
#include <QString>

#include <memory>

namespace CommonUi {

/// Advisory cross-process lock (`flock(2)` on Unix, `QLockFile` elsewhere). Locking
/// `<file>.lock` serializes read-modify-write operations; callers must check
/// `held()` before proceeding.

class FileLock {
public:
  FileLock() = default;
  /// Takes `path` (creating parent directories), blocking unless `blocking` is
  /// false, in which case failure is reported by `held() == false`.
  explicit FileLock(const QString &path, bool blocking = true);
  ~FileLock();

  FileLock(const FileLock &) = delete;
  FileLock &operator=(const FileLock &) = delete;
  FileLock(FileLock &&other) noexcept;
  FileLock &operator=(FileLock &&other) noexcept;

  [[nodiscard]] bool held() const {
    return m_fd >= 0 || (m_lockFile && m_lockFile->isLocked());
  }
  /// Unlocks now; the destructor then does nothing.
  void release();

private:
  int m_fd = -1;
  std::unique_ptr<QLockFile> m_lockFile;
};

}
