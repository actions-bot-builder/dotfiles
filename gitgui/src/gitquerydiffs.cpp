#include "gitquery.h"

#include "gitconstants.h"

#include <common-qt/core.h>
#include <common-qt/prelude.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>

namespace {

QString untrackedSymlinkDiff(const QString &repoPath, const QString &relativePath,
                             QString *errorMessage) {
  constexpr std::size_t kMaxSymlinkTargetBytes = 1024U * 1024U;
  const QString absolutePath = QDir(repoPath).filePath(relativePath);
  std::error_code readError;
  const std::filesystem::path targetPath = std::filesystem::read_symlink(
      std::filesystem::path(QFile::encodeName(absolutePath).toStdString()), readError);
  const std::string target = targetPath.native();
  // Keep the old strict boundary: readlink treated a buffer-sized result as
  // truncated, so an exactly 1 MiB target was rejected along with larger ones.
  if (readError || target.size() >= kMaxSymlinkTargetBytes) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not read the untracked symlink %1")
                          .arg(relativePath);
    }
    return {};
  }

  QString diff = QStringLiteral("diff --git a/%1 b/%1\nnew file mode 120000\n"
                                "--- /dev/null\n+++ b/%1\n@@ -0,0 +1 @@\n+")
                     .arg(relativePath);
  diff += QString::fromUtf8(target.data(), static_cast<qsizetype>(target.size()));
  diff += QStringLiteral("\n\\ No newline at end of file\n");
  return diff;
}

QStringList itemPaths(const QList<GitItem> &items) {
  QStringList paths;
  for (const GitItem &item : items) {
    if (!item.filePath.isEmpty() && !paths.contains(item.filePath)) {
      paths.append(item.filePath);
    }
    if (!item.oldFilePath.isEmpty() && !paths.contains(item.oldFilePath)) {
      paths.append(item.oldFilePath);
    }
  }
  return paths;
}

} // namespace

// The file and commit diffs: one side of the comparison is read from the index
// or a commit, the other from the working tree.
QString GitQuery::getWorkingTreeDiff(const QString &repoPath, const GitItem &item,
                                     QString *errorMessage, WorkingTreeDiffScope scope) {
  if (repoPath.isEmpty() || item.filePath.isEmpty()) {
    return QString();
  }

  if (scope == WorkingTreeDiffScope::Staged) {
    // An untracked file has no index entry, so there is nothing staged for it.
    if (item.untracked) {
      return QString();
    }
    QStringList paths{item.filePath};
    if (!item.oldFilePath.isEmpty() && !paths.contains(item.oldFilePath)) {
      paths.prepend(item.oldFilePath);
    }
    QStringList args{QStringLiteral("-C"),         repoPath,
                     QStringLiteral("diff"),       QStringLiteral("--cached"),
                     QStringLiteral("--no-color"), QStringLiteral("-M"),
                     QStringLiteral("--")};
    args.append(paths);
    const CommonUi::ProcessResult res =
        CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, 15000);
    if (!res.succeeded()) {
      if (errorMessage) {
        *errorMessage =
            res.standardError.isEmpty()
                ? QStringLiteral("Could not load the staged diff for %1").arg(item.filePath)
                : res.standardError;
      }
      return QString();
    }
    return QString::fromUtf8(res.standardOutput);
  }

  if (item.untracked) {
    const QFileInfo fileInfo(QDir(repoPath).filePath(item.filePath));
    if (fileInfo.isSymLink()) {
      // `git diff --no-index /dev/null <symlink-to-directory>` treats the
      // second operand as a directory and looks for a child named `null`.
      // A Git symlink is a blob containing its literal link target, so render
      // that one-line blob directly instead of following the link.
      return untrackedSymlinkDiff(repoPath, item.filePath, errorMessage);
    }

    // An untracked file differs from "nothing": git renders that for us. The
    // command reports 1 because the files differ, which is the expected case.
    const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
        QStringLiteral("git"),
        {QStringLiteral("-C"), repoPath, QStringLiteral("diff"), QStringLiteral("--no-index"),
         QStringLiteral("--no-color"), QStringLiteral("--"), QStringLiteral("/dev/null"),
         item.filePath},
        10000);
    if (res.started && !res.timedOut && !res.standardOutput.isEmpty()) {
      return QString::fromUtf8(res.standardOutput);
    }
    if (errorMessage) {
      *errorMessage =
          res.standardError.isEmpty()
              ? QStringLiteral("Could not diff the untracked file %1").arg(item.filePath)
              : res.standardError;
    }
    return QString();
  }

  QStringList paths{item.filePath};
  if (!item.oldFilePath.isEmpty() && !paths.contains(item.oldFilePath)) {
    paths.prepend(item.oldFilePath);
  }

  if (scope == WorkingTreeDiffScope::Unstaged) {
    QStringList staleArgs{QStringLiteral("-C"),         repoPath,
                          QStringLiteral("diff"),       QStringLiteral("--no-color"),
                          QStringLiteral("-M"),         QStringLiteral("--")};
    staleArgs.append(paths);
    const CommonUi::ProcessResult staleRes =
        CommonUi::ProcessRunner::runSync(QStringLiteral("git"), staleArgs, 15000);
    if (!staleRes.succeeded()) {
      if (errorMessage) {
        *errorMessage =
            staleRes.standardError.isEmpty()
                ? QStringLiteral("Could not load the unstaged diff for %1").arg(item.filePath)
                : staleRes.standardError;
      }
      return QString();
    }
    return QString::fromUtf8(staleRes.standardOutput);
  }

  // HEAD <-> working tree compares against last commit and already includes
  // what is staged, so no separate --cached pass is needed.
  QStringList args{QStringLiteral("-C"),         repoPath,
                   QStringLiteral("diff"),       QStringLiteral("HEAD"),
                   QStringLiteral("--no-color"), QStringLiteral("-M"),
                   QStringLiteral("--")};
  args.append(paths);

  CommonUi::ProcessResult res =
      CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, 15000);

  if (!res.succeeded()) {
    // A repository without commits has no HEAD to compare with; fall back to
    // the index-vs-worktree and HEAD-less staged diffs.
    QStringList unstaged{QStringLiteral("-C"), repoPath, QStringLiteral("diff"),
                         QStringLiteral("--no-color"), QStringLiteral("--")};
    unstaged.append(paths);
    QStringList staged{QStringLiteral("-C"),         repoPath,
                       QStringLiteral("diff"),       QStringLiteral("--cached"),
                       QStringLiteral("--no-color"), QStringLiteral("--")};
    staged.append(paths);
    const CommonUi::ProcessResult unstagedResult =
        CommonUi::ProcessRunner::runSync(QStringLiteral("git"), unstaged, 15000);
    const CommonUi::ProcessResult stagedResult =
        CommonUi::ProcessRunner::runSync(QStringLiteral("git"), staged, 15000);
    if (unstagedResult.succeeded() || stagedResult.succeeded()) {
      QString combined = QString::fromUtf8(stagedResult.standardOutput);
      const QString worktreeDiff = QString::fromUtf8(unstagedResult.standardOutput);
      if (!worktreeDiff.trimmed().isEmpty()) {
        if (!combined.isEmpty() && !combined.endsWith('\n')) {
          combined.append('\n');
        }
        combined.append(worktreeDiff);
      }
      return combined;
    }
    if (errorMessage) {
      *errorMessage =
          res.standardError.isEmpty()
              ? QStringLiteral("Could not load the working-tree diff for %1").arg(item.filePath)
              : res.standardError;
    }
    return QString();
  }

  return QString::fromUtf8(res.standardOutput);
}

QString GitQuery::getFileContent(const QString &repoPath, const GitItem &item,
                                 QString *errorMessage) {
  if (repoPath.isEmpty() || item.filePath.isEmpty()) {
    return QString();
  }

  if (item.workingTree) {
    // The working tree is the file itself; a deleted file only exists in HEAD,
    // under its current name or, for a rename that is staged but deleted in the
    // working tree, under the previous one.
    if (item.status == 'D') {
      QStringList refs;
      const auto addRef = [&refs](const QString &ref, const QString &path) {
        if (!path.isEmpty()) {
          const QString value = QStringLiteral("%1:%2").arg(ref, path);
          if (!refs.contains(value)) {
            refs.append(value);
          }
        }
      };
      addRef(QStringLiteral("HEAD"), item.filePath);
      addRef(QStringLiteral("HEAD"), item.oldFilePath);

      QString lastError;
      for (const QString &ref : refs) {
        const CommonUi::ProcessResult deleted = CommonUi::ProcessRunner::runSync(
            QStringLiteral("git"), {QStringLiteral("-C"), repoPath, QStringLiteral("show"), ref},
            10000);
        if (deleted.succeeded()) {
          return CommonUi::TextFileCodec::displayText(deleted.standardOutput);
        }
        lastError = deleted.standardError.isEmpty()
                        ? QStringLiteral("Could not load the deleted file %1").arg(item.filePath)
                        : deleted.standardError;
      }
      if (errorMessage) {
        *errorMessage = lastError;
      }
      return QString();
    }

    QFile file(repoPath + QStringLiteral("/") + item.filePath);
    if (!file.open(QIODevice::ReadOnly)) {
      if (errorMessage) {
        *errorMessage =
            QStringLiteral("Could not read %1: %2").arg(item.filePath, file.errorString());
      }
      return QString();
    }
    return CommonUi::TextFileCodec::displayText(file.readAll());
  }

  if (item.commitHash.isEmpty()) {
    return QString();
  }

  // For a deletion the content at commitHash is gone (it lives in the parent),
  // and a rename's row may name either the old or the new path. Ask for every
  // plausible ref in turn instead of failing on the first one.
  QStringList targetRefs;
  const auto addRef = [&targetRefs](const QString &commit, const QString &path) {
    if (path.isEmpty()) {
      return;
    }
    const QString ref = QStringLiteral("%1:%2").arg(commit, path);
    if (!targetRefs.contains(ref)) {
      targetRefs.append(ref);
    }
  };
  if (item.isDeleted()) {
    addRef(QStringLiteral("%1~1").arg(item.commitHash), item.filePath);
    addRef(QStringLiteral("%1~1").arg(item.commitHash), item.oldFilePath);
  }
  addRef(item.commitHash, item.filePath);
  addRef(item.commitHash, item.oldFilePath);
  if (targetRefs.isEmpty()) {
    return QString();
  }

  QString lastError;
  for (const QString &targetRef : targetRefs) {
    const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
        QStringLiteral("git"), {QStringLiteral("-C"), repoPath, QStringLiteral("show"), targetRef},
        10000);
    if (res.succeeded()) {
      return CommonUi::TextFileCodec::displayText(res.standardOutput);
    }
    lastError = res.standardError.isEmpty()
                    ? QStringLiteral("Could not load content for %1").arg(targetRef)
                    : res.standardError;
  }

  if (errorMessage) {
    *errorMessage = lastError;
  }
  return QString();
}

QString GitQuery::getFileDiff(const QString &repoPath, const GitItem &item, QString *errorMessage) {
  if (repoPath.isEmpty() || item.filePath.isEmpty()) {
    return QString();
  }

  if (item.workingTree) {
    return getWorkingTreeDiff(repoPath, item, errorMessage);
  }

  if (item.commitHash.isEmpty()) {
    return QString();
  }

  // Both paths of a rename, or git sees only the new one in the diff and prints
  // the file as a whole addition instead of a rename.
  QStringList paths;
  if (!item.oldFilePath.isEmpty()) {
    paths.append(item.oldFilePath);
  }
  if (!item.filePath.isEmpty() && !paths.contains(item.filePath)) {
    paths.append(item.filePath);
  }

  QStringList args{
      QStringLiteral("-C"), repoPath,        QStringLiteral("show"), QStringLiteral("--no-color"),
      QStringLiteral("-M"), item.commitHash, QStringLiteral("--")};
  args.append(paths);

  const CommonUi::ProcessResult res =
      CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, 10000);

  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = res.standardError.isEmpty()
                          ? QStringLiteral("Could not load diff for %1").arg(item.filePath)
                          : res.standardError;
    }
    return QString();
  }

  return QString::fromUtf8(res.standardOutput);
}

QString GitQuery::getCombinedFileDiff(const QString &repoPath, const QList<GitItem> &items,
                                      QString *errorMessage) {
  if (repoPath.isEmpty() || items.isEmpty()) {
    return QString();
  }
  if (items.size() == 1) {
    return getFileDiff(repoPath, items.first(), errorMessage);
  }

  // The selected rows' own changes, one diff per row. This is what is shown
  // whenever a single range diff would not describe exactly the selection.
  const auto oneDiffPerItem = [&]() -> QString {
    QStringList chunks;
    for (const GitItem &item : items) {
      QString diffError;
      const QString diff = getFileDiff(repoPath, item, &diffError);
      if (!diffError.isEmpty()) {
        if (errorMessage) {
          *errorMessage = diffError;
        }
        return QString();
      }
      if (!diff.trimmed().isEmpty()) {
        chunks.append(diff);
      }
    }
    return chunks.join(QStringLiteral("\n"));
  };

  // A range diff only exists between commits; uncommitted rows are diffed
  // against HEAD individually.
  for (const GitItem &item : items) {
    if (item.workingTree || item.commitHash.isEmpty()) {
      return oneDiffPerItem();
    }
  }

  QString newestCommit = items.first().commitHash;
  QString oldestCommit = items.last().commitHash;
  if (newestCommit == oldestCommit) {
    // Rows of one commit: its own diff, with every path of the selection.
    return getCommitDiff(repoPath, items, errorMessage);
  }

  // One range diff needs the rows to be on one ancestor chain; commits from
  // separate branches are not related and diffing "across" them would show
  // changes neither of them made.
  const CommonUi::ProcessResult revCheck = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("merge-base"),
       QStringLiteral("--is-ancestor"), oldestCommit, newestCommit},
      5000);
  if (!revCheck.succeeded()) {
    const CommonUi::ProcessResult reverseCheck = CommonUi::ProcessRunner::runSync(
        QStringLiteral("git"),
        {QStringLiteral("-C"), repoPath, QStringLiteral("merge-base"),
         QStringLiteral("--is-ancestor"), newestCommit, oldestCommit},
        5000);
    if (reverseCheck.succeeded()) {
      std::swap(newestCommit, oldestCommit);
    } else {
      return oneDiffPerItem();
    }
  }

  const QStringList paths = itemPaths(items);
  if (paths.isEmpty()) {
    return QString();
  }

  // A range diff spans every commit between the two ends. With a filtered list
  // (Deleted only, a glob) two adjacent rows can be hundreds of commits apart,
  // and that diff would pull in changes the user never selected. Use it only
  // when the commits touching these paths in the range are exactly the rows of
  // the selection; otherwise show the selected changes themselves.
  {
    QStringList rangeArgs{QStringLiteral("-C"),
                          repoPath,
                          QStringLiteral("log"),
                          QStringLiteral("--format=%H"),
                          QStringLiteral("%1..%2").arg(oldestCommit, newestCommit),
                          QStringLiteral("--")};
    rangeArgs.append(paths);
    const CommonUi::ProcessResult rangeResult =
        CommonUi::ProcessRunner::runSync(QStringLiteral("git"), rangeArgs, 15000);
    if (!rangeResult.succeeded()) {
      return oneDiffPerItem();
    }

    QSet<QString> selected;
    for (const GitItem &item : items) {
      selected.insert(item.commitHash);
    }
    QSet<QString> range{oldestCommit};
    for (const QByteArray &line : rangeResult.standardOutput.split('\n')) {
      const QString hash = QString::fromUtf8(line).trimmed();
      if (!hash.isEmpty()) {
        range.insert(hash);
      }
    }
    if (range != selected) {
      return oneDiffPerItem();
    }
  }

  QString baseRef = QStringLiteral("%1~1").arg(oldestCommit);
  const CommonUi::ProcessResult parentCheck = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("rev-parse"), QStringLiteral("--verify"),
       QStringLiteral("--quiet"), baseRef},
      5000);

  if (!parentCheck.succeeded()) {
    const CommonUi::ProcessResult emptyTree = CommonUi::ProcessRunner::runSync(
        QStringLiteral("git"),
        {QStringLiteral("-C"), repoPath, QStringLiteral("hash-object"), QStringLiteral("-t"),
         QStringLiteral("tree"), QStringLiteral("/dev/null")},
        5000);
    if (emptyTree.succeeded()) {
      baseRef = QString::fromUtf8(emptyTree.standardOutput).trimmed();
    } else {
      baseRef = QString::fromLatin1(GitConstants::kEmptyTreeHash);
    }
  }

  QStringList args = {
      QStringLiteral("-C"), repoPath, QStringLiteral("diff"),
      QStringLiteral("-M"), baseRef,  newestCommit,
      QStringLiteral("--"),
  };
  args.append(paths);

  const CommonUi::ProcessResult res =
      CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, 15000);

  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = res.standardError.isEmpty()
                          ? QStringLiteral("Could not load combined diff for %1..%2")
                                .arg(oldestCommit, newestCommit)
                          : res.standardError;
    }
    return QString();
  }

  return QString::fromUtf8(res.standardOutput);
}

bool GitQuery::isImageFile(const QString &filePath) {
  const QString ext = QFileInfo(filePath).suffix().toLower();
  if (ext.isEmpty()) {
    return false;
  }
  static const QSet<QString> imageExtensions = {
      QStringLiteral("png"),  QStringLiteral("jpg"),  QStringLiteral("jpeg"),
      QStringLiteral("gif"),  QStringLiteral("bmp"),  QStringLiteral("svg"),
      QStringLiteral("svgz"), QStringLiteral("webp"), QStringLiteral("ico"),
      QStringLiteral("tiff"), QStringLiteral("tif"),  QStringLiteral("avif"),
      QStringLiteral("xpm"),  QStringLiteral("pbm"),  QStringLiteral("pgm"),
      QStringLiteral("ppm")
  };
  return imageExtensions.contains(ext);
}

QString GitQuery::remoteOriginUrl(const QString &repoPath) {
  if (repoPath.trimmed().isEmpty()) {
    return QString();
  }
  const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("config"), QStringLiteral("--get"),
       QStringLiteral("remote.origin.url")},
      5000);
  if (res.succeeded()) {
    const QString url = QString::fromUtf8(res.standardOutput).trimmed();
    if (!url.isEmpty()) {
      return url;
    }
  }
  const CommonUi::ProcessResult resRemote = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("remote"), QStringLiteral("get-url"),
       QStringLiteral("origin")},
      5000);
  if (resRemote.succeeded()) {
    const QString url = QString::fromUtf8(resRemote.standardOutput).trimmed();
    if (!url.isEmpty()) {
      return url;
    }
  }
  return QString();
}

GitQuery::ImageDiffPair GitQuery::getImageDiffPair(
    const QString &repoPath, const GitItem &item, QString *errorMessage,
    WorkingTreeDiffScope scope, const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  ImageDiffPair pair;
  pair.isImage = isImageFile(item.filePath);
  const auto finish = [&]() {
    if (errorMessage) {
      *errorMessage = pair.error;
    }
    return pair;
  };
  if (repoPath.isEmpty() || item.filePath.isEmpty() || !pair.isImage) {
    return finish();
  }

  const QString oldPath = item.oldFilePath.isEmpty() ? item.filePath : item.oldFilePath;
  const auto setError = [&](const QString &message) {
    if (pair.error.isEmpty()) {
      pair.error = message;
    }
  };
  const auto isCancelled = [&]() { return cancelToken && cancelToken->load(); };
  const auto tooLargeMessage = [](const QString &path) {
    return QStringLiteral("Image %1 is too large to preview (maximum %2 MiB per side).")
        .arg(path)
        .arg(kMaxImageDiffBytes / (1024 * 1024));
  };

  const auto readDisk = [&](const QString &relPath) -> QByteArray {
    if (isCancelled()) {
      return {};
    }
    const QFileInfo info(QDir(repoPath).filePath(relPath));
    if (!info.exists()) {
      setError(QStringLiteral("Could not read image %1: the file does not exist.").arg(relPath));
      return {};
    }
    if (!info.isFile()) {
      setError(QStringLiteral("Could not read image %1: not a regular file.").arg(relPath));
      return {};
    }
    if (info.size() > kMaxImageDiffBytes) {
      setError(tooLargeMessage(relPath));
      return {};
    }
    QFile file(info.filePath());
    if (!file.open(QIODevice::ReadOnly)) {
      setError(QStringLiteral("Could not read image %1: %2").arg(relPath, file.errorString()));
      return {};
    }
    const QByteArray data = file.read(kMaxImageDiffBytes + 1);
    if (data.size() > kMaxImageDiffBytes) {
      setError(tooLargeMessage(relPath));
      return {};
    }
    return data;
  };

  const auto readGitShow = [&](const QString &refPath) -> QByteArray {
    if (isCancelled()) {
      return {};
    }
    // Check the blob size first so a large object is never streamed into the
    // GUI or worker process memory just to be discarded afterwards.
    const CommonUi::ProcessResult sizeResult = CommonUi::ProcessRunner::runSync(
        QStringLiteral("git"),
        {QStringLiteral("-C"), repoPath, QStringLiteral("cat-file"), QStringLiteral("-s"),
         refPath},
        cancelToken, 10000);
    if (sizeResult.cancelled || isCancelled()) {
      return {};
    }
    if (!sizeResult.succeeded()) {
      const QString err = sizeResult.standardError.trimmed();
      setError(err.isEmpty()
                   ? QStringLiteral("Could not read image %1 from Git.").arg(refPath)
                   : QStringLiteral("Could not read image %1 from Git: %2").arg(refPath, err));
      return {};
    }
    bool ok = false;
    const qint64 blobSize =
        QString::fromUtf8(sizeResult.standardOutput).trimmed().toLongLong(&ok);
    if (!ok) {
      setError(QStringLiteral("Could not read image %1 from Git: invalid object size.")
                   .arg(refPath));
      return {};
    }
    if (blobSize > kMaxImageDiffBytes) {
      setError(tooLargeMessage(refPath));
      return {};
    }
    const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
        QStringLiteral("git"),
        {QStringLiteral("-C"), repoPath, QStringLiteral("show"), refPath},
        cancelToken, 10000);
    if (res.cancelled || isCancelled()) {
      return {};
    }
    if (!res.succeeded()) {
      const QString err = res.standardError.trimmed();
      setError(err.isEmpty()
                   ? QStringLiteral("Could not read image %1 from Git.").arg(refPath)
                   : QStringLiteral("Could not read image %1 from Git: %2").arg(refPath, err));
      return {};
    }
    if (res.standardOutput.size() > kMaxImageDiffBytes) {
      setError(tooLargeMessage(refPath));
      return {};
    }
    return res.standardOutput;
  };

  if (item.workingTree) {
    if (item.untracked) {
      pair.oldLabel = QStringLiteral("None");
      pair.newBytes = readDisk(item.filePath);
      pair.newLabel = QStringLiteral("Working tree");
      return finish();
    }

    if (scope == WorkingTreeDiffScope::Staged) {
      if (item.indexStatus == 'A' || item.status == 'A') {
        pair.oldLabel = QStringLiteral("None");
      } else {
        pair.oldBytes = readGitShow(QStringLiteral("HEAD:") + oldPath);
        pair.oldLabel = QStringLiteral("HEAD");
      }
      if (item.indexStatus == 'D') {
        pair.newLabel = QStringLiteral("Deleted");
      } else {
        pair.newBytes = readGitShow(QStringLiteral(":") + item.filePath);
        pair.newLabel = QStringLiteral("Staged");
      }
      return finish();
    }

    if (scope == WorkingTreeDiffScope::Unstaged) {
      // The unstaged side compares against the index entry for the current
      // path: a staged rename already moved the entry away from oldPath.
      if (item.indexStatus == 'D') {
        pair.oldLabel = QStringLiteral("None");
        pair.newLabel = QStringLiteral("Deleted");
        return finish();
      }
      pair.oldBytes = readGitShow(QStringLiteral(":") + item.filePath);
      pair.oldLabel = QStringLiteral("Staged");
      if (item.worktreeStatus == 'D') {
        pair.newLabel = QStringLiteral("Deleted");
      } else {
        pair.newBytes = readDisk(item.filePath);
        pair.newLabel = QStringLiteral("Working tree");
      }
      return finish();
    }

    if (item.status == 'A') {
      pair.oldLabel = QStringLiteral("None");
      pair.newBytes = readDisk(item.filePath);
      pair.newLabel = QStringLiteral("Working tree");
    } else if (item.status == 'D') {
      pair.oldBytes = readGitShow(QStringLiteral("HEAD:") + oldPath);
      pair.oldLabel = QStringLiteral("HEAD");
      pair.newLabel = QStringLiteral("Deleted");
    } else {
      pair.oldBytes = readGitShow(QStringLiteral("HEAD:") + oldPath);
      pair.oldLabel = QStringLiteral("HEAD");
      pair.newBytes = readDisk(item.filePath);
      pair.newLabel = QStringLiteral("Working tree");
    }
    return finish();
  }

  if (item.commitHash.isEmpty()) {
    return finish();
  }

  if (item.isAdded()) {
    pair.oldLabel = QStringLiteral("None");
    pair.newBytes = readGitShow(item.commitHash + QLatin1Char(':') + item.filePath);
    pair.newLabel = item.commitAbbrev;
  } else if (item.isDeleted()) {
    pair.oldBytes = readGitShow(item.commitHash + QStringLiteral("~1:") + oldPath);
    pair.oldLabel = QStringLiteral("Before %1").arg(item.commitAbbrev);
    pair.newLabel = QStringLiteral("Deleted");
  } else {
    pair.oldBytes = readGitShow(item.commitHash + QStringLiteral("~1:") + oldPath);
    pair.oldLabel = QStringLiteral("Before %1").arg(item.commitAbbrev);
    pair.newBytes = readGitShow(item.commitHash + QLatin1Char(':') + item.filePath);
    pair.newLabel = item.commitAbbrev;
  }
  return finish();
}

QString GitQuery::getCommitDiff(const QString &repoPath, const QList<GitItem> &items,
                                QString *errorMessage) {
  if (repoPath.isEmpty() || items.isEmpty()) {
    return QString();
  }

  // A group of uncommitted changes has no commit to show; its diff is the
  // working tree against HEAD, one file at a time.
  const bool anyWorkingTree = std::any_of(items.cbegin(), items.cend(),
                                          [](const GitItem &item) { return item.workingTree; });
  if (anyWorkingTree) {
    QStringList chunks;
    for (const GitItem &item : items) {
      if (!item.workingTree) {
        continue;
      }
      QString diffError;
      const QString diff = getWorkingTreeDiff(repoPath, item, &diffError);
      if (!diffError.isEmpty()) {
        if (errorMessage) {
          *errorMessage = diffError;
        }
        return QString();
      }
      if (!diff.trimmed().isEmpty()) {
        chunks.append(diff);
      }
    }
    return chunks.join(QStringLiteral("\n"));
  }

  const QString commitHash = items.first().commitHash;
  if (commitHash.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Commit hash is empty.");
    }
    return QString();
  }

  const QStringList paths = itemPaths(items);
  if (paths.isEmpty()) {
    return QString();
  }

  // --format= suppresses the "commit <hash> / Author: / Date: / message" header
  // git show prints by default: the coalesced view shows the change, not the
  // commit message a second time.
  QStringList args = {
      QStringLiteral("-C"),
      repoPath,
      QStringLiteral("show"),
      QStringLiteral("--format="),
      QStringLiteral("--no-color"),
      QStringLiteral("-M"),
      commitHash,
      QStringLiteral("--"),
  };
  args.append(paths);

  const CommonUi::ProcessResult res =
      CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, 15000);

  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = res.standardError.isEmpty()
                          ? QStringLiteral("Could not load diff for commit %1").arg(commitHash)
                          : res.standardError;
    }
    return QString();
  }

  return QString::fromUtf8(res.standardOutput);
}
