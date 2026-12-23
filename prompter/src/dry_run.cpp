#include "dry_run.h"
#include <common-qt/prelude.h>

#include "context_gatherer.h"
#include "patch_engine.h"



namespace Prompter {
namespace {

constexpr int kMaxReadLines = 500;

QString canonicalRoot(const QString &repository) {
  const QFileInfo info(repository);
  return info.canonicalFilePath().isEmpty() ? QDir::cleanPath(info.absoluteFilePath())
                                            : info.canonicalFilePath();
}

bool resolveRelative(const QString &root, const QString &raw, QString *absolute,
                     QString *relative, bool allowOutside = false) {
  if (raw.isEmpty() || QDir::isAbsolutePath(raw)) {
    return false;
  }
  const QString cleaned = QDir::cleanPath(QDir(root).absoluteFilePath(raw));
  const QString rel = QDir(root).relativeFilePath(cleaned);
  if (!allowOutside &&
      (rel == QStringLiteral("..") || rel.startsWith(QStringLiteral("../")))) {
    return false;
  }
  *absolute = cleaned;
  *relative = QDir::fromNativeSeparators(rel);
  return true;
}

QString canonicalPathThroughExistingAncestor(const QString &path) {
  QString existing = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
  QStringList remaining;
  while (!QFileInfo(existing).exists() && !QFileInfo(existing).isSymLink()) {
    const QFileInfo info(existing);
    const QString parent = info.absolutePath();
    if (parent == existing || info.fileName().isEmpty()) {
      return existing;
    }
    remaining.prepend(info.fileName());
    existing = parent;
  }

  QString resolved = QFileInfo(existing).canonicalFilePath();
  if (resolved.isEmpty()) {
    resolved = existing;
  }
  for (const QString &component : remaining) {
    resolved = QDir(resolved).absoluteFilePath(component);
  }
  return QDir::cleanPath(resolved);
}

bool pathEscapesBase(const QString &root, const QString &absolute) {
  const QString cleaned = QDir::cleanPath(absolute);
  if (cleaned != root && !cleaned.startsWith(root + QLatin1Char('/'))) {
    return true;
  }

  // Resolve the parent rather than the target itself. A symlinked parent may
  // lead outside the base, while a symlink at the target remains rejected by
  // the patch applier.
  const QString parent =
      canonicalPathThroughExistingAncestor(QFileInfo(cleaned).absolutePath());
  return parent != root && !parent.startsWith(root + QLatin1Char('/'));
}

QString readNormalized(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return QString::fromUtf8(file.readAll())
      .replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
      .replace(QLatin1Char('\r'), QLatin1Char('\n'));
}

QVector<int> editPositions(const QString &content, const QString &find) {
  QVector<int> positions;
  int cursor = 0;
  while (true) {
    const qsizetype position = content.indexOf(find, cursor);
    if (position < 0) {
      break;
    }
    positions.append(static_cast<int>(position));
    cursor = static_cast<int>(position + find.size());
  }
  return positions;
}

QString applyEditForSimulation(const QString &content, const QJsonObject &edit,
                               QString *error) {
  const QString find = edit.value(QStringLiteral("find")).toString();
  const QString replace = edit.value(QStringLiteral("replace")).toString();
  if (find.isEmpty()) {
    *error = QStringLiteral("find must be a non-empty string.");
    return content;
  }

  const QVector<int> occurrences = editPositions(content, find);
  if (occurrences.isEmpty()) {
    *error = QStringLiteral("find string does not occur in the current file state.");
    return content;
  }

  QVector<int> positions;
  const QJsonValue matches = edit.value(QStringLiteral("matches"));
  const bool replaceAll = edit.value(QStringLiteral("replaceAll")).toBool(false);
  if (!matches.isUndefined() && !matches.isNull()) {
    if (!matches.isArray() || matches.toArray().isEmpty()) {
      *error = QStringLiteral("matches must be a non-empty array of 1-based occurrence indices.");
      return content;
    }
    QVector<int> targets;
    for (const QJsonValue &value : matches.toArray()) {
      if (!value.isDouble()) {
        *error = QStringLiteral("matches must contain only integers.");
        return content;
      }
      targets.append(value.toInt());
    }
    QSet<int> seen;
    for (const int target : targets) {
      if (target < 1 || target > occurrences.size()) {
        *error = QStringLiteral("matches index(es) out of range; found %1 occurrence(s).")
                     .arg(occurrences.size());
        return content;
      }
      if (!seen.contains(target)) {
        seen.insert(target);
        positions.append(occurrences.at(target - 1));
      }
    }
  } else if (replaceAll) {
    positions = occurrences;
  } else if (occurrences.size() != 1) {
    *error = QStringLiteral("find is ambiguous: occurs %1 times; specify replaceAll or matches.")
                 .arg(occurrences.size());
    return content;
  } else {
    positions.append(occurrences.first());
  }

  std::sort(positions.begin(), positions.end(), std::greater<int>());
  QString updated = content;
  for (const int position : positions) {
    updated.replace(position, find.size(), replace);
  }
  return updated;
}

int runQuiet(const QStringList &arguments, const QString &cwd) {
  const QString program = QStandardPaths::findExecutable(arguments.first());
  if (program.isEmpty()) {
    return -1;
  }
  QProcess process;
  process.setWorkingDirectory(cwd);
  process.setProcessChannelMode(QProcess::MergedChannels);
  process.start(program, arguments.mid(1));
  if (!process.waitForStarted(3000)) {
    return -1;
  }
  process.waitForFinished(15000);
  return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
}

QVector<Finding> checkContextRequest(const QJsonObject &request, int index,
                                     const QString &root, const QString &rg) {
  const QString location = QStringLiteral("context_requests[%1]").arg(index);
  QVector<Finding> findings;
  try {
    const QJsonObject normalized = normalizeContextRequest(request);
    const QString action = normalized.value(QStringLiteral("action")).toString();
    const QString rawPath = normalized.value(QStringLiteral("path")).toString();

    if (action.startsWith(QStringLiteral("git_"))) {
      if (runQuiet({QStringLiteral("git"), QStringLiteral("-C"), root,
                    QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")},
                   root) != 0) {
        findings.append({QStringLiteral("ERROR"), location,
                         QStringLiteral("repository directory is not inside a Git worktree.")});
        return findings;
      }
    }

    QString absolute;
    QString relative;
    if (action != QStringLiteral("git_status")) {
      if (!rawPath.isEmpty() && !resolveRelative(root, rawPath, &absolute, &relative)) {
        findings.append({QStringLiteral("ERROR"), location,
                         QStringLiteral("invalid repository path: %1").arg(rawPath)});
        return findings;
      }
      if (action == QStringLiteral("read_file") || action == QStringLiteral("git_blame")) {
        if (!QFileInfo(absolute).isFile()) {
          findings.append({QStringLiteral("ERROR"), location,
                           QStringLiteral("file does not exist or is not a file: %1")
                               .arg(relative)});
          return findings;
        }
      } else if (action == QStringLiteral("list_files") || action == QStringLiteral("tree")) {
        if (!QFileInfo(absolute).isDir()) {
          findings.append({QStringLiteral("ERROR"), location,
                           QStringLiteral("directory does not exist: %1").arg(relative)});
          return findings;
        }
      } else if (action == QStringLiteral("search") && !QFileInfo::exists(absolute)) {
        findings.append({QStringLiteral("ERROR"), location,
                         QStringLiteral("path does not exist: %1").arg(relative)});
        return findings;
      }
    }

    if (action == QStringLiteral("read_file")) {
      const QStringList lines = readNormalized(absolute).split(QLatin1Char('\n'));
      const int start = normalized.value(QStringLiteral("start_line")).toInt(1);
      const int fileLines =
          lines.isEmpty() || (lines.size() == 1 && lines.first().isEmpty())
              ? 0
              : static_cast<int>(lines.size());
      int end = normalized.value(QStringLiteral("end_line")).isUndefined()
                    ? std::min(fileLines, start + kMaxReadLines - 1)
                    : normalized.value(QStringLiteral("end_line")).toInt();
      if (start > fileLines) {
        findings.append({QStringLiteral("ERROR"), location,
                         QStringLiteral("start line %1 exceeds file length (%2 lines).")
                             .arg(start)
                             .arg(fileLines)});
      } else if (end < start) {
        findings.append({QStringLiteral("ERROR"), location,
                         QStringLiteral("end line %1 is before start line %2.")
                             .arg(end)
                             .arg(start)});
      } else if (end - start + 1 > kMaxReadLines) {
        findings.append({QStringLiteral("ERROR"), location,
                         QStringLiteral("read range exceeds %1 lines.").arg(kMaxReadLines)});
      } else if (end > fileLines) {
        findings.append({QStringLiteral("WARNING"), location,
                         QStringLiteral("end line %1 exceeds file length; the read will stop "
                                        "at line %2.")
                             .arg(end)
                             .arg(fileLines)});
      } else {
        findings.append({QStringLiteral("OK"), location,
                         QStringLiteral("read range %1-%2 exists in %3.")
                             .arg(start)
                             .arg(end)
                             .arg(relative)});
      }
    } else if (action == QStringLiteral("search")) {
      if (rg.isEmpty()) {
        findings.append({QStringLiteral("ERROR"), location,
                         QStringLiteral("rg was not found in PATH; search request cannot be "
                                        "checked.")});
      } else {
        QStringList arguments{QStringLiteral("rg"), QStringLiteral("--color"),
                              QStringLiteral("never"), QStringLiteral("--quiet"),
                              QStringLiteral("--no-ignore"), QStringLiteral("--text")};
        if (normalized.value(QStringLiteral("include_hidden")).toBool()) {
          arguments.append(QStringLiteral("--hidden"));
        }
        if (normalized.value(QStringLiteral("fixed_string")).toBool()) {
          arguments.append(QStringLiteral("--fixed-strings"));
        }
        if (!normalized.value(QStringLiteral("case_sensitive")).toBool(true)) {
          arguments.append(QStringLiteral("--ignore-case"));
        }
        arguments << QStringLiteral("--")
                  << normalized.value(QStringLiteral("pattern")).toString() << relative;
        const int code = runQuiet(arguments, root);
        if (code == 0) {
          findings.append({QStringLiteral("OK"), location,
                           QStringLiteral("ripgrep pattern matches in %1.").arg(relative)});
        } else if (code == 1) {
          findings.append({QStringLiteral("WARNING"), location,
                           QStringLiteral("ripgrep found no matches for the requested "
                                          "pattern in %1.")
                               .arg(relative)});
        } else {
          findings.append({QStringLiteral("ERROR"), location,
                           QStringLiteral("ripgrep rejected the search request.")});
        }
      }
    } else {
      findings.append({QStringLiteral("OK"), location,
                       QStringLiteral("%1 request syntax is valid.").arg(action)});
    }
  } catch (const std::exception &error) {
    findings.append({QStringLiteral("ERROR"), location, QString::fromUtf8(error.what())});
  }
  return findings;
}

} // namespace

QVector<Finding> runDryRun(const QJsonObject &plan, const QString &repository,
                           const QStringList &schemaErrors) {
  const QString root = canonicalRoot(repository);
  QVector<Finding> findings;
  if (!QFileInfo(root).isDir()) {
    return {{QStringLiteral("ERROR"), QStringLiteral("repository"),
             QStringLiteral("directory does not exist: %1").arg(root)}};
  }

  for (const QString &error : schemaErrors) {
    findings.append({QStringLiteral("ERROR"), QStringLiteral("schema"), error});
  }

  const QString rg = QStandardPaths::findExecutable(QStringLiteral("rg"));
  if (rg.isEmpty()) {
    findings.append({QStringLiteral("WARNING"), QStringLiteral("tools"),
                     QStringLiteral("rg was not found; search and pattern checks are limited.")});
  } else {
    findings.append({QStringLiteral("OK"), QStringLiteral("tools"),
                     QStringLiteral("rg: %1").arg(rg)});
  }

  const QJsonValue requestsValue = plan.value(QStringLiteral("context_requests"));
  const QJsonValue operationsValue = plan.value(QStringLiteral("operations"));
  const QJsonArray requests = requestsValue.isArray() ? requestsValue.toArray() : QJsonArray();
  const QJsonArray operations =
      operationsValue.isArray() ? operationsValue.toArray() : QJsonArray();

  if (!requests.isEmpty() && !operations.isEmpty()) {
    findings.append({QStringLiteral("ERROR"), QStringLiteral("response"),
                     QStringLiteral("context_requests and operations must not both be "
                                    "non-empty.")});
  }

  for (qsizetype index = 0; index < requests.size(); ++index) {
    if (!requests.at(index).isObject()) {
      findings.append({QStringLiteral("ERROR"),
                       QStringLiteral("context_requests[%1]").arg(index),
                       QStringLiteral("request must be an object.")});
      continue;
    }
    findings += checkContextRequest(requests.at(index).toObject(),
                                    static_cast<int>(index), root, rg);
  }

  QHash<QString, QString> virtualContent;
  QSet<QString> virtualMissing;

  auto targetExists = [&](const QString &relative, const QString &absolute) {
    if (virtualContent.contains(relative)) {
      return true;
    }
    if (virtualMissing.contains(relative)) {
      return false;
    }
    return QFileInfo::exists(absolute);
  };

  auto getContent = [&](const QString &relative, const QString &absolute) {
    return virtualContent.contains(relative) ? virtualContent.value(relative)
                                             : readNormalized(absolute);
  };

  for (qsizetype index = 0; index < operations.size(); ++index) {
    const QString location = QStringLiteral("operations[%1]").arg(index);
    if (!operations.at(index).isObject()) {
      findings.append({QStringLiteral("ERROR"), location,
                       QStringLiteral("operation must be an object.")});
      continue;
    }
    const QJsonObject operation = operations.at(index).toObject();
    const QString op = operation.value(QStringLiteral("op")).toString();

    try {
      if (op == QStringLiteral("create") || op == QStringLiteral("update") ||
          op == QStringLiteral("delete")) {
        const QString rawPath = operation.value(QStringLiteral("path")).toString();
        QString absolute;
        QString relative;
        if (!resolveRelative(root, rawPath, &absolute, &relative, true)) {
          throw RequestError(
              QStringLiteral("Path must be a non-empty relative path: %1")
                  .arg(rawPath));
        }
        if (pathEscapesBase(root, absolute)) {
          findings.append({QStringLiteral("WARNING"), location,
                           QStringLiteral("path resolves outside the selected base directory "
                                          "and will be modified: %1")
                               .arg(rawPath)});
        }
        if (relative == QStringLiteral(".")) {
          throw RequestError(
              QStringLiteral("File operations must target a file path, not the repository "
                             "root."));
        }
        const bool exists = targetExists(relative, absolute);

        if (op == QStringLiteral("create")) {
          if (exists) {
            findings.append({QStringLiteral("ERROR"), location,
                             QStringLiteral("create target already exists: %1.")
                                 .arg(relative)});
          } else {
            virtualContent.insert(relative,
                                  operation.value(QStringLiteral("content")).toString());
            virtualMissing.remove(relative);
            findings.append({QStringLiteral("OK"), location,
                             QStringLiteral("new file path is available: %1.")
                                 .arg(relative)});
          }
        } else if (op == QStringLiteral("update")) {
          if (!exists || (!QFileInfo(absolute).isFile() &&
                          !virtualContent.contains(relative))) {
            findings.append({QStringLiteral("ERROR"), location,
                             QStringLiteral("update target does not exist as a file: %1.")
                                 .arg(relative)});
            continue;
          }
          QString content = getContent(relative, absolute);
          const QJsonArray edits = operation.value(QStringLiteral("edits")).toArray();
          if (edits.isEmpty()) {
            findings.append({QStringLiteral("ERROR"), location,
                             QStringLiteral("update requires a non-empty edits array.")});
            continue;
          }

          for (qsizetype editIndex = 0; editIndex < edits.size(); ++editIndex) {
            const QString editLocation =
                QStringLiteral("%1.edits[%2]").arg(location).arg(editIndex);
            if (!edits.at(editIndex).isObject()) {
              findings.append({QStringLiteral("ERROR"), editLocation,
                               QStringLiteral("edit must be an object.")});
              continue;
            }
            const QJsonObject edit = edits.at(editIndex).toObject();
            const QString find = edit.value(QStringLiteral("find")).toString();
            if (find.isEmpty()) {
              findings.append({QStringLiteral("ERROR"), editLocation,
                               QStringLiteral("find must be a non-empty string.")});
              continue;
            }
            const int beforeCount = editPositions(content, find).size();
            QString error;
            const QString updated = applyEditForSimulation(content, edit, &error);
            if (!error.isEmpty()) {
              findings.append({QStringLiteral("ERROR"), editLocation, error});
            } else {
              content = updated;
              findings.append({QStringLiteral("OK"), editLocation,
                               QStringLiteral("find matched and replacement is unambiguous "
                                              "(%1 occurrence(s) before this edit).")
                                   .arg(beforeCount)});
            }
          }
          virtualContent.insert(relative, content);
          virtualMissing.remove(relative);
        } else {
          if (!exists) {
            findings.append({QStringLiteral("WARNING"), location,
                             QStringLiteral("delete target does not exist: %1; treated as a "
                                            "no-op.")
                                 .arg(relative)});
          } else if (!QFileInfo(absolute).isFile() &&
                     !virtualContent.contains(relative)) {
            findings.append({QStringLiteral("ERROR"), location,
                             QStringLiteral("delete target is not a regular file: %1.")
                                 .arg(relative)});
          } else {
            virtualContent.remove(relative);
            virtualMissing.insert(relative);
            findings.append({QStringLiteral("WARNING"), location,
                             QStringLiteral("will delete %1.").arg(relative)});
          }
        }
      } else if (op == QStringLiteral("rename")) {
        QString sourceAbs;
        QString sourceRel;
        QString destinationAbs;
        QString destinationRel;
        const QString sourcePath = operation.value(QStringLiteral("from")).toString();
        const QString destinationPath = operation.value(QStringLiteral("to")).toString();
        if (!resolveRelative(root, sourcePath, &sourceAbs, &sourceRel, true) ||
            !resolveRelative(root, destinationPath, &destinationAbs, &destinationRel, true)) {
          throw RequestError(QStringLiteral("Rename paths must be valid relative paths."));
        }
        if (pathEscapesBase(root, sourceAbs)) {
          findings.append({QStringLiteral("WARNING"), location,
                           QStringLiteral("rename source resolves outside the selected base "
                                          "directory: %1")
                               .arg(sourcePath)});
        }
        if (pathEscapesBase(root, destinationAbs)) {
          findings.append({QStringLiteral("WARNING"), location,
                           QStringLiteral("rename destination resolves outside the selected "
                                          "base directory: %1")
                               .arg(destinationPath)});
        }
        if (sourceRel == QStringLiteral(".") || destinationRel == QStringLiteral(".")) {
          throw RequestError(
              QStringLiteral("Rename paths must identify files, not the repository root."));
        }
        if (!targetExists(sourceRel, sourceAbs)) {
          findings.append({QStringLiteral("ERROR"), location,
                           QStringLiteral("rename source does not exist: %1.")
                               .arg(sourceRel)});
        } else if (targetExists(destinationRel, destinationAbs)) {
          findings.append({QStringLiteral("ERROR"), location,
                           QStringLiteral("rename destination already exists: %1.")
                               .arg(destinationRel)});
        } else if (!QFileInfo(sourceAbs).isFile() &&
                   !virtualContent.contains(sourceRel)) {
          findings.append({QStringLiteral("ERROR"), location,
                           QStringLiteral("rename source is not a regular file: %1.")
                               .arg(sourceRel)});
        } else {
          virtualContent.insert(destinationRel, getContent(sourceRel, sourceAbs));
          virtualContent.remove(sourceRel);
          virtualMissing.insert(sourceRel);
          virtualMissing.remove(destinationRel);
          findings.append({QStringLiteral("OK"), location,
                           QStringLiteral("rename source/destination checks passed: %1 -> %2.")
                               .arg(sourceRel, destinationRel)});
        }
      } else {
        findings.append({QStringLiteral("ERROR"), location,
                         QStringLiteral("unknown operation type: '%1'.").arg(op)});
      }
    } catch (const std::exception &error) {
      findings.append({QStringLiteral("ERROR"), location, QString::fromUtf8(error.what())});
    }
  }

  if (findings.isEmpty()) {
    findings.append({QStringLiteral("OK"), QStringLiteral("dry run"),
                     QStringLiteral("no issues found.")});
  }
  return findings;
}

} // namespace Prompter
