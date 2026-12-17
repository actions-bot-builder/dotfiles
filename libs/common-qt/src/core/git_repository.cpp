#include "common-qt/git_repository.h"

#include "common-qt/process_runner.h"

namespace CommonUi {

namespace {

QString describeFailure(const ProcessResult &result) {
  if (!result.started) {
    return result.errorString.isEmpty() ? QStringLiteral("git could not start")
                                        : result.errorString;
  }
  if (result.timedOut) {
    return QStringLiteral("git command timed out");
  }
  QString message = result.standardError.trimmed();
  if (message.isEmpty()) {
    message = QString::fromUtf8(result.standardOutput).trimmed();
  }
  if (message.isEmpty()) {
    message = QStringLiteral("git exited with code %1").arg(result.exitCode);
  }
  return message;
}

}
GitRepository::GitRepository(QString workingDirectory)
    : m_workingDirectory(std::move(workingDirectory)) {}

GitResult GitRepository::run(const QStringList &arguments, int timeoutMs) const {
  QStringList gitArguments{QStringLiteral("-C"), m_workingDirectory};
  gitArguments.append(arguments);

  const ProcessResult result =
      ProcessRunner::runSync(QStringLiteral("git"), gitArguments, timeoutMs);

  GitResult outcome;
  outcome.started = result.started;
  outcome.exitCode = result.timedOut ? -1 : result.exitCode;
  outcome.output = QString::fromUtf8(result.standardOutput).trimmed();
  if (!result.succeeded()) {
    outcome.error = describeFailure(result);
  }
  return outcome;
}

GitResult GitRepository::run(const QStringList &arguments,
                             const ProcessRunner::CancelToken &cancelToken,
                             int timeoutMs) const {
  QStringList gitArguments{QStringLiteral("-C"), m_workingDirectory};
  gitArguments.append(arguments);

  const ProcessResult result = cancelToken
                                   ? ProcessRunner::runSync(QStringLiteral("git"), gitArguments,
                                                            cancelToken, timeoutMs)
                                   : ProcessRunner::runSync(QStringLiteral("git"), gitArguments,
                                                            timeoutMs);

  GitResult outcome;
  outcome.started = result.started;
  outcome.exitCode = result.timedOut ? -1 : result.exitCode;
  outcome.output = QString::fromUtf8(result.standardOutput).trimmed();
  if (!result.succeeded()) {
    outcome.error = result.cancelled ? QStringLiteral("git command cancelled")
                                     : describeFailure(result);
  }
  return outcome;
}

bool GitRepository::isRepository() const {
  const GitResult result =
      run({QStringLiteral("rev-parse"), QStringLiteral("--is-inside-work-tree")},
          5000);
  return result.succeeded() && result.output == QStringLiteral("true");
}

bool GitRepository::hasRemote(const QString &remote) const {
  const GitResult result =
      run({QStringLiteral("remote"), QStringLiteral("get-url"), remote}, 5000);
  return result.succeeded() && !result.output.isEmpty();
}

QString GitRepository::headRevision(QString *error) const {
  const GitResult result =
      run({QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
  if (!result.succeeded()) {
    if (error) {
      *error = result.error;
    }
    return {};
  }
  return result.output;
}

GitResult GitRepository::pullRebase(int timeoutMs) const {
  return run({QStringLiteral("pull"), QStringLiteral("--rebase"),
              QStringLiteral("--autostash")},
             timeoutMs);
}

GitResult GitRepository::push(int timeoutMs) const {
  return run({QStringLiteral("push")}, timeoutMs);
}

GitResult GitRepository::add(const QStringList &relativePaths) const {
  QStringList arguments{QStringLiteral("add"), QStringLiteral("--")};
  arguments.append(relativePaths);
  return run(arguments);
}

GitResult GitRepository::commit(const QStringList &relativePaths,
                                const QString &message) const {
  QStringList arguments{QStringLiteral("commit"), QStringLiteral("-m"), message,
                        QStringLiteral("--")};
  arguments.append(relativePaths);
  return run(arguments);
}

}
