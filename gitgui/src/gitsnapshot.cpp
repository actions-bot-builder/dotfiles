#include "gitsnapshot.h"

#include <common-qt/process_runner.h>

#include <common-qt/prelude.h>

namespace {

constexpr int kMaxSnapshots = 50;

QString cleanOutput(const CommonUi::ProcessResult &result) {
  return QString::fromUtf8(result.standardOutput).trimmed();
}

QString failureMessage(const CommonUi::ProcessResult &result, const QString &fallback) {
  if (!result.started) {
    return result.errorString.isEmpty() ? fallback : result.errorString;
  }
  if (result.timedOut) {
    return QStringLiteral("%1 (timed out)").arg(fallback);
  }
  const QString stderrText = result.standardError.trimmed();
  return stderrText.isEmpty() ? fallback : stderrText;
}

QString headRevision(const QString &repoPath) {
  const CommonUi::ProcessResult result = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("rev-parse"), QStringLiteral("--verify"),
       QStringLiteral("--quiet"), QStringLiteral("HEAD")},
      5000);
  return result.succeeded() ? cleanOutput(result) : QString();
}

QString treeForCommit(const QString &repoPath, const QString &commitHash) {
  if (commitHash.isEmpty()) {
    return {};
  }
  const CommonUi::ProcessResult result = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("rev-parse"), QStringLiteral("--verify"),
       QStringLiteral("--quiet"), commitHash + QStringLiteral("^{tree}")},
      5000);
  return result.succeeded() ? cleanOutput(result) : QString();
}

QString parseBaseFromBody(const QString &body) {
  for (const QString &line : body.split(QLatin1Char('\n'))) {
    const QString trimmed = line.trimmed();
    if (trimmed.startsWith(QStringLiteral("Base:"))) {
      const QString value = trimmed.mid(5).trimmed();
      return value == QStringLiteral("(unborn)") ? QString() : value;
    }
  }
  return {};
}

struct SnapshotTreeEntry {
  QString mode;
  QString type;
  QString objectSha;
};

QHash<QString, SnapshotTreeEntry> readTreeEntries(const QString &repoPath,
                                                  const QString &commitHash,
                                                  QString *errorMessage) {
  QHash<QString, SnapshotTreeEntry> entries;
  const CommonUi::ProcessResult result = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("ls-tree"), QStringLiteral("-r"),
       QStringLiteral("-z"), commitHash},
      15000);
  if (!result.succeeded()) {
    if (errorMessage) {
      *errorMessage = failureMessage(result, QStringLiteral("Could not read snapshot tree"));
    }
    return entries;
  }

  const QList<QByteArray> records = result.standardOutput.split('\0');
  for (const QByteArray &record : records) {
    if (record.isEmpty()) {
      continue;
    }
    const int tabIndex = record.indexOf('\t');
    if (tabIndex <= 0) {
      continue;
    }
    const QStringList meta =
        QString::fromUtf8(record.left(tabIndex)).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (meta.size() < 3) {
      continue;
    }
    const QString path = QString::fromUtf8(record.mid(tabIndex + 1));
    if (!path.isEmpty()) {
      entries.insert(path, {meta.at(0), meta.at(1), meta.at(2)});
    }
  }
  return entries;
}

void pruneOldSnapshots(const QString &repoPath) {
  const QList<GitSnapshotInfo> all = GitSnapshot::list(repoPath);
  for (int i = kMaxSnapshots; i < all.size(); ++i) {
    GitSnapshot::remove(repoPath, all.at(i));
  }
}

bool isSafeRelativePath(const QString &repoPath, const QString &relativePath) {
  if (relativePath.isEmpty() || QFileInfo(relativePath).isAbsolute()) {
    return false;
  }
  const QString repoRoot = QDir::cleanPath(QFileInfo(repoPath).absoluteFilePath());
  const QString target = QDir::cleanPath(QDir(repoRoot).absoluteFilePath(relativePath));
  return target.startsWith(repoRoot + QLatin1Char('/'));
}

} // namespace

QString GitSnapshot::workingTreeSha(const QString &repoPath, QString *errorMessage) {
  if (repoPath.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Repository path is empty.");
    }
    return {};
  }

  QTemporaryDir tempDir;
  if (!tempDir.isValid()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not create temporary directory for shadow index.");
    }
    return {};
  }

  // Never pre-create this file: git refuses a 0-byte index file, whereas a
  // non-existent path initialises a fresh index without touching `.git/index`.
  const QString tempIndex = tempDir.filePath(QStringLiteral("index"));
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("GIT_INDEX_FILE"), tempIndex);

  const QString head = headRevision(repoPath);
  if (!head.isEmpty()) {
    CommonUi::ProcessRunner::runSync(
        QStringLiteral("git"),
        {QStringLiteral("-C"), repoPath, QStringLiteral("read-tree"), head}, 15000, env);
  }

  // `--ignore-errors` prevents a single unreadable or transient file touched by
  // a background process from aborting the snapshot of the remaining tree.
  const CommonUi::ProcessResult addRes = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("add"), QStringLiteral("-A"),
       QStringLiteral("--ignore-errors")},
      30000, env);
  if (!addRes.started || addRes.timedOut) {
    if (errorMessage) {
      *errorMessage = failureMessage(addRes, QStringLiteral("Could not stage shadow index"));
    }
    return {};
  }

  const CommonUi::ProcessResult writeRes = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("write-tree")}, 15000, env);
  if (!writeRes.succeeded()) {
    if (errorMessage) {
      *errorMessage = failureMessage(writeRes, QStringLiteral("Could not write snapshot tree"));
    }
    return {};
  }

  return cleanOutput(writeRes);
}

GitSnapshotInfo GitSnapshot::create(const QString &repoPath, const QString &label,
                                    bool skipIfUnchanged, QString *errorMessage) {
  if (repoPath.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Repository path is empty.");
    }
    return {};
  }

  const QString treeSha = workingTreeSha(repoPath, errorMessage);
  if (treeSha.isEmpty()) {
    return {};
  }

  const QString head = headRevision(repoPath);
  if (skipIfUnchanged) {
    const QList<GitSnapshotInfo> existing = list(repoPath);
    if (!existing.isEmpty()) {
      const GitSnapshotInfo &latest = existing.first();
      const QString latestTree =
          latest.treeHash.isEmpty() ? treeForCommit(repoPath, latest.commitHash) : latest.treeHash;
      if (latestTree == treeSha && latest.baseCommit == head) {
        return latest;
      }
    }
  }

  QString subject = label.simplified();
  subject.remove(QChar(0x1f));
  subject.remove(QChar('\0'));
  if (subject.isEmpty()) {
    subject = QStringLiteral("Manual snapshot");
  }
  const QString body =
      QStringLiteral("Base: %1").arg(head.isEmpty() ? QStringLiteral("(unborn)") : head);

  QStringList commitArgs{QStringLiteral("-C"), repoPath, QStringLiteral("commit-tree"), treeSha};
  if (!head.isEmpty()) {
    commitArgs << QStringLiteral("-p") << head;
  }
  commitArgs << QStringLiteral("-m") << subject << QStringLiteral("-m") << body;

  CommonUi::ProcessResult commitRes =
      CommonUi::ProcessRunner::runSync(QStringLiteral("git"), commitArgs, 15000);
  if (!commitRes.succeeded()) {
    QProcessEnvironment fallbackEnv = QProcessEnvironment::systemEnvironment();
    fallbackEnv.insert(QStringLiteral("GIT_AUTHOR_NAME"), QStringLiteral("gitgui"));
    fallbackEnv.insert(QStringLiteral("GIT_AUTHOR_EMAIL"), QStringLiteral("gitgui@localhost"));
    fallbackEnv.insert(QStringLiteral("GIT_COMMITTER_NAME"), QStringLiteral("gitgui"));
    fallbackEnv.insert(QStringLiteral("GIT_COMMITTER_EMAIL"), QStringLiteral("gitgui@localhost"));
    commitRes =
        CommonUi::ProcessRunner::runSync(QStringLiteral("git"), commitArgs, 15000, fallbackEnv);
  }

  if (!commitRes.succeeded()) {
    if (errorMessage) {
      *errorMessage = failureMessage(commitRes, QStringLiteral("Could not create snapshot commit"));
    }
    return {};
  }

  const QString commitHash = cleanOutput(commitRes);
  const QString stamp =
      QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
  const QString suffix = QUuid::createUuid().toString(QUuid::Id128).left(6);
  const QString refName = QString::fromLatin1(kRefPrefix) + stamp + QLatin1Char('-') + suffix;

  const CommonUi::ProcessResult refRes = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("update-ref"), refName, commitHash}, 5000);
  if (!refRes.succeeded()) {
    if (errorMessage) {
      *errorMessage = failureMessage(refRes, QStringLiteral("Could not record snapshot reference"));
    }
    return {};
  }

  pruneOldSnapshots(repoPath);

  GitSnapshotInfo info;
  info.refName = refName;
  info.commitHash = commitHash;
  info.commitAbbrev = commitHash.left(8);
  info.treeHash = treeSha;
  info.baseCommit = head;
  info.label = subject;
  info.createdAt = QDateTime::currentDateTime();
  return info;
}

QList<GitSnapshotInfo> GitSnapshot::list(const QString &repoPath, QString *errorMessage) {
  QList<GitSnapshotInfo> snapshots;
  if (repoPath.isEmpty()) {
    return snapshots;
  }

  const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("for-each-ref"),
       QStringLiteral("--sort=-creatordate"),
       QStringLiteral("--format=%(refname)%1f%(objectname)%1f%(creatordate:unix)%1f"
                      "%(contents:subject)%1f%(contents:body)%00"),
       QString::fromLatin1(kRefPrefix)},
      10000);
  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = failureMessage(res, QStringLiteral("Could not list snapshots"));
    }
    return snapshots;
  }

  const QList<QByteArray> records = res.standardOutput.split('\0');
  for (const QByteArray &rawRecord : records) {
    // Strip leading newline git for-each-ref emits between records.
    const QString record = QString::fromUtf8(rawRecord).trimmed();
    if (record.isEmpty()) {
      continue;
    }
    const QStringList parts = record.split(QChar(0x1f));
    if (parts.size() < 4) {
      continue;
    }

    GitSnapshotInfo info;
    info.refName = parts.at(0);
    info.commitHash = parts.at(1);
    info.commitAbbrev = info.commitHash.left(8);
    bool ok = false;
    const qint64 epoch = parts.at(2).toLongLong(&ok);
    if (ok && epoch > 0) {
      info.createdAt = QDateTime::fromSecsSinceEpoch(epoch);
    }
    info.label = parts.at(3);
    if (parts.size() >= 5) {
      info.baseCommit = parseBaseFromBody(parts.at(4));
    }
    if (info.isValid()) {
      snapshots.append(info);
    }
  }
  return snapshots;
}

bool GitSnapshot::remove(const QString &repoPath, const GitSnapshotInfo &snapshot,
                         QString *errorMessage) {
  if (repoPath.isEmpty() || snapshot.refName.isEmpty()) {
    return false;
  }
  const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("update-ref"), QStringLiteral("-d"),
       snapshot.refName},
      5000);
  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = failureMessage(res, QStringLiteral("Could not delete snapshot"));
    }
    return false;
  }
  return true;
}

QList<SnapshotDiffItem> GitSnapshot::diffAgainstWorkingTree(const QString &repoPath,
                                                            const GitSnapshotInfo &snapshot,
                                                            const QString &currentTreeSha,
                                                            QString *errorMessage) {
  QList<SnapshotDiffItem> items;
  if (repoPath.isEmpty() || !snapshot.isValid()) {
    return items;
  }

  const QString currentTree =
      currentTreeSha.isEmpty() ? workingTreeSha(repoPath, errorMessage) : currentTreeSha;
  if (currentTree.isEmpty()) {
    return items;
  }

  const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("diff"), QStringLiteral("--name-status"),
       QStringLiteral("--no-renames"), QStringLiteral("-z"), currentTree, snapshot.commitHash},
      15000);
  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = failureMessage(res, QStringLiteral("Could not diff snapshot"));
    }
    return items;
  }

  const QList<QByteArray> fields = res.standardOutput.split('\0');
  for (int i = 0; i + 1 < fields.size(); i += 2) {
    const QString statusStr = QString::fromUtf8(fields.at(i)).trimmed();
    const QString path = QString::fromUtf8(fields.at(i + 1));
    if (statusStr.isEmpty() || path.isEmpty()) {
      continue;
    }

    SnapshotDiffItem item;
    item.filePath = path;
    item.status = statusStr.at(0);
    if (item.status == 'D') {
      item.action = SnapshotRestoreAction::DeleteAdded;
      item.summary = QStringLiteral("Delete (added after snapshot)");
    } else if (item.status == 'A') {
      item.action = SnapshotRestoreAction::RestoreFile;
      item.summary = QStringLiteral("Restore deleted file");
    } else {
      item.action = SnapshotRestoreAction::RestoreFile;
      item.summary = QStringLiteral("Restore to snapshot");
    }
    items.append(item);
  }
  return items;
}

QString GitSnapshot::diffFileAgainstWorkingTree(const QString &repoPath,
                                                  const GitSnapshotInfo &snapshot,
                                                  const QString &filePath,
                                                  const QString &currentTreeSha,
                                                  QString *errorMessage) {
  if (repoPath.isEmpty() || !snapshot.isValid() || filePath.isEmpty()) {
    return {};
  }

  const QString currentTree =
      currentTreeSha.isEmpty() ? workingTreeSha(repoPath, errorMessage) : currentTreeSha;
  if (currentTree.isEmpty()) {
    return {};
  }

  const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), repoPath, QStringLiteral("diff"), QStringLiteral("--no-color"),
       currentTree, snapshot.commitHash, QStringLiteral("--"), filePath},
      15000);
  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = failureMessage(res, QStringLiteral("Could not load snapshot diff"));
    }
    return {};
  }
  return QString::fromUtf8(res.standardOutput);
}

QList<SnapshotOutcome> GitSnapshot::restore(const QString &repoPath,
                                            const GitSnapshotInfo &snapshot,
                                            const QList<SnapshotDiffItem> &items) {
  QList<SnapshotOutcome> outcomes;
  if (repoPath.isEmpty() || !snapshot.isValid() || items.isEmpty()) {
    return outcomes;
  }

  bool needsTree = false;
  for (const SnapshotDiffItem &item : items) {
    if (item.action == SnapshotRestoreAction::RestoreFile) {
      needsTree = true;
      break;
    }
  }

  QString treeError;
  const QHash<QString, SnapshotTreeEntry> treeEntries =
      needsTree ? readTreeEntries(repoPath, snapshot.commitHash, &treeError)
                : QHash<QString, SnapshotTreeEntry>{};

  for (const SnapshotDiffItem &item : items) {
    SnapshotOutcome outcome;
    outcome.filePath = item.filePath;

    if (!isSafeRelativePath(repoPath, item.filePath)) {
      outcome.error = QStringLiteral("Unsafe path outside repository");
      outcomes.append(outcome);
      continue;
    }

    const QString fullPath = QDir(repoPath).filePath(item.filePath);

    if (item.action == SnapshotRestoreAction::DeleteAdded) {
      const QFileInfo info(fullPath);
      if (info.exists() || info.isSymLink()) {
        if (info.isDir() && !info.isSymLink()) {
          outcome.error = QStringLiteral("Path is a directory");
        } else if (!QFile::remove(fullPath)) {
          outcome.error = QStringLiteral("Could not delete %1").arg(item.filePath);
        }
      }
      outcome.ok = outcome.error.isEmpty();
      outcomes.append(outcome);
      continue;
    }

    if (!treeError.isEmpty()) {
      outcome.error = treeError;
      outcomes.append(outcome);
      continue;
    }

    const auto it = treeEntries.constFind(item.filePath);
    if (it == treeEntries.constEnd()) {
      outcome.error = QStringLiteral("Path missing from snapshot");
      outcomes.append(outcome);
      continue;
    }
    const SnapshotTreeEntry &entry = it.value();
    if (entry.type != QLatin1String("blob")) {
      outcome.error = QStringLiteral("Cannot restore non-file entry (%1)").arg(entry.type);
      outcomes.append(outcome);
      continue;
    }

    const CommonUi::ProcessResult blobRes = CommonUi::ProcessRunner::runSync(
        QStringLiteral("git"),
        {QStringLiteral("-C"), repoPath, QStringLiteral("cat-file"), QStringLiteral("blob"),
         entry.objectSha},
        15000);
    if (!blobRes.succeeded()) {
      outcome.error =
          failureMessage(blobRes, QStringLiteral("Could not read blob for %1").arg(item.filePath));
      outcomes.append(outcome);
      continue;
    }

    const QString parentDir = QFileInfo(fullPath).absolutePath();
    if (!QDir().mkpath(parentDir)) {
      outcome.error = QStringLiteral("Could not create directory %1").arg(parentDir);
      outcomes.append(outcome);
      continue;
    }

    const QFileInfo existingInfo(fullPath);
    if (entry.mode == QLatin1String("120000")) {
      if ((existingInfo.exists() || existingInfo.isSymLink()) && !QFile::remove(fullPath)) {
        outcome.error = QStringLiteral("Could not replace %1").arg(item.filePath);
        outcomes.append(outcome);
        continue;
      }
      if (!QFile::link(QString::fromUtf8(blobRes.standardOutput), fullPath)) {
        outcome.error = QStringLiteral("Could not restore symlink %1").arg(item.filePath);
        outcomes.append(outcome);
        continue;
      }
      outcome.ok = true;
      outcomes.append(outcome);
      continue;
    }

    if (existingInfo.isSymLink() && !QFile::remove(fullPath)) {
      outcome.error = QStringLiteral("Could not replace symlink %1").arg(item.filePath);
      outcomes.append(outcome);
      continue;
    }

    QSaveFile file(fullPath);
    if (!file.open(QIODevice::WriteOnly)) {
      outcome.error = file.errorString().isEmpty()
                          ? QStringLiteral("Could not open %1 for writing").arg(item.filePath)
                          : file.errorString();
      outcomes.append(outcome);
      continue;
    }
    if (file.write(blobRes.standardOutput) != blobRes.standardOutput.size() || !file.commit()) {
      outcome.error = file.errorString().isEmpty()
                          ? QStringLiteral("Could not write %1").arg(item.filePath)
                          : file.errorString();
      file.cancelWriting();
      outcomes.append(outcome);
      continue;
    }

    QFileDevice::Permissions perms = QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                     QFileDevice::ReadGroup | QFileDevice::ReadOther;
    if (entry.mode == QLatin1String("100755")) {
      perms |= QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther;
    }
    QFile::setPermissions(fullPath, perms);

    outcome.ok = true;
    outcomes.append(outcome);
  }

  return outcomes;
}
