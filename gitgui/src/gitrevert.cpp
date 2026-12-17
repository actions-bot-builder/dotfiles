#include "gitrevert.h"

#include <common-qt/process_runner.h>

#include <common-qt/prelude.h>

namespace {

CommonUi::ProcessResult runGit(const QString &repoPath, const QStringList &arguments,
                               int timeoutMs = 15000) {
  QStringList args{QStringLiteral("-C"), repoPath};
  args.append(arguments);
  return CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, timeoutMs);
}

/// The commit a change is undone against: the parent of the commit that made it.
/// Empty for a root commit, which has none.
QString parentOf(const QString &repoPath, const QString &commitHash) {
  if (commitHash.isEmpty()) {
    return QString();
  }
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                        QStringLiteral("--quiet"), commitHash + QStringLiteral("^")});
  return result.succeeded() ? QString::fromUtf8(result.standardOutput).trimmed() : QString();
}

/// True when `path` exists in `revision`'s tree, which tells an addition (there
/// is nothing to restore) from a modification.
bool pathExistsAt(const QString &repoPath, const QString &revision, const QString &path) {
  if (revision.isEmpty() || path.isEmpty()) {
    return false;
  }
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("cat-file"), QStringLiteral("-e"),
                        revision + QLatin1Char(':') + path});
  return result.succeeded();
}

QString absolutePath(const QString &repoPath, const QString &relativePath) {
  return QDir(repoPath).absoluteFilePath(relativePath);
}

QString outputOf(const CommonUi::ProcessResult &result) {
  return result.started && !result.timedOut ? QString::fromUtf8(result.standardOutput)
                                            : QString();
}

/// `git diff <from> <to>`: the patch that rewrites the file from `from`'s
/// content to `to`'s content. Reverting asks git for the opposite direction of
/// the change rather than flipping signs here, which keeps renames, modes and
/// binary hunks correct.
QString diffBetween(const QString &repoPath, const QString &from, const QString &to,
                    const QStringList &paths) {
  QStringList args{QStringLiteral("diff"), QStringLiteral("--no-color"), from};
  if (!to.isEmpty()) {
    args.append(to);
  }
  args.append(QStringLiteral("--"));
  args.append(paths);
  return outputOf(runGit(repoPath, args));
}

/// The working tree cannot be named as a revision, so the opposite direction is
/// asked for with `-R`, which swaps the sides of `git diff HEAD`.
QString worktreeToHeadDiff(const QString &repoPath, const QString &revision,
                           const QStringList &paths) {
  QStringList args{QStringLiteral("diff"), QStringLiteral("-R"), QStringLiteral("--no-color")};
  if (!revision.isEmpty()) {
    args.append(revision);
  }
  args.append(QStringLiteral("--"));
  args.append(paths);
  return outputOf(runGit(repoPath, args));
}

/// The patch that deletes `path`, for a change whose "before" side is nothing.
QString deletionDiff(const QString &repoPath, const QString &path) {
  const QString full = absolutePath(repoPath, path);
  if (!QFileInfo::exists(full)) {
    return QString();
  }
  const CommonUi::ProcessResult result = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("diff"), QStringLiteral("--no-index"), QStringLiteral("--no-color"),
       QStringLiteral("--"), full, QStringLiteral("/dev/null")},
      15000);
  return outputOf(result);
}

QString describe(const RevertPlanItem &item) {
  switch (item.action) {
  case RevertAction::DiscardWorkingTree:
    return QStringLiteral("Discard uncommitted changes");
  case RevertAction::DeleteUntracked:
    return QStringLiteral("Delete untracked file");
  case RevertAction::RestoreFromParent:
    return QStringLiteral("Restore to before %1").arg(item.commitAbbrev);
  case RevertAction::DeleteAdded:
    return QStringLiteral("Delete: %1 added it").arg(item.commitAbbrev);
  case RevertAction::RestoreRenamed:
    return QStringLiteral("Restore its name as of %1").arg(item.commitAbbrev);
  }
  return QString();
}

/// The paths one entry touches: the new name, plus the previous one for a
/// rename so both sides of the change are reset.
QStringList pathsOf(const RevertPlanItem &item) {
  QStringList paths{item.filePath};
  if (!item.oldFilePath.isEmpty() && !paths.contains(item.oldFilePath)) {
    paths.prepend(item.oldFilePath);
  }
  return paths;
}

} // namespace

QList<RevertPlanItem> GitRevert::plan(const QString &repoPath, const QList<GitItem> &items) {
  QList<RevertPlanItem> plan;
  if (repoPath.isEmpty()) {
    return plan;
  }

  QSet<QString> seen;
  for (const GitItem &source : items) {
    if (source.filePath.isEmpty()) {
      continue;
    }
    // Several rows can name the same file: a file touched by two selected
    // commits, or a commit row that expands to all its files. One entry per path
    // keeps the dialog honest about what it will touch.
    if (seen.contains(source.filePath)) {
      continue;
    }
    seen.insert(source.filePath);

    RevertPlanItem item;
    item.filePath = source.filePath;
    item.oldFilePath = source.oldFilePath;
    item.status = source.status;
    item.workingTree = source.workingTree;
    item.untracked = source.untracked;
    item.commitHash = source.commitHash;
    item.commitAbbrev = source.commitAbbrev;

    if (source.workingTree) {
      if (source.untracked) {
        item.action = RevertAction::DeleteUntracked;
        item.preview = deletionDiff(repoPath, source.filePath);
      } else {
        item.action = RevertAction::DiscardWorkingTree;
        // HEAD -> working tree is the pending change; `-R` turns it into the
        // patch that puts the file back.
        item.preview = worktreeToHeadDiff(repoPath, QStringLiteral("HEAD"), pathsOf(item));
        if (item.preview.isEmpty()) {
          // A repository without commits has no HEAD; the index is then the only
          // recorded state, which is what `git checkout --` also restores from.
          item.preview = worktreeToHeadDiff(repoPath, QString(), pathsOf(item));
        }
      }
      item.summary = describe(item);
      plan.append(item);
      continue;
    }

    item.parentHash = parentOf(repoPath, source.commitHash);
    const bool renamed = source.isRenamed() && !source.oldFilePath.isEmpty() &&
                         source.oldFilePath != source.filePath;
    // A rename is checked first: its new name does not exist in the parent, so
    // the addition test would otherwise swallow it and delete the file instead
    // of putting the old name back.
    const bool oldNameExisted = renamed && pathExistsAt(repoPath, item.parentHash,
                                                       source.oldFilePath);
    const bool existedBefore = pathExistsAt(repoPath, item.parentHash, source.filePath);

    if (oldNameExisted) {
      item.action = RevertAction::RestoreRenamed;
      item.preview = diffBetween(repoPath, source.commitHash, item.parentHash, pathsOf(item));
    } else if (!existedBefore) {
      item.action = RevertAction::DeleteAdded;
      item.preview = deletionDiff(repoPath, source.filePath);
    } else {
      item.action = RevertAction::RestoreFromParent;
      item.preview = diffBetween(repoPath, source.commitHash, item.parentHash, pathsOf(item));
    }

    item.summary = describe(item);
    plan.append(item);
  }

  return plan;
}

QString GitRevert::previewAll(const QList<RevertPlanItem> &items) {
  QStringList chunks;
  for (const RevertPlanItem &item : items) {
    if (!item.applicable()) {
      continue;
    }
    QString chunk = QStringLiteral("# %1 — %2\n").arg(item.filePath, item.summary);
    chunk += item.preview.isEmpty() ? QStringLiteral("# (the file is deleted)\n") : item.preview;
    if (!chunk.endsWith(QLatin1Char('\n'))) {
      chunk.append(QLatin1Char('\n'));
    }
    chunks.append(chunk);
  }
  return chunks.join(QLatin1Char('\n'));
}

QList<RevertOutcome> GitRevert::apply(const QString &repoPath,
                                      const QList<RevertPlanItem> &items) {
  QList<RevertOutcome> outcomes;
  if (repoPath.isEmpty()) {
    return outcomes;
  }

  for (const RevertPlanItem &item : items) {
    RevertOutcome outcome;
    outcome.filePath = item.filePath;
    if (!item.applicable()) {
      outcome.error = item.blockedReason;
      outcomes.append(outcome);
      continue;
    }

    const QString full = absolutePath(repoPath, item.filePath);
    QString error;

    switch (item.action) {
    case RevertAction::DiscardWorkingTree: {
      QStringList args{QStringLiteral("checkout"), QStringLiteral("HEAD"),
                       QStringLiteral("--")};
      args.append(pathsOf(item));
      CommonUi::ProcessResult result = runGit(repoPath, args);
      if (!result.succeeded()) {
        // A repository without commits has no HEAD; the index is all there is.
        QStringList indexArgs{QStringLiteral("checkout"), QStringLiteral("--")};
        indexArgs.append(pathsOf(item));
        result = runGit(repoPath, indexArgs);
      }
      if (!result.succeeded()) {
        error = result.standardError.isEmpty()
                    ? QStringLiteral("Could not restore %1 from HEAD").arg(item.filePath)
                    : result.standardError.trimmed();
      }
      break;
    }
    case RevertAction::DeleteUntracked: {
      if (QFileInfo::exists(full) && !QFile::remove(full)) {
        error = QStringLiteral("Could not delete %1").arg(item.filePath);
      }
      break;
    }
    case RevertAction::RestoreFromParent: {
      const CommonUi::ProcessResult result =
          runGit(repoPath, {QStringLiteral("checkout"), item.parentHash, QStringLiteral("--"),
                            item.filePath});
      if (!result.succeeded()) {
        error = result.standardError.isEmpty()
                    ? QStringLiteral("Could not restore %1 from %2")
                          .arg(item.filePath, item.parentHash.left(8))
                    : result.standardError.trimmed();
      }
      break;
    }
    case RevertAction::DeleteAdded: {
      const CommonUi::ProcessResult result =
          runGit(repoPath, {QStringLiteral("rm"), QStringLiteral("-f"), QStringLiteral("--quiet"),
                            QStringLiteral("--"), item.filePath});
      // `git rm` refuses a path that is not tracked, which is already the state
      // the caller wanted; removing it from disk finishes the job.
      if (!result.succeeded() && QFileInfo::exists(full) && !QFile::remove(full)) {
        error = result.standardError.isEmpty()
                    ? QStringLiteral("Could not delete %1").arg(item.filePath)
                    : result.standardError.trimmed();
      }
      break;
    }
    case RevertAction::RestoreRenamed: {
      if (item.oldFilePath.isEmpty()) {
        error = QStringLiteral("%1 does not record its previous name").arg(item.filePath);
        break;
      }
      runGit(repoPath, {QStringLiteral("rm"), QStringLiteral("-f"), QStringLiteral("--quiet"),
                        QStringLiteral("--"), item.filePath});
      const CommonUi::ProcessResult result =
          runGit(repoPath, {QStringLiteral("checkout"), item.parentHash, QStringLiteral("--"),
                            item.oldFilePath});
      if (!result.succeeded()) {
        error = result.standardError.isEmpty()
                    ? QStringLiteral("Could not restore %1").arg(item.oldFilePath)
                    : result.standardError.trimmed();
      }
      break;
    }
    }

    outcome.ok = error.isEmpty();
    outcome.error = error;
    outcomes.append(outcome);
  }

  return outcomes;
}
