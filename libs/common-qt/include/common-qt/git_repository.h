#pragma once

#include <common-qt/process_runner.h>

#include <QString>
#include <QStringList>

#include <utility>

namespace CommonUi {

/// GUI-free wrapper around the git commands used by desktop apps. Calls are
/// synchronous and should run on a worker thread.

struct GitResult {
  bool started = false;
  int exitCode = -1;
  QString output;
  QString error;

  bool succeeded() const { return started && exitCode == 0; }
};

/// Thin, GUI-free wrapper around the git commands the desktop apps need.
///
/// Synchronous by design: safe from a worker thread. Widget-free, so the sync
/// workflow is testable in a plain QCoreApplication.
class GitRepository {
public:
  explicit GitRepository(QString workingDirectory);

  const QString &workingDirectory() const { return m_workingDirectory; }

  /// Runs `git -C <dir> <arguments>` and captures both output channels.
  GitResult run(const QStringList &arguments, int timeoutMs = 60000) const;
  /// Cancellable variant for worker threads whose owner may be shutting down.
  GitResult run(const QStringList &arguments,
                const ProcessRunner::CancelToken &cancelToken,
                int timeoutMs = 60000) const;

  bool isRepository() const;
  bool hasRemote(const QString &remote = QStringLiteral("origin")) const;

  /// Current HEAD hash; empty when the repository has no commits yet.
  QString headRevision(QString *error = nullptr) const;

  /// `git pull --rebase --autostash`; conflicts leave their markers in the
  /// working tree, as with a manual pull.
  GitResult pullRebase(int timeoutMs = 60000) const;

  /// `git push`, retried once by the caller after a rebase when it fails.
  GitResult push(int timeoutMs = 60000) const;

  GitResult add(const QStringList &relativePaths) const;
  GitResult commit(const QStringList &relativePaths,
                   const QString &message) const;

private:
  QString m_workingDirectory;
};

}
