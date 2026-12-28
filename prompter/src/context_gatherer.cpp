#include "context_gatherer.h"
#include <common-qt/prelude.h>



namespace Prompter {
namespace {

constexpr int kDefaultRequestChars = 25000;
constexpr int kMaxRequestChars = 80000;
constexpr int kMaxReadLines = 500;
constexpr int kMaxRgPerFile = 100;
constexpr int kMaxContextRequests = 20;
constexpr int kMaxTreeDepth = 10;
constexpr int kMaxTreeEntries = 2000;
constexpr int kCommandTimeoutMs = 45000;

const QStringList kSensitiveDirs{QStringLiteral(".git"), QStringLiteral(".ssh"),
                                 QStringLiteral(".aws"), QStringLiteral(".gnupg")};
const QStringList kSensitiveSuffixes{QStringLiteral(".pem"), QStringLiteral(".p12"),
                                     QStringLiteral(".pfx"), QStringLiteral(".key")};
const QStringList kDefaultIgnores{
    QStringLiteral(".git"),       QStringLiteral("node_modules"),
    QStringLiteral("__pycache__"), QStringLiteral("dist"),
    QStringLiteral("build"),      QStringLiteral(".venv"),
    QStringLiteral("venv"),       QStringLiteral(".mypy_cache"),
    QStringLiteral(".pytest_cache"), QStringLiteral(".ruff_cache"),
    QStringLiteral(".tox"),       QStringLiteral(".idea"),
    QStringLiteral(".vscode"),    QStringLiteral(".next"),
    QStringLiteral(".turbo"),     QStringLiteral("coverage"),
    QStringLiteral("target"),     QStringLiteral("vendor"),
    QStringLiteral("*.pyc"),      QStringLiteral("*.pyo"),
    QStringLiteral("*.pem"),      QStringLiteral("*.p12"),
    QStringLiteral("*.pfx"),      QStringLiteral("*.key"),
    QStringLiteral(".env*"),      QStringLiteral("id_rsa*"),
    QStringLiteral("id_ed25519*"), QStringLiteral("credentials.json"),
    QStringLiteral("secrets.json")};

int boundedInt(const QJsonValue &value, const QString &name, int fallback,
               int minimum, int maximum) {
  if (value.isUndefined() || value.isNull()) {
    return fallback;
  }
  if (!value.isDouble()) {
    throw RequestError(QStringLiteral("'%1' must be an integer.").arg(name));
  }
  const int number = value.toInt();
  if (number < minimum || number > maximum) {
    throw RequestError(QStringLiteral("'%1' must be between %2 and %3.")
                           .arg(name)
                           .arg(minimum)
                           .arg(maximum));
  }
  return number;
}

bool boolOption(const QJsonObject &request, const QString &name, bool fallback) {
  const QJsonValue value = request.value(name);
  if (value.isUndefined()) {
    return fallback;
  }
  if (!value.isBool()) {
    throw RequestError(QStringLiteral("'%1' must be a boolean.").arg(name));
  }
  return value.toBool();
}

QStringList validateGlobs(const QJsonValue &value) {
  if (value.isUndefined() || value.isNull()) {
    return {};
  }
  if (!value.isArray()) {
    throw RequestError(QStringLiteral("'globs' must be an array of at most 20 strings."));
  }
  const QJsonArray array = value.toArray();
  if (array.size() > 20) {
    throw RequestError(QStringLiteral("'globs' must be an array of at most 20 strings."));
  }
  QStringList globs;
  for (const QJsonValue &item : array) {
    if (!item.isString() || item.toString().isEmpty() ||
        item.toString().size() > 200) {
      throw RequestError(
          QStringLiteral("Each glob must be a non-empty string of at most 200 characters."));
    }
    globs.append(item.toString());
  }
  return globs;
}

bool isSensitivePath(const QString &relativePath) {
  const QStringList parts = QDir::fromNativeSeparators(relativePath).split(QLatin1Char('/'));
  for (const QString &part : parts) {
    if (kSensitiveDirs.contains(part)) {
      return true;
    }
  }
  const QString name = QFileInfo(relativePath).fileName().toLower();
  if (name.startsWith(QStringLiteral(".env"))) {
    return true;
  }
  for (const QString &suffix : kSensitiveSuffixes) {
    if (name.endsWith(suffix)) {
      return true;
    }
  }
  if (name.startsWith(QStringLiteral("id_rsa")) ||
      name.startsWith(QStringLiteral("id_ed25519"))) {
    return true;
  }
  return name == QStringLiteral("credentials.json") ||
         name == QStringLiteral("secrets.json");
}

struct SafePath {
  QString absolute;
  QString relative;
};

SafePath safeRepoPath(const QString &root, const QJsonValue &rawValue,
                      bool mustExist = true) {
  QString raw = rawValue.isUndefined() || rawValue.isNull() ? QStringLiteral(".")
                                                             : rawValue.toString();
  if (rawValue.type() != QJsonValue::Undefined && !rawValue.isNull() &&
      !rawValue.isString()) {
    throw RequestError(QStringLiteral("'path' must be a repository-relative string."));
  }
  if (raw.isEmpty()) {
    raw = QStringLiteral(".");
  }
  if (QDir::isAbsolutePath(raw)) {
    throw RequestError(QStringLiteral("Absolute paths are not allowed: %1").arg(raw));
  }

  const QString rootCanonical = QFileInfo(root).canonicalFilePath();
  const QString rootPath = rootCanonical.isEmpty() ? QDir::cleanPath(root) : rootCanonical;
  const QString cleaned = QDir::cleanPath(QDir(root).absoluteFilePath(raw));
  QString resolved = QFileInfo(cleaned).canonicalFilePath();
  if (resolved.isEmpty()) {
    const QString parent = QFileInfo(QFileInfo(cleaned).absolutePath()).canonicalFilePath();
    resolved = parent.isEmpty()
                   ? cleaned
                   : QDir(parent).absoluteFilePath(QFileInfo(cleaned).fileName());
  }
  const QString relative = QDir(rootPath).relativeFilePath(resolved);
  if (relative == QStringLiteral("..") || relative.startsWith(QStringLiteral("../"))) {
    throw RequestError(QStringLiteral("Path escapes the repository: %1").arg(raw));
  }
  if (mustExist && !QFileInfo::exists(cleaned)) {
    throw RequestError(QStringLiteral("Path does not exist: %1").arg(raw));
  }
  return {resolved, QDir::fromNativeSeparators(relative)};
}

bool pathIsSensitive(const QJsonValue &rawPath, const QString &resolvedRelative) {
  return isSensitivePath(rawPath.isString() ? rawPath.toString() : QString()) ||
         isSensitivePath(resolvedRelative);
}

int requestMaxChars(const QJsonObject &request) {
  return boundedInt(request.value(QStringLiteral("max_chars")),
                    QStringLiteral("max_chars"), kDefaultRequestChars, 200,
                    kMaxRequestChars);
}

struct CommandOutput {
  QString text;
  int exitCode = 0;
  bool truncated = false;
};

CommandOutput runCaptured(const QStringList &arguments, const QString &cwd,
                          int maxChars, int timeoutMs = kCommandTimeoutMs) {
  if (arguments.isEmpty()) {
    throw RequestError(QStringLiteral("Empty command."));
  }
  const QString program = QStandardPaths::findExecutable(arguments.first());
  if (program.isEmpty()) {
    throw RequestError(
        QStringLiteral("Required executable not found: %1").arg(arguments.first()));
  }

  QProcess process;
  process.setWorkingDirectory(cwd);
  process.setProcessChannelMode(QProcess::MergedChannels);
  process.start(program, arguments.mid(1));
  if (!process.waitForStarted(5000)) {
    throw RequestError(
        QStringLiteral("Could not start %1: %2").arg(arguments.first(), process.errorString()));
  }

  const qint64 capBytes = static_cast<qint64>(maxChars) * 4;
  QByteArray output;
  QElapsedTimer timer;
  timer.start();
  bool truncated = false;

  while (process.state() != QProcess::NotRunning) {
    process.waitForReadyRead(50);
    output += process.readAll();
    if (output.size() >= capBytes) {
      truncated = true;
      process.kill();
      process.waitForFinished(500);
      break;
    }
    if (timer.elapsed() > timeoutMs) {
      process.kill();
      process.waitForFinished(500);
      throw RequestError(
          QStringLiteral("Command timed out after %1 seconds.").arg(timeoutMs / 1000));
    }
  }
  output += process.readAll();

  QString text = QString::fromUtf8(output);
  if (text.size() > maxChars) {
    text.truncate(maxChars);
    truncated = true;
  }
  return {text, process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1,
          truncated};
}

QStringList rgCommonArgs(const QJsonObject &request) {
  if (QStandardPaths::findExecutable(QStringLiteral("rg")).isEmpty()) {
    throw RequestError(QStringLiteral("'rg' (ripgrep) was not found in PATH."));
  }
  QStringList arguments = {QStringLiteral("rg"), QStringLiteral("--color"),
                           QStringLiteral("never"), QStringLiteral("--no-heading"),
                           QStringLiteral("--line-number")};
  if (boolOption(request, QStringLiteral("include_hidden"), false)) {
    arguments.append(QStringLiteral("--hidden"));
  }
  for (const QString &glob : validateGlobs(request.value(QStringLiteral("globs")))) {
    arguments.append(QStringLiteral("--glob"));
    arguments.append(glob);
  }
  for (const QString &glob :
       {QStringLiteral("!**/.git/**"), QStringLiteral("!**/.ssh/**"),
        QStringLiteral("!**/.aws/**"), QStringLiteral("!**/.gnupg/**"),
        QStringLiteral("!**/.env*"), QStringLiteral("!**/*.pem"),
        QStringLiteral("!**/*.p12"), QStringLiteral("!**/*.pfx"),
        QStringLiteral("!**/*.key"), QStringLiteral("!**/id_rsa*"),
        QStringLiteral("!**/id_ed25519*"), QStringLiteral("!**/credentials.json"),
        QStringLiteral("!**/secrets.json")}) {
    arguments.append(QStringLiteral("--glob"));
    arguments.append(glob);
  }
  return arguments;
}

QString formatReadFile(const QString &root, const QJsonObject &request) {
  const SafePath path = safeRepoPath(root, request.value(QStringLiteral("path")));
  if (!QFileInfo(path.absolute).isFile()) {
    throw RequestError(QStringLiteral("Not a regular file: %1").arg(path.relative));
  }
  if (pathIsSensitive(request.value(QStringLiteral("path")), path.relative)) {
    throw RequestError(QStringLiteral("Refusing to read a likely secret/credential file: %1")
                           .arg(path.relative));
  }

  const int startLine =
      boundedInt(request.value(QStringLiteral("start_line")), QStringLiteral("start_line"),
                 1, 1, 10000000);
  int endLine = request.value(QStringLiteral("end_line")).isUndefined()
                    ? startLine + kMaxReadLines - 1
                    : boundedInt(request.value(QStringLiteral("end_line")),
                                 QStringLiteral("end_line"), startLine, startLine,
                                 10000000);
  if (endLine - startLine + 1 > kMaxReadLines) {
    throw RequestError(QStringLiteral("Requested %1 lines; maximum is %2. Request a "
                                      "narrower range.")
                           .arg(endLine - startLine + 1)
                           .arg(kMaxReadLines));
  }

  const int maxChars = requestMaxChars(request);
  QFile file(path.absolute);
  if (!file.open(QIODevice::ReadOnly)) {
    throw RequestError(
        QStringLiteral("Could not read %1: %2").arg(path.relative, file.errorString()));
  }

  QString body;
  int currentLine = 0;
  int used = 0;
  bool truncated = false;
  while (!file.atEnd()) {
    QString line = QString::fromUtf8(file.readLine());
    ++currentLine;
    if (currentLine < startLine) {
      continue;
    }
    if (currentLine > endLine) {
      break;
    }
    while (line.endsWith(QLatin1Char('\n')) || line.endsWith(QLatin1Char('\r'))) {
      line.chop(1);
    }
    const QString rendered = QStringLiteral("%1|%2\n").arg(currentLine).arg(line);
    if (used + rendered.size() > maxChars) {
      truncated = true;
      break;
    }
    body += rendered;
    used += rendered.size();
  }

  if (body.isEmpty()) {
    body = QStringLiteral("(no lines)\n");
  } else if (truncated) {
    body += QStringLiteral("[truncated]\n");
  }
  return QStringLiteral("%1:%2-%3\n%4")
      .arg(path.relative)
      .arg(startLine)
      .arg(endLine)
      .arg(body);
}

QString formatSearch(const QString &root, const QJsonObject &request) {
  const QJsonValue patternValue = request.value(QStringLiteral("pattern"));
  if (!patternValue.isString() || patternValue.toString().isEmpty() ||
      patternValue.toString().size() > 2000) {
    throw RequestError(
        QStringLiteral("'search' requires a non-empty pattern of at most 2,000 characters."));
  }
  const QString pattern = patternValue.toString();
  const SafePath target = safeRepoPath(
      root, request.contains(QStringLiteral("path")) ? request.value(QStringLiteral("path"))
                                                     : QJsonValue(QStringLiteral(".")));
  if (QFileInfo(target.absolute).isFile() &&
      pathIsSensitive(request.value(QStringLiteral("path")), target.relative)) {
    throw RequestError(
        QStringLiteral("Refusing to search a likely secret/credential file: %1")
            .arg(target.relative));
  }

  const int contextLines =
      boundedInt(request.value(QStringLiteral("context_lines")),
                 QStringLiteral("context_lines"), 2, 0, 20);
  const int maxPerFile =
      boundedInt(request.value(QStringLiteral("max_per_file")),
                 QStringLiteral("max_per_file"), 10, 1, kMaxRgPerFile);
  const int maxChars = requestMaxChars(request);

  QStringList arguments = rgCommonArgs(request);
  if (boolOption(request, QStringLiteral("fixed_string"), false)) {
    arguments.append(QStringLiteral("--fixed-strings"));
  }
  if (!boolOption(request, QStringLiteral("case_sensitive"), true)) {
    arguments.append(QStringLiteral("--ignore-case"));
  }
  arguments << QStringLiteral("--max-count") << QString::number(maxPerFile)
            << QStringLiteral("--max-columns") << QStringLiteral("400")
            << QStringLiteral("--max-columns-preview");
  if (contextLines > 0) {
    arguments << QStringLiteral("--context") << QString::number(contextLines);
  }
  arguments << QStringLiteral("--") << pattern << target.relative;

  const CommandOutput command = runCaptured(arguments, root, maxChars);
  QString output = command.text;
  if (command.exitCode == 1 && output.trimmed().isEmpty()) {
    output = QStringLiteral("(no matches)\n");
  } else if (command.exitCode != 0 && command.exitCode != 1 && !command.truncated) {
    throw RequestError(QStringLiteral("ripgrep exited with status %1: %2")
                           .arg(command.exitCode)
                           .arg(output.trimmed()));
  }
  if (command.truncated) {
    output += QStringLiteral("[truncated]\n");
  }
  return QStringLiteral("%1\n%2").arg(target.relative, output);
}

QString formatListFiles(const QString &root, const QJsonObject &request) {
  const SafePath target = safeRepoPath(
      root, request.contains(QStringLiteral("path")) ? request.value(QStringLiteral("path"))
                                                     : QJsonValue(QStringLiteral(".")));
  if (!QFileInfo(target.absolute).isDir()) {
    throw RequestError(
        QStringLiteral("'list_files' path is not a directory: %1").arg(target.relative));
  }
  QStringList arguments = rgCommonArgs(request);
  arguments << QStringLiteral("--files") << QStringLiteral("--") << target.relative;
  const CommandOutput command = runCaptured(arguments, root, requestMaxChars(request));
  if (command.exitCode != 0 && command.exitCode != 1 && !command.truncated) {
    throw RequestError(QStringLiteral("ripgrep exited with status %1: %2")
                           .arg(command.exitCode)
                           .arg(command.text.trimmed()));
  }
  QString output = command.text;
  if (output.trimmed().isEmpty()) {
    output = QStringLiteral("(no files)\n");
  } else if (command.truncated) {
    output += QStringLiteral("[truncated]\n");
  }
  return QStringLiteral("%1\n%2").arg(target.relative, output);
}

bool treeIgnored(const QString &name, const QString &relativePath,
                 const QStringList &extraIgnores) {
  if (kDefaultIgnores.contains(name) || isSensitivePath(relativePath)) {
    return true;
  }
  for (const QString &pattern : extraIgnores) {
    const QRegularExpression expression(
        QRegularExpression::wildcardToRegularExpression(pattern));
    if (expression.match(name).hasMatch() || expression.match(relativePath).hasMatch()) {
      return true;
    }
  }
  return false;
}

QString formatTree(const QString &root, const QJsonObject &request) {
  const SafePath target = safeRepoPath(
      root, request.contains(QStringLiteral("path")) ? request.value(QStringLiteral("path"))
                                                     : QJsonValue(QStringLiteral(".")));
  if (!QFileInfo(target.absolute).isDir()) {
    throw RequestError(
        QStringLiteral("'tree' path is not a directory: %1").arg(target.relative));
  }
  if (pathIsSensitive(request.value(QStringLiteral("path")), target.relative)) {
    throw RequestError(
        QStringLiteral("Refusing to enumerate a likely secret/credential directory: %1")
            .arg(target.relative));
  }

  const int depth = boundedInt(request.value(QStringLiteral("depth")),
                               QStringLiteral("depth"), 3, 0, kMaxTreeDepth);
  const int maxEntries =
      boundedInt(request.value(QStringLiteral("max_entries")),
                 QStringLiteral("max_entries"), 500, 1, kMaxTreeEntries);
  const int maxChars = requestMaxChars(request);
  const QStringList extraIgnores =
      validateGlobs(request.value(QStringLiteral("ignore")));

  QStringList lines{target.relative};
  int entryCount = 0;
  bool truncated = false;
  int used = target.relative.size() + 1;

  std::function<void(const QString &, const QString &, const QString &, int)> walk;
  walk = [&](const QString &directory, const QString &relativeDir,
             const QString &prefix, int level) {
    if (level >= depth || truncated) {
      return;
    }
    QDir dir(directory);
    QFileInfoList entries =
        dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                          QDir::NoSort);
    std::sort(entries.begin(), entries.end(), [](const QFileInfo &left, const QFileInfo &right) {
      return QString::compare(left.fileName(), right.fileName(), Qt::CaseInsensitive) < 0;
    });

    QFileInfoList visible;
    QStringList visibleRelative;
    for (const QFileInfo &entry : entries) {
      const QString childRelative =
          relativeDir == QStringLiteral(".")
              ? entry.fileName()
              : relativeDir + QLatin1Char('/') + entry.fileName();
      if (treeIgnored(entry.fileName(), childRelative, extraIgnores)) {
        continue;
      }
      visible.append(entry);
      visibleRelative.append(childRelative);
    }

    for (qsizetype index = 0; index < visible.size(); ++index) {
      if (entryCount >= maxEntries) {
        truncated = true;
        return;
      }
      const QFileInfo &entry = visible.at(index);
      QString suffix;
      if (entry.isSymLink()) {
        suffix = QStringLiteral(" [symlink]");
      } else if (entry.isDir()) {
        suffix = QStringLiteral("/");
      }
      const QString line = QStringLiteral("%1%2%3%4")
                               .arg(prefix,
                                    index == visible.size() - 1 ? QStringLiteral("`-- ")
                                                               : QStringLiteral("|-- "),
                                    entry.fileName(), suffix);
      if (used + line.size() + 1 > maxChars) {
        truncated = true;
        return;
      }
      lines.append(line);
      used += line.size() + 1;
      ++entryCount;
      if (entry.isDir() && !entry.isSymLink()) {
        walk(entry.filePath(), visibleRelative.at(index),
             prefix + (index == visible.size() - 1 ? QStringLiteral("    ")
                                                   : QStringLiteral("|   ")),
             level + 1);
        if (truncated) {
          return;
        }
      }
    }
  };

  walk(target.absolute, target.relative, QString(), 0);
  if (truncated) {
    lines.append(QStringLiteral("[truncated]"));
  }
  return QStringLiteral("%1\n%2").arg(target.relative, lines.mid(1).join(QLatin1Char('\n')));
}

QString gitExecutable() {
  const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
  if (git.isEmpty()) {
    throw RequestError(QStringLiteral("'git' was not found in PATH."));
  }
  return git;
}

QString gitOutput(const QStringList &arguments, const QString &root, int maxChars) {
  const CommandOutput output = runCaptured(arguments, root, maxChars);
  if (output.exitCode != 0 && !output.truncated) {
    throw RequestError(QStringLiteral("Git exited with status %1: %2")
                           .arg(output.exitCode)
                           .arg(output.text.trimmed()));
  }
  QString text = output.text;
  if (text.trimmed().isEmpty()) {
    text = QStringLiteral("(no output)\n");
  } else if (output.truncated) {
    text += QStringLiteral("[truncated]\n");
  }
  return text;
}

QString formatGitStatus(const QString &root, const QJsonObject &request) {
  return gitOutput({gitExecutable(), QStringLiteral("status"), QStringLiteral("--short"),
                    QStringLiteral("--branch"), QStringLiteral("--untracked-files=normal")},
                   root, requestMaxChars(request));
}

QString formatGitDiff(const QString &root, const QJsonObject &request) {
  QStringList arguments{gitExecutable(), QStringLiteral("diff"),
                        QStringLiteral("--no-ext-diff"), QStringLiteral("--no-textconv"),
                        QStringLiteral("--unified=3"), QStringLiteral("HEAD"),
                        QStringLiteral("--")};
  if (request.value(QStringLiteral("path")).isString() &&
      !request.value(QStringLiteral("path")).toString().isEmpty()) {
    const SafePath target =
        safeRepoPath(root, request.value(QStringLiteral("path")), false);
    if (pathIsSensitive(request.value(QStringLiteral("path")), target.relative)) {
      throw RequestError(
          QStringLiteral("Refusing to inspect a likely secret/credential path: %1")
              .arg(target.relative));
    }
    arguments.append(target.relative);
  } else {
    arguments.append(QStringLiteral("."));
  }
  for (const QString &glob :
       {QStringLiteral(":(exclude,glob)**/.env*"),
        QStringLiteral(":(exclude,glob)**/.ssh/**"),
        QStringLiteral(":(exclude,glob)**/.aws/**"),
        QStringLiteral(":(exclude,glob)**/.gnupg/**"),
        QStringLiteral(":(exclude,glob)**/*.pem"),
        QStringLiteral(":(exclude,glob)**/*.p12"),
        QStringLiteral(":(exclude,glob)**/*.pfx"),
        QStringLiteral(":(exclude,glob)**/*.key"),
        QStringLiteral(":(exclude,glob)**/id_rsa*"),
        QStringLiteral(":(exclude,glob)**/id_ed25519*"),
        QStringLiteral(":(exclude,glob)**/credentials.json"),
        QStringLiteral(":(exclude,glob)**/secrets.json")}) {
    arguments.append(glob);
  }
  return gitOutput(arguments, root, requestMaxChars(request));
}

QString formatGitLog(const QString &root, const QJsonObject &request) {
  const int limit =
      boundedInt(request.value(QStringLiteral("limit")), QStringLiteral("limit"), 15, 1, 50);
  QStringList arguments{gitExecutable(), QStringLiteral("log"), QStringLiteral("--oneline"),
                        QStringLiteral("--decorate"), QStringLiteral("-n"),
                        QString::number(limit), QStringLiteral("--")};
  if (request.value(QStringLiteral("path")).isString() &&
      !request.value(QStringLiteral("path")).toString().isEmpty()) {
    const SafePath target =
        safeRepoPath(root, request.value(QStringLiteral("path")), false);
    arguments.append(target.relative);
  }
  return gitOutput(arguments, root, requestMaxChars(request));
}

QString formatGitBlame(const QString &root, const QJsonObject &request) {
  const SafePath target = safeRepoPath(root, request.value(QStringLiteral("path")));
  if (!QFileInfo(target.absolute).isFile()) {
    throw RequestError(
        QStringLiteral("'git_blame' path is not a file: %1").arg(target.relative));
  }
  if (pathIsSensitive(request.value(QStringLiteral("path")), target.relative)) {
    throw RequestError(
        QStringLiteral("Refusing to inspect history for a likely secret/credential file: %1")
            .arg(target.relative));
  }
  const int start = boundedInt(request.value(QStringLiteral("start_line")),
                               QStringLiteral("start_line"), 1, 1, 10000000);
  const int end = boundedInt(request.value(QStringLiteral("end_line")),
                             QStringLiteral("end_line"), start + 99, start, 10000000);
  if (end - start + 1 > 200) {
    throw RequestError(
        QStringLiteral("'git_blame' can request at most 200 lines at a time."));
  }
  const QStringList arguments{gitExecutable(), QStringLiteral("blame"),
                              QStringLiteral("--no-ext-diff"), QStringLiteral("-L"),
                              QStringLiteral("%1,%2").arg(start).arg(end),
                              QStringLiteral("--"), target.relative};
  return gitOutput(arguments, root, requestMaxChars(request));
}

QJsonObject gitRequestFromArgs(const QJsonValue &argsValue, const QJsonValue &maxChars) {
  if (!argsValue.isArray() || argsValue.toArray().isEmpty() ||
      argsValue.toArray().size() > 12) {
    throw RequestError(
        QStringLiteral("git 'args' must be a non-empty array of at most 12 strings."));
  }
  QStringList args;
  for (const QJsonValue &item : argsValue.toArray()) {
    if (!item.isString() || item.toString().isEmpty() ||
        item.toString().contains(QLatin1Char('\0'))) {
      throw RequestError(
          QStringLiteral("git 'args' must contain non-empty strings without NUL bytes."));
    }
    args.append(item.toString());
  }

  const QString command = args.takeFirst();
  QJsonObject request;
  if (!maxChars.isUndefined()) {
    request.insert(QStringLiteral("max_chars"), maxChars);
  }

  if (command == QStringLiteral("status")) {
    if (!args.isEmpty()) {
      throw RequestError(QStringLiteral("git status accepts no extra arguments."));
    }
    request.insert(QStringLiteral("action"), QStringLiteral("git_status"));
    return request;
  }
  if (command == QStringLiteral("diff")) {
    QString path;
    if (!args.isEmpty()) {
      if (args.size() == 2 && args.at(0) == QStringLiteral("--")) {
        path = args.at(1);
      } else if (args.size() == 1 && !args.at(0).startsWith(QLatin1Char('-'))) {
        path = args.at(0);
      } else {
        throw RequestError(
            QStringLiteral("Use git args ['diff'] or ['diff', '--', 'path']."));
      }
    }
    request.insert(QStringLiteral("action"), QStringLiteral("git_diff"));
    if (!path.isEmpty()) {
      request.insert(QStringLiteral("path"), path);
    }
    return request;
  }
  if (command == QStringLiteral("log")) {
    int limit = 15;
    QString path;
    for (qsizetype index = 0; index < args.size();) {
      const QString item = args.at(index);
      if (item == QStringLiteral("--oneline")) {
        ++index;
      } else if (item == QStringLiteral("-n") && index + 1 < args.size()) {
        bool ok = false;
        limit = args.at(index + 1).toInt(&ok);
        if (!ok) {
          throw RequestError(QStringLiteral("git log -n requires an integer."));
        }
        if (limit < 1 || limit > 50) {
          throw RequestError(QStringLiteral("git log limit must be between 1 and 50."));
        }
        index += 2;
      } else if (item == QStringLiteral("--") && index + 2 == args.size()) {
        path = args.at(index + 1);
        index += 2;
      } else if (!item.startsWith(QLatin1Char('-')) && path.isEmpty() &&
                 index + 1 == args.size()) {
        path = item;
        ++index;
      } else {
        throw RequestError(QStringLiteral(
            "Use git args ['log', '--oneline', '-n', '15', '--', 'optional/path']."));
      }
    }
    request.insert(QStringLiteral("action"), QStringLiteral("git_log"));
    request.insert(QStringLiteral("limit"), limit);
    if (!path.isEmpty()) {
      request.insert(QStringLiteral("path"), path);
    }
    return request;
  }
  if (command == QStringLiteral("blame")) {
    QString path;
    int startLine = 1;
    int endLine = 100;
    for (qsizetype index = 0; index < args.size();) {
      const QString item = args.at(index);
      if (item == QStringLiteral("-L") && index + 1 < args.size()) {
        const QStringList range = args.at(index + 1).split(QLatin1Char(','));
        bool ok = range.size() == 2;
        if (ok) {
          startLine = range.at(0).toInt(&ok);
          endLine = ok ? range.at(1).toInt(&ok) : 0;
        }
        if (!ok) {
          throw RequestError(QStringLiteral("git blame -L must be followed by 'start,end'."));
        }
        index += 2;
      } else if (item == QStringLiteral("--") && index + 2 == args.size()) {
        path = args.at(index + 1);
        index += 2;
      } else if (!item.startsWith(QLatin1Char('-')) && path.isEmpty() &&
                 index + 1 == args.size()) {
        path = item;
        ++index;
      } else {
        throw RequestError(
            QStringLiteral("Use git args ['blame', '-L', '10,40', '--', 'path']."));
      }
    }
    if (path.isEmpty()) {
      throw RequestError(
          QStringLiteral("git blame requires a repository-relative file path."));
    }
    request.insert(QStringLiteral("action"), QStringLiteral("git_blame"));
    request.insert(QStringLiteral("path"), path);
    request.insert(QStringLiteral("start_line"), startLine);
    request.insert(QStringLiteral("end_line"), endLine);
    return request;
  }
  throw RequestError(
      QStringLiteral("Allowed git subcommands are status, diff, log, and blame."));
}

QString executeRequest(const QString &root, const QJsonObject &request) {
  const QJsonObject normalized = normalizeContextRequest(request);
  const QString action = normalized.value(QStringLiteral("action")).toString();
  if (action == QStringLiteral("read_file")) {
    return formatReadFile(root, normalized);
  }
  if (action == QStringLiteral("search")) {
    return formatSearch(root, normalized);
  }
  if (action == QStringLiteral("list_files")) {
    return formatListFiles(root, normalized);
  }
  if (action == QStringLiteral("tree")) {
    return formatTree(root, normalized);
  }
  if (action == QStringLiteral("git_status")) {
    return formatGitStatus(root, normalized);
  }
  if (action == QStringLiteral("git_diff")) {
    return formatGitDiff(root, normalized);
  }
  if (action == QStringLiteral("git_log")) {
    return formatGitLog(root, normalized);
  }
  if (action == QStringLiteral("git_blame")) {
    return formatGitBlame(root, normalized);
  }
  throw RequestError(QStringLiteral("Unsupported normalized context action."));
}

} // namespace

QJsonObject normalizeContextRequest(const QJsonObject &request) {
  if (request.contains(QStringLiteral("action"))) {
    return request;
  }

  const QString op = request.value(QStringLiteral("op")).toString();
  const QJsonValue maxChars = request.value(QStringLiteral("max_chars"));

  if (op == QStringLiteral("read")) {
    QJsonObject normalized{
        {QStringLiteral("action"), QStringLiteral("read_file")},
        {QStringLiteral("path"), request.value(QStringLiteral("path"))},
        {QStringLiteral("start_line"),
         request.contains(QStringLiteral("start")) ? request.value(QStringLiteral("start"))
                                                  : QJsonValue(1)},
        {QStringLiteral("max_chars"), maxChars},
    };
    if (request.contains(QStringLiteral("end"))) {
      normalized.insert(QStringLiteral("end_line"), request.value(QStringLiteral("end")));
    }
    return normalized;
  }

  if (op == QStringLiteral("rg")) {
    QStringList globs;
    if (request.contains(QStringLiteral("glob")) &&
        request.value(QStringLiteral("glob")).isString()) {
      globs.append(request.value(QStringLiteral("glob")).toString());
    }
    for (const QString &glob : validateGlobs(request.value(QStringLiteral("globs")))) {
      globs.append(glob);
    }
    QJsonArray globArray;
    for (const QString &glob : globs) {
      globArray.append(glob);
    }
    return {
        {QStringLiteral("action"), QStringLiteral("search")},
        {QStringLiteral("pattern"), request.value(QStringLiteral("pattern"))},
        {QStringLiteral("path"), request.contains(QStringLiteral("path"))
                                     ? request.value(QStringLiteral("path"))
                                     : QJsonValue(QStringLiteral("."))},
        {QStringLiteral("globs"), globArray},
        {QStringLiteral("fixed_string"),
         request.value(QStringLiteral("fixed_string")).toBool(false)},
        {QStringLiteral("case_sensitive"),
         request.contains(QStringLiteral("case_sensitive"))
             ? request.value(QStringLiteral("case_sensitive"))
             : QJsonValue(true)},
        {QStringLiteral("include_hidden"),
         request.value(QStringLiteral("include_hidden")).toBool(false)},
        {QStringLiteral("context_lines"),
         request.contains(QStringLiteral("context")) ? request.value(QStringLiteral("context"))
                                                     : QJsonValue(2)},
        {QStringLiteral("max_per_file"),
         request.contains(QStringLiteral("max_count"))
             ? request.value(QStringLiteral("max_count"))
             : QJsonValue(10)},
        {QStringLiteral("max_chars"), maxChars},
    };
  }

  if (op == QStringLiteral("tree")) {
    return {
        {QStringLiteral("action"), QStringLiteral("tree")},
        {QStringLiteral("path"), request.contains(QStringLiteral("path"))
                                     ? request.value(QStringLiteral("path"))
                                     : QJsonValue(QStringLiteral("."))},
        {QStringLiteral("depth"),
         request.contains(QStringLiteral("depth")) ? request.value(QStringLiteral("depth"))
                                                   : QJsonValue(3)},
        {QStringLiteral("ignore"),
         request.contains(QStringLiteral("ignore")) ? request.value(QStringLiteral("ignore"))
                                                    : QJsonValue(QJsonArray())},
        {QStringLiteral("max_entries"),
         request.contains(QStringLiteral("max_entries"))
             ? request.value(QStringLiteral("max_entries"))
             : QJsonValue(500)},
        {QStringLiteral("max_chars"), maxChars},
    };
  }

  if (op == QStringLiteral("ls")) {
    QStringList globs;
    if (request.contains(QStringLiteral("glob")) &&
        request.value(QStringLiteral("glob")).isString()) {
      globs.append(request.value(QStringLiteral("glob")).toString());
    }
    for (const QString &glob : validateGlobs(request.value(QStringLiteral("globs")))) {
      globs.append(glob);
    }
    QJsonArray globArray;
    for (const QString &glob : globs) {
      globArray.append(glob);
    }
    return {
        {QStringLiteral("action"), QStringLiteral("list_files")},
        {QStringLiteral("path"), request.contains(QStringLiteral("path"))
                                     ? request.value(QStringLiteral("path"))
                                     : QJsonValue(QStringLiteral("."))},
        {QStringLiteral("globs"), globArray},
        {QStringLiteral("include_hidden"),
         request.value(QStringLiteral("include_hidden")).toBool(false)},
        {QStringLiteral("max_chars"), maxChars},
    };
  }

  if (op == QStringLiteral("git")) {
    return gitRequestFromArgs(request.value(QStringLiteral("args")), maxChars);
  }

  throw RequestError(QStringLiteral("Unsupported op. Use read, rg, tree, ls, or git."));
}

ContextResult gatherContext(const QString &root, const QJsonArray &requests,
                            int maxOutputChars) {
  const QFileInfo rootInfo(root);
  if (!rootInfo.isDir()) {
    throw RequestError(QStringLiteral("Repository root is not a directory: %1").arg(root));
  }
  if (requests.isEmpty()) {
    throw RequestError(QStringLiteral("'context_requests' must be a non-empty array."));
  }
  if (requests.size() > kMaxContextRequests) {
    throw RequestError(QStringLiteral("Received %1 context requests; maximum is %2.")
                           .arg(requests.size())
                           .arg(kMaxContextRequests));
  }
  if (maxOutputChars < 1000 || maxOutputChars > 1000000) {
    throw RequestError(QStringLiteral(
        "Maximum context output must be between 1,000 and 1,000,000 characters."));
  }

  ContextResult result;
  QStringList pieces;
  int used = 0;

  for (qsizetype index = 0; index < requests.size(); ++index) {
    const int remaining = maxOutputChars - used;
    if (remaining <= 300) {
      pieces.append(QStringLiteral("[stopped: output limit]\n"));
      break;
    }

    QString piece;
    const QJsonValue requestValue = requests.at(index);
    if (!requestValue.isObject()) {
      piece = QStringLiteral("#%1 ERROR: request must be a JSON object.\n").arg(index + 1);
      result.errors.append(piece.trimmed());
      result.entries.append(QStringLiteral("ERROR: request must be a JSON object."));
    } else {
      try {
        const QString gathered = executeRequest(root, requestValue.toObject());
        piece = QStringLiteral("#%1\n%2\n").arg(index + 1).arg(gathered);
        result.entries.append(gathered);
      } catch (const RequestError &error) {
        const QString message = QString::fromUtf8(error.what());
        piece = QStringLiteral("#%1 ERROR: %2\n").arg(index + 1).arg(message);
        result.errors.append(piece.trimmed());
        result.entries.append(QStringLiteral("ERROR: %1").arg(message));
      } catch (const std::exception &error) {
        const QString message = QString::fromUtf8(error.what());
        piece = QStringLiteral("#%1 ERROR: %2\n").arg(index + 1).arg(message);
        result.errors.append(piece.trimmed());
        result.entries.append(QStringLiteral("ERROR: %1").arg(message));
      }
    }

    if (piece.size() > remaining) {
      piece.truncate(remaining);
      piece += QStringLiteral("[truncated: output limit]\n");
      pieces.append(piece);
      break;
    }
    pieces.append(piece);
    used += piece.size();
  }

  result.output = pieces.join(QString());
  return result;
}

} // namespace Prompter
