#include "watchlist/watchlistpersistence.h"

#include <common-qt/json_store.h>

#include <QFileInfo>

namespace WatchlistPersistence {

SaveOutcome saveVersioned(const QString &path, int revision, bool sameLoadedPath,
                          bool savedFileExists, bool incomingMatchesSaved,
                          bool missingIsUnchanged,
                          const std::function<bool(const QJsonObject &root)> &acceptCurrent,
                          const std::function<void(QJsonObject &root)> &writeOwned) {
  if (path.isEmpty()) {
    return SaveOutcome::Refused;
  }

  if (incomingMatchesSaved && sameLoadedPath && savedFileExists) {
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
      return missingIsUnchanged ? SaveOutcome::Unchanged : SaveOutcome::Refused;
    }
    QString error;
    const QJsonObject current = CommonUi::JsonStore::readObject(path, &error);
    return error.isEmpty() && CommonUi::JsonStore::dataRevision(current) <= revision
               ? SaveOutcome::Unchanged
               : SaveOutcome::Refused;
  }

  const bool saved = CommonUi::JsonStore::updateIf(path, [&](QJsonObject &root) {
    if (CommonUi::JsonStore::dataRevision(root) > revision) {
      return false;
    }
    if (acceptCurrent && !acceptCurrent(root)) {
      return false;
    }
    if (writeOwned) {
      writeOwned(root);
    }
    root.insert(QString::fromLatin1(CommonUi::JsonStore::kDataRevisionKey), revision);
    return true;
  });
  return saved ? SaveOutcome::Written : SaveOutcome::Refused;
}

} // namespace WatchlistPersistence
