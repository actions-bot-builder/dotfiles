#pragma once

#include <common-qt/git_repository.h>

#include <QString>
#include <QStringList>

// Computes changed note IDs between two git revisions.

namespace Zettelkasten {

/// Returns changed note IDs between two revisions, newest first.
bool changedNoteIdsBetween(const CommonUi::GitRepository &repository,
                           const QString &before, const QString &after,
                           QStringList *changedIds, QString *error = nullptr);

} // namespace Zettelkasten
