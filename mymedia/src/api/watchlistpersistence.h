#pragma once

#include <QJsonObject>
#include <QString>

#include <functional>

/// Shared safe-save skeleton for the two user-editable watchlist JSON files.
namespace WatchlistPersistence {

enum class SaveOutcome { Written, Unchanged, Refused };

/// Saves an owned field while preserving unknown keys and refusing newer,
/// malformed, or concurrently edited files. `acceptCurrent` validates the
/// document just before writing; `writeOwned` inserts only this build's data.
SaveOutcome saveVersioned(const QString &path, int revision, bool sameLoadedPath,
                          bool savedFileExists, bool incomingMatchesSaved,
                          bool missingIsUnchanged,
                          const std::function<bool(const QJsonObject &root)> &acceptCurrent,
                          const std::function<void(QJsonObject &root)> &writeOwned);

} // namespace WatchlistPersistence
