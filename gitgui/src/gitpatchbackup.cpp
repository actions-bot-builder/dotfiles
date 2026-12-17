#include "gitpatchbackup.h"

#include <common-qt/process_runner.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace {

constexpr int kTimeoutMs = 15000;
constexpr int kMaxEntries = 200;

CommonUi::ProcessResult runGit(const QString &repoPath, const QStringList &arguments,
                               const QByteArray &stdinData = QByteArray()) {
  QStringList args{QStringLiteral("-C"), repoPath};
  args.append(arguments);
  return CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, kTimeoutMs,
                                          QProcessEnvironment(), stdinData);
}

QString canonicalRoot(const QString &repositoryRoot) {
  const QString canonical = QFileInfo(repositoryRoot).canonicalFilePath();
  return canonical.isEmpty() ? QDir::cleanPath(QFileInfo(repositoryRoot).absoluteFilePath())
                            : canonical;
}

QString gitDirectory(const QString &repoPath) {
  const CommonUi::ProcessResult result =
      runGit(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--absolute-git-dir")});
  if (result.succeeded()) {
    const QString path = QString::fromUtf8(result.standardOutput).trimmed();
    if (!path.isEmpty()) {
      return QDir::cleanPath(path);
    }
  }
  const QFileInfo dotGit(QDir(repoPath).filePath(QStringLiteral(".git")));
  return dotGit.isDir() ? QDir::cleanPath(dotGit.absoluteFilePath()) : QString();
}

bool writeFileAtomically(const QString &path, const QByteArray &data) {
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    return false;
  }
  if (file.write(data) != data.size()) {
    file.cancelWriting();
    return false;
  }
  return file.commit();
}

bool readTextFile(const QString &path, QString *text) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  *text = QString::fromUtf8(file.readAll());
  return true;
}

void pruneOldEntries(const QString &storagePath) {
  const QStringList names = QDir(storagePath).entryList(QDir::Dirs | QDir::NoDotAndDotDot,
                                                         QDir::Name);
  // Directory names start with a UTC timestamp, so lexical order is age order.
  if (names.size() <= kMaxEntries) {
    return;
  }
  for (int i = 0; i < names.size() - kMaxEntries; ++i) {
    const QString entryPath = QDir(storagePath).filePath(names.at(i));
    QDir dir(entryPath);
    const QStringList files = dir.entryList(QDir::Files | QDir::Hidden);
    for (const QString &name : files) {
      QFile::remove(dir.filePath(name));
    }
    QDir().rmdir(entryPath);
  }
}

} // namespace

QString PatchBackupEntry::combinedPatch() const {
  QString text = worktreePatch;
  if (!indexPatch.trimmed().isEmpty()) {
    if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n'))) {
      text.append(QLatin1Char('\n'));
    }
    text += indexPatch;
  }
  return text;
}

QString GitPatchBackup::storageDirectory(const QString &repoPath) {
  if (repoPath.isEmpty()) {
    return QString();
  }
  const QString gitDir = gitDirectory(repoPath);
  if (gitDir.isEmpty()) {
    return QString();
  }
  return QDir(gitDir).filePath(QStringLiteral("gitgui-revert"));
}

PatchBackupEntry GitPatchBackup::record(const QString &repoPath, const QString &operation,
                                        const QString &summary, const QStringList &files,
                                        const QString &worktreePatch, const QString &indexPatch,
                                        QString *errorMessage) {
  PatchBackupEntry entry;
  if (repoPath.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Repository path is empty.");
    }
    return entry;
  }
  const QString storage = storageDirectory(repoPath);
  if (storage.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not locate the repository git directory.");
    }
    return entry;
  }
  if (!QDir().mkpath(storage)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not create the backup directory.");
    }
    return entry;
  }

  const QDateTime now = QDateTime::currentDateTimeUtc();
  const QString stamp = now.toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
  QString id;
  for (int attempt = 0; attempt < 10; ++attempt) {
    const QString suffix = QUuid::createUuid().toString(QUuid::Id128).left(6);
    id = stamp + QLatin1Char('-') + suffix;
    if (!QFileInfo::exists(QDir(storage).filePath(id))) {
      break;
    }
  }
  const QString entryDir = QDir(storage).filePath(id);
  if (!QDir().mkpath(entryDir)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not create the backup entry directory.");
    }
    return entry;
  }

  const QString worktreePath = QDir(entryDir).filePath(QStringLiteral("worktree.patch"));
  const QString indexPath = QDir(entryDir).filePath(QStringLiteral("index.patch"));
  if (!worktreePatch.isEmpty() &&
      !writeFileAtomically(worktreePath, worktreePatch.toUtf8())) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not write the working-tree backup patch.");
    }
    return entry;
  }
  if (!indexPatch.isEmpty() && !writeFileAtomically(indexPath, indexPatch.toUtf8())) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not write the index backup patch.");
    }
    return entry;
  }

  QJsonObject meta;
  meta.insert(QStringLiteral("version"), 1);
  meta.insert(QStringLiteral("operation"), operation);
  meta.insert(QStringLiteral("summary"), summary);
  QJsonArray fileArray;
  for (const QString &file : files) {
    fileArray.append(file);
  }
  meta.insert(QStringLiteral("files"), fileArray);
  meta.insert(QStringLiteral("createdAt"), now.toMSecsSinceEpoch());
  meta.insert(QStringLiteral("hasWorktreePatch"), !worktreePatch.isEmpty());
  meta.insert(QStringLiteral("hasIndexPatch"), !indexPatch.isEmpty());
  const QByteArray metaBytes = QJsonDocument(meta).toJson(QJsonDocument::Compact);
  if (!writeFileAtomically(QDir(entryDir).filePath(QStringLiteral("meta.json")), metaBytes)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not write the backup metadata.");
    }
    return entry;
  }

  pruneOldEntries(storage);

  entry.id = std::move(id);
  entry.repositoryRoot = canonicalRoot(repoPath);
  entry.operation = operation;
  entry.summary = summary;
  entry.files = files;
  entry.createdAt = now;
  entry.worktreePatch = worktreePatch;
  entry.indexPatch = indexPatch;
  return entry;
}

QList<PatchBackupEntry> GitPatchBackup::list(const QString &repoPath, QString *errorMessage) {
  QList<PatchBackupEntry> entries;
  if (repoPath.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Repository path is empty.");
    }
    return entries;
  }
  const QString storage = storageDirectory(repoPath);
  if (storage.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not locate the repository git directory.");
    }
    return entries;
  }
  const QDir storageDir(storage);
  if (!storageDir.exists()) {
    return entries;
  }

  const QString canonical = canonicalRoot(repoPath);
  QString lastError;
  const QStringList names = storageDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QString &name : names) {
    const QDir entryDir(storageDir.filePath(name));
    QFile metaFile(entryDir.filePath(QStringLiteral("meta.json")));
    if (!metaFile.open(QIODevice::ReadOnly)) {
      lastError = QStringLiteral("Skipped unreadable backup entry %1.").arg(name);
      continue;
    }
    const QJsonObject meta = QJsonDocument::fromJson(metaFile.readAll()).object();
    if (meta.isEmpty()) {
      lastError = QStringLiteral("Skipped corrupt backup entry %1.").arg(name);
      continue;
    }

    PatchBackupEntry entry;
    entry.id = name;
    entry.repositoryRoot = canonical;
    entry.operation = meta.value(QStringLiteral("operation")).toString();
    entry.summary = meta.value(QStringLiteral("summary")).toString();
    const QJsonArray files = meta.value(QStringLiteral("files")).toArray();
    for (const auto &value : files) {
      const QString path = value.toString();
      if (!path.isEmpty()) {
        entry.files.append(path);
      }
    }
    const qint64 createdMs = meta.value(QStringLiteral("createdAt")).toInteger();
    if (createdMs > 0) {
      entry.createdAt = QDateTime::fromMSecsSinceEpoch(createdMs, QTimeZone::UTC);
    }
    if (!readTextFile(entryDir.filePath(QStringLiteral("worktree.patch")),
                      &entry.worktreePatch) &&
        meta.value(QStringLiteral("hasWorktreePatch")).toBool()) {
      lastError = QStringLiteral("Skipped backup entry %1 with a missing working-tree patch.")
                      .arg(name);
      continue;
    }
    if (!readTextFile(entryDir.filePath(QStringLiteral("index.patch")), &entry.indexPatch) &&
        meta.value(QStringLiteral("hasIndexPatch")).toBool()) {
      lastError = QStringLiteral("Skipped backup entry %1 with a missing index patch.").arg(name);
      continue;
    }
    entries.append(entry);
  }

  if (errorMessage && !lastError.isEmpty()) {
    *errorMessage = std::move(lastError);
  }
  std::sort(entries.begin(), entries.end(),
            [](const PatchBackupEntry &left, const PatchBackupEntry &right) {
              const qint64 leftMs =
                  left.createdAt.isValid() ? left.createdAt.toMSecsSinceEpoch() : 0;
              const qint64 rightMs =
                  right.createdAt.isValid() ? right.createdAt.toMSecsSinceEpoch() : 0;
              if (leftMs != rightMs) {
                return leftMs > rightMs;
              }
              return left.id > right.id;
            });
  return entries;
}

QList<PatchBackupEntry> GitPatchBackup::listForRepositories(const QStringList &repositoryRoots,
                                                            QString *errorMessage) {
  QList<PatchBackupEntry> entries;
  QString lastError;
  for (const QString &root : repositoryRoots) {
    if (root.trimmed().isEmpty()) {
      continue;
    }
    QString error;
    entries.append(list(root, &error));
    if (!error.isEmpty()) {
      lastError = std::move(error);
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const PatchBackupEntry &left, const PatchBackupEntry &right) {
              const qint64 leftMs =
                  left.createdAt.isValid() ? left.createdAt.toMSecsSinceEpoch() : 0;
              const qint64 rightMs =
                  right.createdAt.isValid() ? right.createdAt.toMSecsSinceEpoch() : 0;
              if (leftMs != rightMs) {
                return leftMs > rightMs;
              }
              return left.id > right.id;
            });
  if (errorMessage && !lastError.isEmpty()) {
    *errorMessage = std::move(lastError);
  }
  return entries;
}

QString GitPatchBackup::combinedPatchFor(const QList<PatchBackupEntry> &entries) {
  QList<PatchBackupEntry> ordered = entries;
  std::sort(ordered.begin(), ordered.end(),
            [](const PatchBackupEntry &left, const PatchBackupEntry &right) {
              const qint64 leftMs =
                  left.createdAt.isValid() ? left.createdAt.toMSecsSinceEpoch() : 0;
              const qint64 rightMs =
                  right.createdAt.isValid() ? right.createdAt.toMSecsSinceEpoch() : 0;
              if (leftMs != rightMs) {
                return leftMs > rightMs;
              }
              return left.id > right.id;
            });
  QString combined;
  for (const PatchBackupEntry &entry : ordered) {
    const QString patch = entry.combinedPatch();
    if (patch.trimmed().isEmpty()) {
      continue;
    }
    if (!combined.isEmpty() && !combined.endsWith(QLatin1Char('\n'))) {
      combined.append(QLatin1Char('\n'));
    }
    combined += patch;
    if (!combined.endsWith(QLatin1Char('\n'))) {
      combined.append(QLatin1Char('\n'));
    }
  }
  return combined;
}

QList<PatchBackupApplyOutcome> GitPatchBackup::applyCombined(
    const QList<PatchBackupEntry> &entries) {
  QList<PatchBackupApplyOutcome> outcomes;
  QStringList roots;
  QHash<QString, QList<PatchBackupEntry>> byRoot;
  for (const PatchBackupEntry &entry : entries) {
    const QString root = canonicalRoot(entry.repositoryRoot);
    if (root.isEmpty()) {
      continue;
    }
    if (!roots.contains(root)) {
      roots.append(root);
    }
    byRoot[root].append(entry);
  }

  for (const QString &root : roots) {
    QList<PatchBackupEntry> ordered = byRoot.value(root);
    std::sort(ordered.begin(), ordered.end(),
              [](const PatchBackupEntry &left, const PatchBackupEntry &right) {
                const qint64 leftMs =
                    left.createdAt.isValid() ? left.createdAt.toMSecsSinceEpoch() : 0;
                const qint64 rightMs =
                    right.createdAt.isValid() ? right.createdAt.toMSecsSinceEpoch() : 0;
                if (leftMs != rightMs) {
                  return leftMs > rightMs;
                }
                return left.id > right.id;
              });

    PatchBackupApplyOutcome outcome;
    outcome.repositoryRoot = root;
    outcome.ok = true;

    for (const PatchBackupEntry &entry : std::as_const(ordered)) {
      if (entry.worktreePatch.trimmed().isEmpty() && entry.indexPatch.trimmed().isEmpty()) {
        continue;
      }
      const auto applyPatch = [&](const QString &patch, bool cached, bool reverse) -> QString {
        if (patch.trimmed().isEmpty()) {
          return QString();
        }
        QStringList args{QStringLiteral("apply"), QStringLiteral("--whitespace=nowarn")};
        if (cached) {
          args << QStringLiteral("--cached");
        }
        if (reverse) {
          args << QStringLiteral("-R");
        }
        args << QStringLiteral("-");
        const CommonUi::ProcessResult result =
            runGit(root, args, patch.toUtf8());
        if (result.succeeded()) {
          return QString();
        }
        if (!result.started) {
          return result.errorString.isEmpty() ? QStringLiteral("Could not run git apply.")
                                              : result.errorString;
        }
        if (result.timedOut) {
          return QStringLiteral("git apply timed out.");
        }
        const QString stderrText = result.standardError.trimmed();
        return stderrText.isEmpty()
                   ? QStringLiteral("git apply failed with code %1.").arg(result.exitCode)
                   : stderrText;
      };

      // Apply the working-tree layer first, then the index layer. If the index
      // layer fails, undo the working-tree change so one entry is atomic; on
      // failure stop for this repository and report what happened.
      QString error = applyPatch(entry.worktreePatch, false, false);
      const bool worktreeApplied = error.isEmpty() && !entry.worktreePatch.trimmed().isEmpty();
      if (error.isEmpty()) {
        error = applyPatch(entry.indexPatch, true, false);
        if (!error.isEmpty() && worktreeApplied) {
          const QString rollbackError = applyPatch(entry.worktreePatch, false, true);
          if (!rollbackError.isEmpty()) {
            error += QStringLiteral(" (working-tree rollback failed: %1)").arg(rollbackError);
          }
        }
      }
      if (!error.isEmpty()) {
        outcome.ok = false;
        outcome.error =
            entry.summary.isEmpty()
                ? error
                : QStringLiteral("%1: %2").arg(entry.summary, error);
        break;
      }
      ++outcome.appliedCount;
    }

    outcomes.append(outcome);
  }
  return outcomes;
}

bool GitPatchBackup::remove(const QString &repoPath, const PatchBackupEntry &entry,
                            QString *errorMessage) {
  if (repoPath.isEmpty() || entry.id.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("No backup entry to delete.");
    }
    return false;
  }
  const QString storage = storageDirectory(repoPath);
  if (storage.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not locate the repository git directory.");
    }
    return false;
  }
  const QString entryDir = QDir(storage).filePath(entry.id);
  const QDir dir(entryDir);
  if (!dir.exists()) {
    return true;
  }
  const QStringList files = dir.entryList(QDir::Files | QDir::Hidden);
  for (const QString &name : files) {
    if (!QFile::remove(dir.filePath(name))) {
      if (errorMessage) {
        *errorMessage = QStringLiteral("Could not delete %1.").arg(name);
      }
      return false;
    }
  }
  if (!QDir().rmdir(entryDir)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not delete the backup directory.");
    }
    return false;
  }
  return true;
}
