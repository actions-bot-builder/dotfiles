#include "gitoperations.h"

#include <common-qt/process_runner.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

#include <utility>

namespace {

constexpr int kTimeoutMs = 15000;
constexpr char kEmptyTree[] = "4b825dc642cb6eb9a060e54bf8d69288fbee4904";

CommonUi::ProcessResult runGit(const QString &repoPath, const QStringList &arguments,
                               const QByteArray &stdinData = QByteArray()) {
  QStringList args{QStringLiteral("-C"), repoPath};
  args.append(arguments);
  return CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, kTimeoutMs,
                                          QProcessEnvironment(), stdinData);
}

bool isWorkTree(const QString &repoPath) {
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--is-inside-work-tree")});
  return result.succeeded() &&
         QString::fromUtf8(result.standardOutput).trimmed() == QStringLiteral("true");
}

QString failureMessage(const CommonUi::ProcessResult &result, const QString &fallback) {
  if (!result.started) {
    return result.errorString.isEmpty() ? fallback : result.errorString;
  }
  if (result.timedOut) {
    return fallback + QStringLiteral(" (timed out)");
  }
  const QString stderrText = result.standardError.trimmed();
  return stderrText.isEmpty() ? fallback : stderrText;
}

QString appendPatch(const QString &first, const QString &second) {
  if (second.trimmed().isEmpty()) {
    return first;
  }
  QString combined = first;
  if (!combined.isEmpty() && !combined.endsWith(QLatin1Char('\n'))) {
    combined.append(QLatin1Char('\n'));
  }
  combined += second;
  if (!combined.endsWith(QLatin1Char('\n'))) {
    combined.append(QLatin1Char('\n'));
  }
  return combined;
}

/// `git diff -R` writes the swapped prefixes (`diff --git b/x a/x`, `--- b/x`).
/// Rewrite those header lines to the ordinary a/b form so viewers and `git
/// apply` both read the patch the same way. Hunk lines are never touched.
QString normalizeReversePatchPaths(const QString &patch) {
  if (patch.isEmpty()) {
    return patch;
  }
  QStringList lines = patch.split(QLatin1Char('\n'));
  bool inHeader = false;
  for (QString &line : lines) {
    if (line.startsWith(QStringLiteral("diff --git "))) {
      inHeader = true;
      QString rest = line.mid(11);
      if (rest.startsWith(QStringLiteral("b/"))) {
        rest = QStringLiteral("a/") + rest.mid(2);
      }
      const int separator = rest.indexOf(QStringLiteral(" a/"));
      if (separator >= 0) {
        rest = rest.left(separator) + QStringLiteral(" b/") + rest.mid(separator + 3);
      }
      line = QStringLiteral("diff --git ") + rest;
      continue;
    }
    if (line.startsWith(QStringLiteral("@@"))) {
      inHeader = false;
      continue;
    }
    if (!inHeader) {
      continue;
    }
    if (line.startsWith(QStringLiteral("--- b/"))) {
      line = QStringLiteral("--- a/") + line.mid(6);
    } else if (line.startsWith(QStringLiteral("+++ a/"))) {
      line = QStringLiteral("+++ b/") + line.mid(6);
    }
  }
  return lines.join(QLatin1Char('\n'));
}

QString headHash(const QString &repoPath) {
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                        QStringLiteral("--quiet"), QStringLiteral("HEAD")});
  return result.succeeded() ? QString::fromUtf8(result.standardOutput).trimmed() : QString();
}

QString parentOf(const QString &repoPath, const QString &commitHash) {
  if (commitHash.isEmpty()) {
    return QString();
  }
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                        QStringLiteral("--quiet"), commitHash + QStringLiteral("^")});
  return result.succeeded() ? QString::fromUtf8(result.standardOutput).trimmed() : QString();
}

bool pathInRevision(const QString &repoPath, const QString &revision, const QString &path) {
  if (revision.isEmpty() || path.isEmpty()) {
    return false;
  }
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("cat-file"), QStringLiteral("-e"),
                        revision + QLatin1Char(':') + path});
  return result.succeeded();
}

bool pathInIndex(const QString &repoPath, const QString &path) {
  if (path.isEmpty()) {
    return false;
  }
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("ls-files"), QStringLiteral("--error-unmatch"),
                        QStringLiteral("--"), path});
  return result.succeeded();
}

bool pathOnDisk(const QString &repoPath, const QString &path) {
  const QFileInfo info(QDir(repoPath).filePath(path));
  return info.exists() || info.isSymLink();
}

/// Deletion patch (file -> /dev/null) for a path that is not in the index yet.
QString deletionPatch(const QString &repoPath, const QString &relativePath) {
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("diff"), QStringLiteral("--no-index"),
                        QStringLiteral("--no-color"), QStringLiteral("--binary"),
                        QStringLiteral("--"), relativePath, QStringLiteral("/dev/null")});
  if (!result.started || result.timedOut) {
    return QString();
  }
  return QString::fromUtf8(result.standardOutput);
}

/// Creation patch (/dev/null -> file) for a file that is not committed yet.
QString creationPatch(const QString &repoPath, const QString &relativePath) {
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("diff"), QStringLiteral("--no-index"),
                        QStringLiteral("--no-color"), QStringLiteral("--binary"),
                        QStringLiteral("--"), QStringLiteral("/dev/null"), relativePath});
  if (!result.started || result.timedOut) {
    return QString();
  }
  return QString::fromUtf8(result.standardOutput);
}

QString reverseWorktreeDiff(const QString &repoPath, const QString &path) {
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("diff"), QStringLiteral("--no-color"),
                        QStringLiteral("--binary"), QStringLiteral("-R"),
                        QStringLiteral("--"), path});
  if (!result.succeeded()) {
    return QString();
  }
  return normalizeReversePatchPaths(QString::fromUtf8(result.standardOutput));
}

QString cachedDiff(const QString &repoPath, const QStringList &paths) {
  QStringList args{QStringLiteral("diff"), QStringLiteral("--cached"), QStringLiteral("--no-color"),
                   QStringLiteral("--binary"), QStringLiteral("--")};
  args.append(paths);
  const CommonUi::ProcessResult result = runGit(repoPath, args);
  return result.succeeded() ? QString::fromUtf8(result.standardOutput) : QString();
}

QString worktreeVsHeadDiff(const QString &repoPath, const QStringList &paths) {
  QStringList args{QStringLiteral("diff"), QStringLiteral("--no-color"),
                   QStringLiteral("--binary"), QStringLiteral("HEAD"), QStringLiteral("--")};
  args.append(paths);
  const CommonUi::ProcessResult result = runGit(repoPath, args);
  return result.succeeded() ? QString::fromUtf8(result.standardOutput) : QString();
}

QString revisionDiff(const QString &repoPath, const QString &from, const QString &to) {
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("diff"), QStringLiteral("--no-color"),
                        QStringLiteral("--binary"), from, to});
  return result.succeeded() ? QString::fromUtf8(result.standardOutput) : QString();
}

QStringList uniquePaths(const QList<GitItem> &items, bool includeOld) {
  QStringList paths;
  for (const GitItem &item : items) {
    if (!item.filePath.isEmpty() && !paths.contains(item.filePath)) {
      paths.append(item.filePath);
    }
    if (includeOld && !item.oldFilePath.isEmpty() && !paths.contains(item.oldFilePath)) {
      paths.append(item.oldFilePath);
    }
  }
  return paths;
}

QString describeFiles(const QString &verb, const QStringList &files) {
  if (files.size() == 1) {
    return QStringLiteral("%1 %2").arg(verb, files.first());
  }
  return QStringLiteral("%1 %2 files").arg(verb).arg(files.size());
}

QString firstLine(const QString &message) {
  const QString trimmed = message.trimmed();
  const int newline = trimmed.indexOf(QLatin1Char('\n'));
  QString line = newline >= 0 ? trimmed.left(newline) : trimmed;
  if (line.size() > 72) {
    line = line.left(69) + QStringLiteral("…");
  }
  return line;
}

} // namespace

bool GitOps::headExists(const QString &repoPath) {
  return !headHash(repoPath).isEmpty();
}

bool GitOps::hasStagedChanges(const QString &repoPath) {
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("diff"), QStringLiteral("--cached"),
                        QStringLiteral("--name-only"), QStringLiteral("-z")});
  return result.succeeded() && !result.standardOutput.isEmpty();
}

GitOperationResult GitOps::stage(const QString &repoPath, const QList<GitItem> &items) {
  GitOperationResult result;
  result.operation = QStringLiteral("Stage");
  const QStringList files = uniquePaths(items, false);
  const QStringList commandPaths = uniquePaths(items, true);
  if (repoPath.isEmpty() || files.isEmpty()) {
    result.error = QStringLiteral("No files selected to stage.");
    return result;
  }
  if (!isWorkTree(repoPath)) {
    result.error = QStringLiteral("Repository path is not a git working tree.");
    return result;
  }

  QString indexPatch;
  for (const QString &path : commandPaths) {
    if (pathInIndex(repoPath, path)) {
      indexPatch = appendPatch(indexPatch, reverseWorktreeDiff(repoPath, path));
    } else if (pathOnDisk(repoPath, path)) {
      // Adding an untracked file to the index: the deletion patch removes it
      // from the index again, leaving the working-tree file untracked.
      indexPatch = appendPatch(indexPatch, deletionPatch(repoPath, path));
    }
  }

  QStringList args{QStringLiteral("add"), QStringLiteral("-A"), QStringLiteral("--")};
  args.append(commandPaths);
  const CommonUi::ProcessResult addResult = runGit(repoPath, args);
  if (!addResult.succeeded()) {
    result.error = failureMessage(addResult, QStringLiteral("Could not stage the selected files."));
    return result;
  }

  result.ok = true;
  result.files = files;
  result.indexBackupPatch = std::move(indexPatch);
  result.summary = describeFiles(QStringLiteral("Stage"), files);
  return result;
}

GitOperationResult GitOps::unstage(const QString &repoPath, const QList<GitItem> &items) {
  GitOperationResult result;
  result.operation = QStringLiteral("Unstage");
  const QStringList files = uniquePaths(items, false);
  const QStringList commandPaths = uniquePaths(items, true);
  if (repoPath.isEmpty() || files.isEmpty()) {
    result.error = QStringLiteral("No files selected to unstage.");
    return result;
  }
  if (!isWorkTree(repoPath)) {
    result.error = QStringLiteral("Repository path is not a git working tree.");
    return result;
  }

  // The staged diff (HEAD/empty tree -> index) applies back to the index with
  // `git apply --cached`, restoring exactly what was staged before.
  result.indexBackupPatch = cachedDiff(repoPath, commandPaths);

  if (headExists(repoPath)) {
    QStringList args{QStringLiteral("restore"), QStringLiteral("--staged"), QStringLiteral("--")};
    args.append(commandPaths);
    CommonUi::ProcessResult restoreResult = runGit(repoPath, args);
    if (!restoreResult.succeeded()) {
      QStringList resetArgs{QStringLiteral("reset"), QStringLiteral("--quiet"),
                            QStringLiteral("HEAD"), QStringLiteral("--")};
      resetArgs.append(commandPaths);
      restoreResult = runGit(repoPath, resetArgs);
    }
    if (!restoreResult.succeeded()) {
      result.error =
          failureMessage(restoreResult, QStringLiteral("Could not unstage the selected files."));
      return result;
    }
  } else {
    // An unborn branch has no HEAD to restore from; removing the entries from
    // the index leaves the working-tree files in place.
    for (const QString &path : commandPaths) {
      if (!pathInIndex(repoPath, path)) {
        continue;
      }
      const CommonUi::ProcessResult rmResult =
          runGit(repoPath, {QStringLiteral("rm"), QStringLiteral("--cached"),
                            QStringLiteral("-q"), QStringLiteral("-f"), QStringLiteral("--"),
                            path});
      if (!rmResult.succeeded()) {
        result.error = failureMessage(rmResult, QStringLiteral("Could not unstage %1.").arg(path));
        return result;
      }
    }
  }

  result.ok = true;
  result.files = files;
  result.summary = describeFiles(QStringLiteral("Unstage"), files);
  return result;
}

GitOperationResult GitOps::discard(const QString &repoPath, const QList<GitItem> &items) {
  GitOperationResult result;
  result.operation = QStringLiteral("Discard");
  if (repoPath.isEmpty() || items.isEmpty()) {
    result.error = QStringLiteral("No files selected to discard.");
    return result;
  }
  if (!isWorkTree(repoPath)) {
    result.error = QStringLiteral("Repository path is not a git working tree.");
    return result;
  }

  const bool hasHead = headExists(repoPath);
  struct ItemBackup {
    QStringList paths;
    QString worktreePatch;
    QString indexPatch;
  };
  QList<ItemBackup> backups;
  backups.reserve(items.size());

  for (const GitItem &item : items) {
    ItemBackup backup;
    if (item.filePath.isEmpty()) {
      backups.append(backup);
      continue;
    }
    backup.paths.append(item.filePath);
    if (!item.oldFilePath.isEmpty() && !backup.paths.contains(item.oldFilePath)) {
      backup.paths.prepend(item.oldFilePath);
    }

    if (item.untracked) {
      if (pathOnDisk(repoPath, item.filePath)) {
        backup.worktreePatch = creationPatch(repoPath, item.filePath);
      }
      backups.append(backup);
      continue;
    }

    if (hasHead && pathInRevision(repoPath, QStringLiteral("HEAD"), item.filePath)) {
      backup.worktreePatch = worktreeVsHeadDiff(repoPath, backup.paths);
      backup.indexPatch = cachedDiff(repoPath, backup.paths);
    } else if (pathInIndex(repoPath, item.filePath)) {
      if (pathOnDisk(repoPath, item.filePath)) {
        backup.worktreePatch = creationPatch(repoPath, item.filePath);
      }
      backup.indexPatch = cachedDiff(repoPath, {item.filePath});
    } else if (pathOnDisk(repoPath, item.filePath)) {
      backup.worktreePatch = creationPatch(repoPath, item.filePath);
    }
    backups.append(backup);
  }

  for (int index = 0; index < items.size(); ++index) {
    const GitItem &item = items.at(index);
    GitPathOutcome outcome;
    outcome.filePath = item.filePath;
    if (item.filePath.isEmpty()) {
      outcome.error = QStringLiteral("The change has no file path.");
      result.outcomes.append(outcome);
      if (!result.error.isEmpty()) {
        result.error += QStringLiteral("; ");
      }
      result.error += QStringLiteral(": %1").arg(outcome.error);
      continue;
    }

    const QString fullPath = QDir(repoPath).filePath(item.filePath);
    QString error;

    if (item.untracked) {
      const QFileInfo info(fullPath);
      if ((info.exists() || info.isSymLink()) && !QFile::remove(fullPath)) {
        error = QStringLiteral("Could not delete %1").arg(item.filePath);
      }
    } else if (!item.oldFilePath.isEmpty() && item.oldFilePath != item.filePath) {
      // A working-tree rename: remove the new path and restore the old one.
      if (pathInIndex(repoPath, item.filePath)) {
        runGit(repoPath, {QStringLiteral("rm"), QStringLiteral("-f"), QStringLiteral("-q"),
                          QStringLiteral("--"), item.filePath});
      } else if (pathOnDisk(repoPath, item.filePath)) {
        QFile::remove(fullPath);
      }
      if (hasHead &&
          pathInRevision(repoPath, QStringLiteral("HEAD"), item.oldFilePath)) {
        const CommonUi::ProcessResult restore =
            runGit(repoPath, {QStringLiteral("restore"),
                              QStringLiteral("--source=HEAD"), QStringLiteral("--staged"),
                              QStringLiteral("--worktree"), QStringLiteral("--"),
                              item.oldFilePath});
        if (!restore.succeeded()) {
          error = failureMessage(restore, QStringLiteral("Could not restore %1").arg(item.oldFilePath));
        }
      }
    } else if (hasHead &&
               pathInRevision(repoPath, QStringLiteral("HEAD"), item.filePath)) {
      const CommonUi::ProcessResult restore =
          runGit(repoPath, {QStringLiteral("restore"), QStringLiteral("--source=HEAD"),
                            QStringLiteral("--staged"), QStringLiteral("--worktree"),
                            QStringLiteral("--"), item.filePath});
      if (!restore.succeeded()) {
        const CommonUi::ProcessResult checkout =
            runGit(repoPath, {QStringLiteral("checkout"), QStringLiteral("HEAD"),
                              QStringLiteral("--"), item.filePath});
        if (!checkout.succeeded()) {
          error = failureMessage(checkout,
                                 QStringLiteral("Could not discard changes in %1")
                                     .arg(item.filePath));
        }
      }
    } else {
      // The path is not in HEAD: an added file is removed from index and disk.
      if (pathInIndex(repoPath, item.filePath)) {
        const CommonUi::ProcessResult remove =
            runGit(repoPath, {QStringLiteral("rm"), QStringLiteral("-f"), QStringLiteral("-q"),
                              QStringLiteral("--"), item.filePath});
        if (!remove.succeeded()) {
          error = failureMessage(remove,
                                 QStringLiteral("Could not discard %1").arg(item.filePath));
        }
      } else {
        const QFileInfo info(fullPath);
        if ((info.exists() || info.isSymLink()) && !QFile::remove(fullPath)) {
          error = QStringLiteral("Could not delete %1").arg(item.filePath);
        }
      }
    }

    outcome.ok = error.isEmpty();
    outcome.error = error;
    result.outcomes.append(outcome);
    if (outcome.ok) {
      if (!result.files.contains(item.filePath)) {
        result.files.append(item.filePath);
      }
      const ItemBackup &backup = backups.at(index);
      result.worktreeBackupPatch =
          appendPatch(result.worktreeBackupPatch, backup.worktreePatch);
      result.indexBackupPatch = appendPatch(result.indexBackupPatch, backup.indexPatch);
    } else {
      if (!result.error.isEmpty()) {
        result.error += QStringLiteral("; ");
      }
      result.error += QStringLiteral("%1: %2").arg(item.filePath, outcome.error);
    }
  }

  result.ok = result.error.isEmpty();
  result.summary = describeFiles(QStringLiteral("Discard"), result.files);
  return result;
}

GitOperationResult GitOps::commit(const QString &repoPath, const QString &message, bool amend) {
  GitOperationResult result;
  result.operation = amend ? QStringLiteral("Amend") : QStringLiteral("Commit");
  if (repoPath.isEmpty()) {
    result.error = QStringLiteral("Repository path is empty.");
    return result;
  }
  if (!isWorkTree(repoPath)) {
    result.error = QStringLiteral("Repository path is not a git working tree.");
    return result;
  }

  const QString trimmed = message.trimmed();
  const QString oldHead = headHash(repoPath);
  if (amend && oldHead.isEmpty()) {
    result.error = QStringLiteral("There is no commit to amend.");
    return result;
  }
  if (!amend) {
    if (trimmed.isEmpty()) {
      result.error = QStringLiteral("Commit message is required.");
      return result;
    }
    if (!hasStagedChanges(repoPath)) {
      result.error = QStringLiteral("No staged changes to commit.");
      return result;
    }
  }

  QStringList stagedArgs{QStringLiteral("diff"), QStringLiteral("--cached"),
                         QStringLiteral("--name-only"), QStringLiteral("-z")};
  const CommonUi::ProcessResult stagedResult = runGit(repoPath, stagedArgs);
  QStringList stagedFiles;
  if (stagedResult.succeeded()) {
    const QList<QByteArray> names = stagedResult.standardOutput.split('\0');
    for (const QByteArray &name : names) {
      const QString path = QString::fromUtf8(name);
      if (!path.isEmpty() && !stagedFiles.contains(path)) {
        stagedFiles.append(path);
      }
    }
  }

  QStringList args{QStringLiteral("commit")};
  if (amend) {
    args << QStringLiteral("--amend");
    if (trimmed.isEmpty()) {
      args << QStringLiteral("--no-edit");
    } else {
      args << QStringLiteral("-m") << message;
    }
  } else {
    args << QStringLiteral("-m") << message;
  }

  const CommonUi::ProcessResult commitResult = runGit(repoPath, args);
  if (!commitResult.succeeded()) {
    result.error = failureMessage(commitResult, QStringLiteral("git commit failed."));
    return result;
  }

  const QString newHead = headHash(repoPath);
  QString base;
  if (amend) {
    base = oldHead;
  } else {
    base = parentOf(repoPath, newHead);
    if (base.isEmpty()) {
      base = QString::fromLatin1(kEmptyTree);
    }
  }
  if (!newHead.isEmpty() && !base.isEmpty()) {
    // The patch from the new tree back to the previous tree: applying it to
    // the working tree undoes the committed content change without rewriting
    // history.
    result.worktreeBackupPatch = revisionDiff(repoPath, newHead, base);
  }

  const QString abbrev = newHead.left(7);
  const QString subject = trimmed.isEmpty() ? QString() : firstLine(trimmed);
  if (amend) {
    result.summary = subject.isEmpty()
                         ? QStringLiteral("Amend commit %1").arg(abbrev)
                         : QStringLiteral("Amend commit %1: %2").arg(abbrev, subject);
  } else {
    result.summary = QStringLiteral("Commit %1: %2").arg(abbrev, subject);
  }
  result.files = stagedFiles;
  result.ok = true;
  return result;
}
