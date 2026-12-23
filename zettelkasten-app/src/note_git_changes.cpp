#include "note_git_changes.h"

#include <QRegularExpression>

#include <algorithm>

namespace Zettelkasten {

namespace {

QStringList changedNoteIds(const QString &diffOutput) {
  static const QRegularExpression notePathPattern(
      QStringLiteral(R"(^\d{14}/README\.md$)"));
  QStringList ids;
  for (const QString &line : diffOutput.split('\n', Qt::SkipEmptyParts)) {
    const QStringList fields = line.split('\t');
    // The first field is the status; renames add a second path.
    for (int field = 1; field < fields.size(); ++field) {
      if (notePathPattern.match(fields.at(field)).hasMatch()) {
        const QString id = fields.at(field).left(14);
        if (!ids.contains(id)) {
          ids.append(id);
        }
      }
    }
  }
  std::sort(ids.begin(), ids.end(), std::greater<QString>());
  return ids;
}

} // namespace

bool changedNoteIdsBetween(const CommonUi::GitRepository &repository,
                           const QString &before, const QString &after,
                           QStringList *changedIds, QString *error) {
  if (before.isEmpty() || after.isEmpty()) {
    return true;
  }

  const CommonUi::GitResult diff =
      repository.run({QStringLiteral("diff"), QStringLiteral("--name-status"),
                      before, after, QStringLiteral("--")});
  if (!diff.succeeded()) {
    if (error) {
      *error = diff.error;
    }
    return false;
  }
  if (changedIds) {
    *changedIds = changedNoteIds(diff.output);
  }
  return true;
}

} // namespace Zettelkasten
