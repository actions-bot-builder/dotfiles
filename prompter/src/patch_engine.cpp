#include "patch_engine.h"
#include <common-qt/prelude.h>



namespace Prompter {
namespace {

constexpr int kDiffContext = 3;

QString normalized(QString content) {
  return content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
      .replace(QLatin1Char('\r'), QLatin1Char('\n'));
}

QString canonicalOrAbsolute(const QString &path) {
  const QFileInfo info(path);
  const QString canonical = info.canonicalFilePath();
  return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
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

  const QFileInfo existingInfo(existing);
  QString resolved = existingInfo.canonicalFilePath();
  if (resolved.isEmpty()) {
    if (existingInfo.isSymLink()) {
      return {};
    }
    resolved = existing;
  }
  for (const QString &component : remaining) {
    resolved = QDir(resolved).absoluteFilePath(component);
  }
  return QDir::cleanPath(resolved);
}

bool isInsideBase(const QString &root, const QString &path) {
  const QString prefix = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
  return path == root || path.startsWith(prefix);
}

QString readNormalized(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    throw PatchError(QStringLiteral("could not read %1: %2").arg(path, file.errorString()));
  }
  return normalized(QString::fromUtf8(file.readAll()));
}

void atomicWrite(const QString &path, const QString &content) {
  const QString directory = QFileInfo(path).absolutePath();
  if (!QDir().mkpath(directory)) {
    throw PatchError(QStringLiteral("could not create directory %1").arg(directory));
  }

  const QFile::Permissions permissions =
      QFileInfo::exists(path) ? QFile::permissions(path) : QFile::Permissions();
  QSaveFile file(path);
  file.setDirectWriteFallback(false);
  if (!file.open(QIODevice::WriteOnly)) {
    throw PatchError(QStringLiteral("could not write %1: %2").arg(path, file.errorString()));
  }
  file.write(content.toUtf8());
  if (!file.commit()) {
    throw PatchError(QStringLiteral("could not write %1: %2").arg(path, file.errorString()));
  }
  if (permissions != QFile::Permissions()) {
    QFile::setPermissions(path, permissions);
  }
}

QJsonObject withError(const QJsonValue &operation, const QString &message) {
  QJsonObject entry = operation.isObject() ? operation.toObject()
                                           : QJsonObject{{QStringLiteral("operation"),
                                                          operation}};
  entry.insert(QStringLiteral("error"), message);
  return entry;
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

QString applySingleEdit(const QString &content, const QJsonObject &edit) {
  const QString find = edit.value(QStringLiteral("find")).toString();
  const QString replace = edit.value(QStringLiteral("replace")).toString();
  const bool replaceAll = edit.value(QStringLiteral("replaceAll")).toBool(false);
  if (find.isEmpty()) {
    throw PatchError(QStringLiteral("empty find string"));
  }

  const QVector<int> occurrences = editPositions(content, find);
  if (occurrences.isEmpty()) {
    throw PatchError(QStringLiteral("find not found: '%1'").arg(find));
  }

  QVector<int> positions;
  const QJsonValue matchesValue = edit.value(QStringLiteral("matches"));
  if (!matchesValue.isUndefined() && !matchesValue.isNull()) {
    QVector<int> targets;
    if (matchesValue.isDouble()) {
      targets.append(matchesValue.toInt());
    } else if (matchesValue.isArray()) {
      for (const QJsonValue &value : matchesValue.toArray()) {
        if (!value.isDouble()) {
          throw PatchError(QStringLiteral("'matches' must contain integers"));
        }
        targets.append(value.toInt());
      }
    } else {
      throw PatchError(QStringLiteral("'matches' must be an integer or array of integers"));
    }
    if (targets.isEmpty()) {
      throw PatchError(QStringLiteral("'matches' list cannot be empty"));
    }
    for (const int target : targets) {
      if (target < 1 || target > occurrences.size()) {
        throw PatchError(QStringLiteral("match index %1 out of range (found %2 occurrence(s))")
                             .arg(target)
                             .arg(occurrences.size()));
      }
    }
    QSet<int> seen;
    for (const int target : targets) {
      if (!seen.contains(target)) {
        seen.insert(target);
        positions.append(occurrences.at(target - 1));
      }
    }
  } else if (replaceAll) {
    positions = occurrences;
  } else {
    if (occurrences.size() != 1) {
      throw PatchError(
          QStringLiteral("find must match exactly once, matched %1 (use 'replaceAll': true "
                         "or 'matches': [1, ...] to specify which)")
              .arg(occurrences.size()));
    }
    positions.append(occurrences.first());
  }

  std::sort(positions.begin(), positions.end(), std::greater<int>());
  QString updated = content;
  for (const int position : positions) {
    updated.replace(position, find.size(), replace);
  }
  return updated;
}

QStringList splitLines(const QString &text) {
  return text.split(QLatin1Char('\n'));
}

} // namespace

QString safeJoin(const QString &base, const QString &relative) {
  if (relative.isEmpty()) {
    throw PatchError(QStringLiteral("Path must not be empty"));
  }
  if (QDir::isAbsolutePath(relative)) {
    throw PatchError(QStringLiteral("Absolute path not allowed: %1").arg(relative));
  }
  const QString baseAbs = canonicalOrAbsolute(base);
  const QString full = QDir::cleanPath(QDir(baseAbs).absoluteFilePath(relative));
  if (full == baseAbs || !isInsideBase(baseAbs, full)) {
    throw PatchError(QStringLiteral("Path escapes base directory: %1").arg(relative));
  }
  const QString parent =
      canonicalPathThroughExistingAncestor(QFileInfo(full).absolutePath());
  if (parent.isEmpty() || !isInsideBase(baseAbs, parent)) {
    throw PatchError(QStringLiteral("Path resolves outside base directory: %1").arg(relative));
  }
  if (QFileInfo(full).isSymLink()) {
    throw PatchError(QStringLiteral("Refusing to operate on a symlink path: %1").arg(relative));
  }
  return full;
}

QStringList semanticValidateOp(const QJsonValue &operation) {
  QStringList errors;
  if (!operation.isObject()) {
    return {QStringLiteral("operation must be a JSON object")};
  }
  const QJsonObject object = operation.toObject();
  const QString type = object.value(QStringLiteral("op")).toString();
  if (type.isEmpty()) {
    return {QStringLiteral("missing 'op' field")};
  }

  if (type == QStringLiteral("create")) {
    for (const QString &key : {QStringLiteral("path"), QStringLiteral("content")}) {
      if (!object.contains(key)) {
        errors.append(QStringLiteral("create requires '%1'").arg(key));
      }
    }
  } else if (type == QStringLiteral("update")) {
    if (!object.contains(QStringLiteral("path"))) {
      errors.append(QStringLiteral("update requires 'path'"));
    }
    const QJsonValue editsValue = object.value(QStringLiteral("edits"));
    if (!editsValue.isArray() || editsValue.toArray().isEmpty()) {
      errors.append(QStringLiteral("update requires non-empty 'edits'"));
    } else {
      const QJsonArray edits = editsValue.toArray();
      for (qsizetype index = 0; index < edits.size(); ++index) {
        if (!edits.at(index).isObject()) {
          errors.append(QStringLiteral("edits[%1] must be an object").arg(index));
          continue;
        }
        const QJsonObject edit = edits.at(index).toObject();
        for (const QString &key : {QStringLiteral("find"), QStringLiteral("replace")}) {
          if (!edit.contains(key)) {
            errors.append(QStringLiteral("edits[%1]: missing '%2'").arg(index).arg(key));
          }
        }
        if (edit.value(QStringLiteral("find")).toString().isEmpty()) {
          errors.append(QStringLiteral("edits[%1]: empty 'find'").arg(index));
        }
        if (edit.contains(QStringLiteral("matches"))) {
          const QJsonValue matches = edit.value(QStringLiteral("matches"));
          if (!matches.isDouble() && !matches.isArray()) {
            errors.append(QStringLiteral(
                             "edits[%1]: 'matches' must be an integer or array of integers")
                             .arg(index));
          } else if (matches.isArray()) {
            const QJsonArray values = matches.toArray();
            for (qsizetype itemIndex = 0; itemIndex < values.size(); ++itemIndex) {
              const QJsonValue item = values.at(itemIndex);
              if (!item.isDouble()) {
                errors.append(QStringLiteral("edits[%1].matches[%2]: expected integer")
                                  .arg(index)
                                  .arg(itemIndex));
              } else if (item.toInt() < 1) {
                errors.append(QStringLiteral("edits[%1].matches[%2]: match index must be >= 1")
                                  .arg(index)
                                  .arg(itemIndex));
              }
            }
          } else if (matches.toInt() < 1) {
            errors.append(
                QStringLiteral("edits[%1]: match index must be >= 1").arg(index));
          }
        }
        if (edit.contains(QStringLiteral("replaceAll")) &&
            !edit.value(QStringLiteral("replaceAll")).isBool()) {
          errors.append(
              QStringLiteral("edits[%1]: 'replaceAll' must be a boolean").arg(index));
        }
      }
    }
  } else if (type == QStringLiteral("delete")) {
    if (!object.contains(QStringLiteral("path"))) {
      errors.append(QStringLiteral("delete requires 'path'"));
    }
  } else if (type == QStringLiteral("rename")) {
    for (const QString &key : {QStringLiteral("from"), QStringLiteral("to")}) {
      if (!object.contains(key)) {
        errors.append(QStringLiteral("rename requires '%1'").arg(key));
      }
    }
  } else {
    errors.append(QStringLiteral("unknown op '%1'").arg(type));
  }
  return errors;
}

QStringList semanticValidate(const QJsonObject &plan) {
  QStringList errors;
  const QJsonValue operationsValue = plan.value(QStringLiteral("operations"));
  if (!operationsValue.isArray()) {
    return {QStringLiteral("operations: must be a list")};
  }
  const QJsonArray operations = operationsValue.toArray();
  for (qsizetype index = 0; index < operations.size(); ++index) {
    for (const QString &error : semanticValidateOp(operations.at(index))) {
      errors.append(QStringLiteral("operations[%1]: %2").arg(index).arg(error));
    }
  }
  return errors;
}

QString makeUnifiedDiff(const QString &original, const QString &updated,
                        const QString &path) {
  if (original == updated) {
    return {};
  }
  const QStringList before = splitLines(original);
  const QStringList after = splitLines(updated);

  qsizetype prefix = 0;
  while (prefix < before.size() && prefix < after.size() &&
         before.at(prefix) == after.at(prefix)) {
    ++prefix;
  }
  qsizetype suffix = 0;
  while (suffix < before.size() - prefix && suffix < after.size() - prefix &&
         before.at(before.size() - 1 - suffix) == after.at(after.size() - 1 - suffix)) {
    ++suffix;
  }

  qsizetype contextStart = std::max<qsizetype>(0, prefix - kDiffContext);
  qsizetype beforeEnd = before.size() - suffix;
  qsizetype afterEnd = after.size() - suffix;
  qsizetype contextEnd = std::min<qsizetype>(beforeEnd + kDiffContext, before.size());

  QString diff = QStringLiteral("--- a/%1\n+++ b/%1\n").arg(path);
  const qsizetype oldCount = contextEnd - contextStart;
  const qsizetype newCount = oldCount + (afterEnd - beforeEnd);
  diff += QStringLiteral("@@ -%1,%2 +%3,%4 @@\n")
              .arg(contextStart + 1)
              .arg(oldCount)
              .arg(contextStart + 1)
              .arg(newCount);

  auto appendLines = [&diff](const QChar prefixChar, const QStringList &lines,
                             qsizetype from, qsizetype to) {
    for (qsizetype index = from; index < to; ++index) {
      diff.append(prefixChar).append(lines.at(index)).append(QLatin1Char('\n'));
    }
  };
  appendLines(QLatin1Char(' '), before, contextStart, prefix);
  appendLines(QLatin1Char('-'), before, prefix, beforeEnd);
  appendLines(QLatin1Char('+'), after, prefix, afterEnd);
  appendLines(QLatin1Char(' '), before, beforeEnd, contextEnd);
  return diff;
}

ApplyResult applyOperations(const QJsonArray &operations, const QString &base,
                            bool partial) {
  ApplyResult result;

  auto validateAndPlan = [&](const QJsonObject &operation, bool allowPartial,
                             OperationPlan *plan, QJsonObject *retry) -> bool {
    const QString type = operation.value(QStringLiteral("op")).toString();
    if (type == QStringLiteral("create")) {
      plan->kind = QStringLiteral("create");
      plan->path = safeJoin(base, operation.value(QStringLiteral("path")).toString());
      if (QFileInfo::exists(plan->path)) {
        throw PatchError(QStringLiteral("create: file already exists: %1")
                             .arg(operation.value(QStringLiteral("path")).toString()));
      }
      plan->content = operation.value(QStringLiteral("content")).toString();
      plan->operation = operation;
      return true;
    }

    if (type == QStringLiteral("delete")) {
      plan->kind = QStringLiteral("delete");
      plan->path = safeJoin(base, operation.value(QStringLiteral("path")).toString());
      if (!QFileInfo::exists(plan->path)) {
        return false;
      }
      plan->operation = operation;
      return true;
    }

    if (type == QStringLiteral("rename")) {
      plan->kind = QStringLiteral("rename");
      plan->source = safeJoin(base, operation.value(QStringLiteral("from")).toString());
      plan->destination = safeJoin(base, operation.value(QStringLiteral("to")).toString());
      if (!QFileInfo::exists(plan->source)) {
        throw PatchError(QStringLiteral("rename: source does not exist: %1")
                             .arg(operation.value(QStringLiteral("from")).toString()));
      }
      if (QFileInfo::exists(plan->destination)) {
        throw PatchError(QStringLiteral("rename: destination exists: %1")
                             .arg(operation.value(QStringLiteral("to")).toString()));
      }
      plan->operation = operation;
      return true;
    }

    if (type == QStringLiteral("update")) {
      plan->kind = QStringLiteral("update");
      plan->path = safeJoin(base, operation.value(QStringLiteral("path")).toString());
      if (!QFileInfo::exists(plan->path)) {
        throw PatchError(QStringLiteral("update: file does not exist: %1")
                             .arg(operation.value(QStringLiteral("path")).toString()));
      }

      const QString original = readNormalized(plan->path);
      QString content = original;
      QJsonArray successful;
      QJsonArray failed;
      const QJsonArray edits = operation.value(QStringLiteral("edits")).toArray();
      for (const QJsonValue &editValue : edits) {
        try {
          content = applySingleEdit(content, editValue.toObject());
          successful.append(editValue);
        } catch (const PatchError &error) {
          if (!allowPartial) {
            throw PatchError(QStringLiteral("update: %1 (in %2)")
                                 .arg(QString::fromUtf8(error.what()),
                                      operation.value(QStringLiteral("path")).toString()));
          }
          QJsonObject failedEdit = editValue.toObject();
          failedEdit.insert(QStringLiteral("error"), QString::fromUtf8(error.what()));
          failed.append(failedEdit);
        }
      }

      plan->content = content;
      plan->operation = operation;
      plan->appliedEdits = static_cast<int>(successful.size());
      plan->totalEdits = static_cast<int>(edits.size());

      if (!failed.isEmpty()) {
        QJsonObject retryOperation{
            {QStringLiteral("op"), QStringLiteral("update")},
            {QStringLiteral("path"), operation.value(QStringLiteral("path"))},
            {QStringLiteral("edits"), failed},
        };
        for (auto it = operation.begin(); it != operation.end(); ++it) {
          if (it.key() != QStringLiteral("op") && it.key() != QStringLiteral("path") &&
              it.key() != QStringLiteral("edits")) {
            retryOperation.insert(it.key(), it.value());
          }
        }
        if (!successful.isEmpty()) {
          retryOperation.insert(QStringLiteral("applied_edits"), successful);
          retryOperation.insert(QStringLiteral("current_diff"),
                                makeUnifiedDiff(original, content,
                                                operation.value(QStringLiteral("path")).toString()));
          retryOperation.insert(
              QStringLiteral("error"),
              QStringLiteral("%1/%2 edit(s) already applied to %3; the %4 edit(s) below "
                             "failed against the post-application content.")
                  .arg(successful.size())
                  .arg(edits.size())
                  .arg(operation.value(QStringLiteral("path")).toString())
                  .arg(failed.size()));
        } else {
          retryOperation.insert(QStringLiteral("current_diff"), QString());
          retryOperation.insert(
              QStringLiteral("error"),
              QStringLiteral("all %1 edit(s) failed; file unchanged.").arg(edits.size()));
        }
        *retry = retryOperation;
      }
      return !successful.isEmpty();
    }

    throw PatchError(QStringLiteral("Unknown operation: %1").arg(type));
  };

  auto applyPlan = [](const OperationPlan &plan) {
    const QString kind = plan.kind;
    if (kind == QStringLiteral("create") || kind == QStringLiteral("update")) {
      atomicWrite(plan.path, plan.content);
    } else if (kind == QStringLiteral("delete")) {
      if (!QFile::remove(plan.path)) {
        throw PatchError(QStringLiteral("could not delete %1").arg(plan.path));
      }
    } else if (kind == QStringLiteral("rename")) {
      const QString directory = QFileInfo(plan.destination).absolutePath();
      if (!QDir().mkpath(directory)) {
        throw PatchError(QStringLiteral("could not create directory %1").arg(directory));
      }
      if (!QFile::rename(plan.source, plan.destination)) {
        throw PatchError(QStringLiteral("could not rename %1 to %2")
                             .arg(plan.source, plan.destination));
      }
    } else {
      throw PatchError(QStringLiteral("Unknown plan kind: %1").arg(kind));
    }
  };

  if (partial) {
    for (const QJsonValue &operationValue : operations) {
      const QJsonObject operation = operationValue.toObject();
      try {
        const QStringList semanticErrors = semanticValidateOp(operationValue);
        if (!semanticErrors.isEmpty()) {
          throw PatchError(semanticErrors.join(QStringLiteral("; ")));
        }
        OperationPlan plan;
        QJsonObject retry;
        const bool planned = validateAndPlan(operation, true, &plan, &retry);
        if (planned) {
          try {
            applyPlan(plan);
            result.applied.append(plan);
            if (!retry.isEmpty()) {
              result.failures.append(retry);
            }
          } catch (const std::exception &error) {
            result.failures.append(withError(
                operationValue,
                QStringLiteral("apply failed: %1").arg(QString::fromUtf8(error.what()))));
          }
        } else if (!retry.isEmpty()) {
          result.failures.append(retry);
        }
      } catch (const PatchError &error) {
        result.failures.append(withError(operationValue, error.what()));
      } catch (const std::exception &error) {
        result.failures.append(withError(operationValue, QString::fromUtf8(error.what())));
      }
    }
  } else {
    QVector<OperationPlan> plans;
    for (const QJsonValue &operationValue : operations) {
      const QJsonObject operation = operationValue.toObject();
      const QStringList semanticErrors = semanticValidateOp(operationValue);
      if (!semanticErrors.isEmpty()) {
        throw PatchError(semanticErrors.join(QStringLiteral("; ")));
      }
      OperationPlan plan;
      QJsonObject retry;
      if (validateAndPlan(operation, false, &plan, &retry)) {
        plans.append(plan);
      }
    }
    for (const OperationPlan &plan : plans) {
      applyPlan(plan);
      result.applied.append(plan);
    }
  }

  return result;
}

QString retryInstructions() {
  return QStringLiteral(
      "These operations failed and must be corrected. Each failed edit has an 'error' "
      "field explaining why it failed. For 'update' ops: 'current_diff' is a unified diff "
      "showing the file state AFTER the successful edits were applied - your new 'find' "
      "strings MUST match the post-diff file content, not the pre-edit file. "
      "'applied_edits' lists which edits already landed (do not re-emit these). If an "
      "edit failed because 'find' was not found, re-read the current_diff hunks carefully: "
      "the surrounding context lines reveal the exact whitespace and content to match. "
      "Respond with a single JSON object matching prompter/aistudio_schema.json. Include "
      "only the operations listed below (omit any that already succeeded), and set "
      "context_requests to []. Do not re-emit operations that already succeeded. No prose, "
      "no markdown fences - just the JSON.");
}

} // namespace Prompter
