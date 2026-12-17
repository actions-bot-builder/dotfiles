#include "gitquery.h"
#include <common-qt/core.h>

#include <QFileInfo>

#include <common-qt/prelude.h>

namespace {

QString workingTreeFingerprint(const QList<GitItem> &items, const QString &repoPath) {
  QStringList parts;
  parts.reserve(items.size());
  for (const GitItem &item : items) {
    const QFileInfo file(repoPath + QStringLiteral("/") + item.filePath);
    parts.append(QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
                     .arg(item.filePath, QString(item.status), item.oldFilePath,
                          QString(QChar::fromLatin1(item.indexStatus)),
                          QString(QChar::fromLatin1(item.worktreeStatus)))
                     .arg(file.lastModified().toMSecsSinceEpoch())
                     .arg(file.size()));
  }
  return parts.join(QLatin1Char('\n'));
}

QList<GitItem> parseNameStatusOutput(const QByteArray &output) {
  QList<GitItem> results;
  const QList<QByteArray> fields = output.split('\0');
  GitItem currentCommit;
  for (int index = 0; index < fields.size(); ++index) {
    QByteArray field = fields.at(index);
    if (field.isEmpty()) {
      continue;
    }

    if (field.startsWith("COMMIT:")) {
      const int newline = field.indexOf('\n');
      const QByteArray header = newline >= 0 ? field.left(newline) : field;
      const QStringList parts = QString::fromUtf8(header.mid(7)).split(QChar(0x1f));
      if (parts.size() >= 6) {
        currentCommit.commitHash = parts.at(0);
        currentCommit.commitAbbrev = parts.at(1);
        currentCommit.commitDate = parts.at(2);
        bool timestampOk = false;
        const qint64 timestamp = parts.at(3).toLongLong(&timestampOk);
        currentCommit.commitTimestamp =
            timestampOk ? QDateTime::fromSecsSinceEpoch(timestamp, QTimeZone(QTimeZone::UTC))
                        : QDateTime();
        currentCommit.author = parts.at(4);
        currentCommit.commitSubject = parts.mid(5).join(QChar(0x1f));
      }
      field = newline >= 0 ? field.mid(newline + 1) : QByteArray();
      if (field.isEmpty()) {
        continue;
      }
    }

    const QString statusStr = QString::fromUtf8(field).trimmed();
    if (statusStr.isEmpty()) {
      continue;
    }
    const QChar statusCode = statusStr.at(0);

    GitItem item;
    item.commitHash = currentCommit.commitHash;
    item.commitAbbrev = currentCommit.commitAbbrev;
    item.commitDate = currentCommit.commitDate;
    item.commitTimestamp = currentCommit.commitTimestamp;
    item.author = currentCommit.author;
    item.commitSubject = currentCommit.commitSubject;
    item.status = statusCode;

    const bool hasOriginalPath = statusCode == 'R' || statusCode == 'C';
    if (hasOriginalPath) {
      if (index + 2 >= fields.size()) {
        break;
      }
      item.oldFilePath = QString::fromUtf8(fields.at(++index));
      item.filePath = QString::fromUtf8(fields.at(++index));
    } else {
      if (index + 1 >= fields.size()) {
        break;
      }
      item.filePath = QString::fromUtf8(fields.at(++index));
    }

    if (!item.filePath.isEmpty()) {
      results.append(item);
    }
  }
  return results;
}

QList<GitItem> filterWorkingTreeChanges(const QList<GitItem> &changes, const QString &diffFilter,
                                        const GitSearchQuery &query) {
  if (!query.matchesWorkingTree()) {
    return {};
  }

  const QString filter = diffFilter.trimmed().toUpper();
  QList<GitItem> filtered;
  filtered.reserve(changes.size());
  for (const GitItem &item : changes) {
    if (!filter.isEmpty() && filter != QStringLiteral("ALL") && QString(item.status) != filter) {
      continue;
    }
    if (GitQuery::pathMatchesPattern(item.filePath, query.pathGlob)) {
      filtered.append(item);
    }
  }
  return filtered;
}

/// Runs `git` with `args`, honouring `cancelToken` when the caller has one. The
/// queries below share this so the timeout is passed once, not spelled out in
/// two branches at every call.
CommonUi::ProcessResult runGit(const QStringList &args,
                               const CommonUi::ProcessRunner::CancelToken &cancelToken,
                               int timeoutMs) {
  return cancelToken
             ? CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, cancelToken,
                                                timeoutMs)
             : CommonUi::ProcessRunner::runSync(QStringLiteral("git"), args, timeoutMs);
}

/// The message a failed query reports: git's own wording when it wrote
/// something to stderr, otherwise the exit code naming `subcommand`.
QString gitFailureMessage(const CommonUi::ProcessResult &result,
                          const QString &subcommand) {
  if (!result.standardError.isEmpty()) {
    return result.standardError;
  }
  return QStringLiteral("git %1 failed with code %2")
      .arg(subcommand)
      .arg(result.exitCode);
}

} // namespace

QString GitQuery::findRepositoryRoot(const QString &targetPath) {
  QString dir = targetPath.trimmed();
  if (dir.isEmpty()) {
    dir = QDir::currentPath();
  }

  QFileInfo info(dir);
  if (info.isFile()) {
    dir = info.absolutePath();
  }

  const CommonUi::ProcessResult result = CommonUi::ProcessRunner::runSync(
      QStringLiteral("git"),
      {QStringLiteral("-C"), dir, QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")},
      5000);

  if (result.succeeded()) {
    return QString::fromUtf8(result.standardOutput).trimmed();
  }
  return QString();
}

bool GitQuery::pathMatchesPattern(const QString &path, const QString &pattern) {
  if (path.isEmpty()) {
    return false;
  }
  if (pattern.trimmed().isEmpty()) {
    return true;
  }

  // The same wildcards as the pathspec that searchFiles() hands to git: `*`
  // spans directory separators, `?` is one character that is not `/`, and `**`
  // is a plain `*`. Translating `*` to "one path segment" instead would hide
  // working-tree files whose history the very same pattern matches ("notes"
  // finds a directory's commits but not its uncommitted files).
  const QString pathspec = formatPathspec(pattern);
  QString regex;
  regex.reserve(pathspec.size() + 16);
  for (const QChar character : pathspec) {
    if (character == '*') {
      regex += QStringLiteral(".*");
    } else if (character == '?') {
      regex += QStringLiteral("[^/]");
    } else {
      regex += QRegularExpression::escape(QString(character));
    }
  }

  const QRegularExpression matcher(QStringLiteral("^%1$").arg(regex),
                                   QRegularExpression::CaseInsensitiveOption);
  return matcher.match(path).hasMatch() || matcher.match(QFileInfo(path).fileName()).hasMatch();
}

QString GitQuery::formatPathspec(const QString &pattern) {
  QString trimmed = pattern.trimmed();
  if (trimmed.isEmpty()) {
    return QStringLiteral("*");
  }
  // git's pathspec wildmatch has no globstar either: `**/*` matches nothing at
  // the repository root. A leading `**/` means "at any depth" and `*` already
  // crosses directories in a pathspec, so drop it.
  while (trimmed.startsWith(QStringLiteral("**/"))) {
    trimmed.remove(0, 3);
  }
  if (trimmed.isEmpty()) {
    return QStringLiteral("*");
  }
  if (!trimmed.contains('*') && !trimmed.contains('?') && !trimmed.contains('[')) {
    return QStringLiteral("*%1*").arg(trimmed);
  }
  return trimmed;
}

bool GitSearchQuery::matchesRepository(const QString &repositoryRoot) const {
  const QString root = QDir::cleanPath(repositoryRoot).toCaseFolded();
  const QString name = QFileInfo(repositoryRoot).fileName().toCaseFolded();
  for (const QString &term : repositoryTerms) {
    const QString folded = term.toCaseFolded();
    if (!name.contains(folded) && !root.contains(folded)) {
      return false;
    }
  }
  return true;
}

GitSearchQuery GitQuery::parseSearchQuery(const QString &query, const QString &defaultPathGlob) {
  GitSearchQuery parsed;
  QStringList pathTokens;
  const QStringList tokens =
      query.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
  for (const QString &token : tokens) {
    const QString folded = token.toCaseFolded();
    if (folded.startsWith(QStringLiteral("repo:"))) {
      const QString value = token.mid(5);
      if (!value.isEmpty()) {
        parsed.repositoryTerms.append(value);
      }
      continue;
    }
    if (folded.startsWith(QStringLiteral("message:"))) {
      const QString value = token.mid(8);
      if (!value.isEmpty()) {
        parsed.messageTerms.append(value);
      }
      continue;
    }
    if (folded.startsWith(QStringLiteral("diff:"))) {
      const QString value = token.mid(5);
      if (!value.isEmpty()) {
        parsed.diffTerms.append(value);
      }
      continue;
    }
    pathTokens.append(token);
  }
  parsed.pathGlob = pathTokens.isEmpty() ? defaultPathGlob : pathTokens.join(QLatin1Char(' '));
  return parsed;
}

QStringList GitQuery::pathHighlightTerms(const QString &pathGlob) {
  static const QRegularExpression wildcards(QStringLiteral("\\[[^\\]]*\\]|[*?]"));
  static const QRegularExpression spaces(QStringLiteral("\\s+"));
  QStringList terms;
  for (const QString &word : pathGlob.split(spaces, Qt::SkipEmptyParts)) {
    for (const QString &chunk : word.split(wildcards, Qt::SkipEmptyParts)) {
      QString term = chunk.trimmed();
      while (term.startsWith(QLatin1Char('/'))) {
        term.remove(0, 1);
      }
      while (term.endsWith(QLatin1Char('/'))) {
        term.chop(1);
      }
      if (!term.isEmpty() && !terms.contains(term)) {
        terms.append(term);
      }
    }
  }
  return terms;
}

QList<GitItem> GitQuery::searchFiles(const QString &repoPath, const QString &pattern,
                                     const QString &diffFilter, const QString &since,
                                     const QString &until, int maxCount, QString *errorMessage,
                                     const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  GitSearchQuery query;
  query.pathGlob = pattern;
  return searchFiles(repoPath, query, diffFilter, since, until, maxCount, errorMessage,
                     cancelToken);
}

QList<GitItem> GitQuery::searchFiles(const QString &repoPath, const GitSearchQuery &query,
                                     const QString &diffFilter, const QString &since,
                                     const QString &until, int maxCount, QString *errorMessage,
                                     const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  QList<GitItem> results;
  if (repoPath.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Repository path is empty.");
    }
    return results;
  }

  // -z keeps paths exactly as stored: without it git quotes and octal-escapes
  // every non-ASCII or special character, so `docs/café.md` arrives as
  // `"docs/caf\\303\\251.md"` and no later lookup of that path can succeed.
  // %x1f separates the header fields so a subject with a tab cannot split them.
  QStringList args = {
      QStringLiteral("-C"),
      repoPath,
      QStringLiteral("log"),
      QStringLiteral("--exclude=refs/gitgui-snapshots/*"),
      QStringLiteral("--all"),
      QStringLiteral("--full-history"),
      QStringLiteral("--name-status"),
      QStringLiteral("-z"),
      QStringLiteral("--date=short"),
      QStringLiteral("--pretty=format:COMMIT:%H%x1f%h%x1f%ad%x1f%at%x1f%an%x1f%s"),
  };

  // `message:` and `diff:` are literal, case-insensitive substring searches,
  // matching how the search bar treats the path glob. --fixed-strings covers
  // both --grep and the -G pickaxe, which otherwise interpret their pattern.
  if (!query.messageTerms.isEmpty() || !query.diffTerms.isEmpty()) {
    args << QStringLiteral("--regexp-ignore-case") << QStringLiteral("--fixed-strings");
  }
  if (query.messageTerms.size() > 1) {
    args << QStringLiteral("--all-match");
  }
  for (const QString &term : query.messageTerms) {
    args << QStringLiteral("--grep=%1").arg(term);
  }
  for (const QString &term : query.diffTerms) {
    args << QStringLiteral("-G%1").arg(term);
  }

  const QString filter = diffFilter.trimmed().toUpper();
  if (!filter.isEmpty() && filter != QStringLiteral("ALL")) {
    args << QStringLiteral("--diff-filter=%1").arg(filter);
  }

  if (!since.trimmed().isEmpty()) {
    args << QStringLiteral("--since=%1").arg(since.trimmed());
  }

  if (!until.trimmed().isEmpty()) {
    args << QStringLiteral("--until=%1").arg(until.trimmed());
  }

  if (maxCount > 0) {
    args << QStringLiteral("-n") << QString::number(maxCount);
  }

  args << QStringLiteral("--") << formatPathspec(query.pathGlob);

  const CommonUi::ProcessResult res = runGit(args, cancelToken, 30000);

  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = gitFailureMessage(res, QStringLiteral("log"));
    }
    return results;
  }

  // -z output: a `COMMIT:` header and NUL-separated status/path fields.
  return parseNameStatusOutput(res.standardOutput);
}

GitSearchResult GitQuery::executeSearchRequest(
    const GitSearchRequest &request,
    const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  GitSearchResult result = executeHistorySearchRequest(request, cancelToken);
  if (!request.query.matchesRepository(request.repoPath)) {
    return result;
  }
  if (cancelToken && cancelToken->load()) {
    return result;
  }

  QString workingTreeError;
  const QList<GitItem> changes = workingTreeChanges(request.repoPath, &workingTreeError, cancelToken);
  result.workingTree = filterWorkingTreeChanges(changes, request.diffFilter, request.query);
  result.workingTreeFingerprint = workingTreeFingerprint(result.workingTree, request.repoPath);
  if (result.error.isEmpty()) {
    result.error = workingTreeError;
  }
  return result;
}

GitSearchResult GitQuery::executeHistorySearchRequest(
    const GitSearchRequest &request,
    const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  GitSearchResult result;
  if (!request.query.matchesRepository(request.repoPath) ||
      (cancelToken && cancelToken->load())) {
    return result;
  }
  result.history = searchFiles(request.repoPath, request.query, request.diffFilter, request.since,
                               QString(), request.maxCount, &result.error, cancelToken);
  if (cancelToken && cancelToken->load()) {
    return {};
  }

  result.commitHistory = result.history;
  if (request.coalesceByCommit) {
    QString expansionError;
    result.commitHistory =
        allFilesForCommits(request.repoPath, result.history, &expansionError, cancelToken);
    if (result.error.isEmpty()) {
      result.error = expansionError;
    }
  }
  return result;
}

GitSearchResult GitQuery::executeWorkingTreeRequest(
    const GitSearchRequest &request,
    const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  GitSearchResult result;
  if (!request.query.matchesRepository(request.repoPath)) {
    return result;
  }
  if (cancelToken && cancelToken->load()) {
    return result;
  }
  QString workingTreeError;
  const QList<GitItem> changes =
      workingTreeChanges(request.repoPath, &workingTreeError, cancelToken);
  result.workingTree = filterWorkingTreeChanges(changes, request.diffFilter, request.query);
  result.workingTreeFingerprint = workingTreeFingerprint(result.workingTree, request.repoPath);
  result.error = workingTreeError;
  return result;
}

QList<GitItem> GitQuery::allFilesForCommits(
    const QString &repoPath, const QList<GitItem> &matchingItems, QString *errorMessage,
    const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  if (matchingItems.isEmpty()) {
    return {};
  }

  QStringList commitHashes;
  for (const GitItem &item : matchingItems) {
    if (!item.commitHash.isEmpty() && !commitHashes.contains(item.commitHash)) {
      commitHashes.append(item.commitHash);
    }
  }
  if (commitHashes.isEmpty()) {
    return {};
  }

  QStringList args = {QStringLiteral("-C"), repoPath, QStringLiteral("log"),
                      QStringLiteral("--no-walk"), QStringLiteral("--name-status"),
                      QStringLiteral("-z"), QStringLiteral("--date=short"),
                      QStringLiteral("--pretty=format:COMMIT:%H%x1f%h%x1f%ad%x1f%at%x1f%an%x1f%s")};
  args.append(commitHashes);
  args.append(QStringLiteral("--"));
  const CommonUi::ProcessResult res = runGit(args, cancelToken, 30000);
  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = gitFailureMessage(res, QStringLiteral("log"));
    }
    return matchingItems;
  }

  const QList<GitItem> allFiles = parseNameStatusOutput(res.standardOutput);
  return allFiles.isEmpty() ? matchingItems : allFiles;
}

QList<GitItem> GitQuery::workingTreeChanges(
    const QString &repoPath, QString *errorMessage,
    const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  QList<GitItem> results;
  if (repoPath.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Repository path is empty.");
    }
    return results;
  }

  // -z keeps paths with spaces or quotes intact and puts a rename's original
  // path in its own NUL-terminated field.
  // The watcher only needs a read. Avoid rewriting the index and triggering
  // another filesystem refresh while the results are being displayed.
  const QStringList statusArgs = {QStringLiteral("--no-optional-locks"),
                                  QStringLiteral("-C"),
                                  repoPath,
                                  QStringLiteral("status"),
                                  QStringLiteral("--porcelain=v1"),
                                  QStringLiteral("-z"),
                                  QStringLiteral("--untracked-files=all")};
  const CommonUi::ProcessResult res = runGit(statusArgs, cancelToken, 15000);

  if (!res.succeeded()) {
    if (errorMessage) {
      *errorMessage = gitFailureMessage(res, QStringLiteral("status"));
    }
    return results;
  }

  const QByteArray output = res.standardOutput;
  int offset = 0;
  while (offset < output.size()) {
    const int entryEnd = output.indexOf('\0', offset);
    if (entryEnd < 0) {
      break;
    }
    const QByteArray entry = output.mid(offset, entryEnd - offset);
    offset = entryEnd + 1;
    // "XY <path>": two status columns, one space, then the path.
    if (entry.size() < 4) {
      continue;
    }

    const char indexStatus = entry.at(0);
    const char worktreeStatus = entry.at(1);
    if (indexStatus == '!' && worktreeStatus == '!') {
      continue;
    }

    GitItem item;
    item.workingTree = true;
    item.commitSubject = QStringLiteral("Uncommitted");
    item.filePath = QString::fromUtf8(entry.mid(3));
    item.indexStatus = indexStatus;
    item.worktreeStatus = worktreeStatus;

    if (indexStatus == 'R' || indexStatus == 'C' || worktreeStatus == 'R' || worktreeStatus == 'C') {
      const int originalEnd = output.indexOf('\0', offset);
      if (originalEnd >= 0) {
        item.oldFilePath = QString::fromUtf8(output.mid(offset, originalEnd - offset));
        offset = originalEnd + 1;
      }
    }

    if (indexStatus == '?' && worktreeStatus == '?') {
      item.untracked = true;
      item.status = 'A';
    } else if (indexStatus == 'A' && worktreeStatus == 'D') {
      continue; // added to index, then deleted in worktree: net zero vs HEAD
    } else if (indexStatus == 'D' || worktreeStatus == 'D') {
      item.status = 'D';
    } else if (indexStatus == 'R' || worktreeStatus == 'R') {
      item.status = 'R';
    } else if (indexStatus == 'A' || worktreeStatus == 'A') {
      item.status = 'A';
    } else {
      item.status = 'M';
    }

    if (!item.filePath.isEmpty()) {
      results.append(item);
    }
  }

  return results;
}

QList<GitCommitGroup> GitQuery::groupByCommit(const QList<GitItem> &items) {
  QList<GitCommitGroup> groups;
  QHash<QString, int> groupIndex;
  groups.reserve(items.size());

  for (const GitItem &item : items) {
    if (item.commitHash.isEmpty()) {
      continue;
    }

    const auto found = groupIndex.constFind(item.commitHash);
    int index = 0;
    if (found == groupIndex.constEnd()) {
      GitCommitGroup group;
      group.commitHash = item.commitHash;
      group.commitAbbrev = item.commitAbbrev;
      group.commitDate = item.commitDate;
      group.commitTimestamp = item.commitTimestamp;
      group.author = item.author;
      group.commitSubject = item.commitSubject;
      index = static_cast<int>(groups.size());
      groups.append(group);
      groupIndex.insert(item.commitHash, index);
    } else {
      index = found.value();
    }

    GitCommitGroup &group = groups[index];
    bool alreadyListed = false;
    for (const GitItem &listed : group.files) {
      if (listed.filePath == item.filePath) {
        alreadyListed = true;
        break;
      }
    }
    if (!alreadyListed) {
      group.files.append(item);
    }
  }

  return groups;
}
