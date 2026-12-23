#include "search_file_actions.h"

#include <QElapsedTimer>
#include <QString>
#include <QThread>

#include <cerrno>
#include <cstring>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>

extern char **environ;

namespace SearchFileActions {

TrashResult moveToTrash(const QList<QByteArray> &paths) {
  TrashResult result;
  for (const QByteArray &path : paths) {
    QByteArray command = QByteArrayLiteral("trash");
    char *arguments[] = {const_cast<char *>("gio"), command.data(),
                         const_cast<char *>(path.constData()), nullptr};
    pid_t child = -1;
    const int spawnError = posix_spawnp(&child, "gio", nullptr, nullptr, arguments, environ);
    if (spawnError != 0) {
      const QString reason = spawnError == ENOENT
                                 ? QStringLiteral("gio is not installed")
                                 : QString::fromLocal8Bit(std::strerror(spawnError));
      result.failures.append(QStringLiteral("%1: %2").arg(QString::fromUtf8(path), reason));
      continue;
    }

    QElapsedTimer timeout;
    timeout.start();
    int status = 0;
    bool finished = false;
    bool timedOut = false;
    bool waitFailed = false;
    while (!finished) {
      const pid_t waited = waitpid(child, &status, WNOHANG);
      if (waited == child) {
        finished = true;
      } else if (waited < 0 && errno != EINTR) {
        waitFailed = true;
        kill(child, SIGTERM);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        result.failures.append(QStringLiteral("%1: could not wait for gio")
                                   .arg(QString::fromUtf8(path)));
        finished = true;
      } else if (timeout.elapsed() >= 15000) {
        kill(child, SIGTERM);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        timedOut = true;
        finished = true;
      } else {
        QThread::msleep(10);
      }
    }

    if (waitFailed) {
      continue;
    }
    if (!timedOut && !waitFailed && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
      result.trashed.append(path);
    } else if (timedOut) {
      result.failures.append(QStringLiteral("%1: timed out moving to trash")
                                 .arg(QString::fromUtf8(path)));
    } else if (WIFEXITED(status)) {
      result.failures.append(QStringLiteral("%1: gio trash exited with status %2")
                                 .arg(QString::fromUtf8(path))
                                 .arg(WEXITSTATUS(status)));
    } else {
      result.failures.append(QStringLiteral("%1: gio trash failed")
                                 .arg(QString::fromUtf8(path)));
    }
  }
  return result;
}

} // namespace SearchFileActions
