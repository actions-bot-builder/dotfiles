#pragma once

#include "core/models.h"
#include "watchlist/watchlisttypes.h"

#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class WatchlistClient;
class WatchlistModel;

/// Coordinates optimistic item-model updates with WatchlistClient mutations.
/// Views decide what action the user asked for; this controller owns the
/// model/client pairing and delete/restore/permanent-delete dispatch.
class WatchlistActionController : public QObject {
  Q_OBJECT
public:
  WatchlistActionController(WatchlistModel *model, WatchlistClient *client,
                            QObject *parent = nullptr);

  void setWatchedSeason(const QString &itemId, std::optional<quint32> season,
                        std::optional<quint32> totalUnits);
  void toggleMovieWatched(const QString &itemId);
  /// Mirrors the existing model + client completion writes, including clearing
  /// a game's status when it becomes completed.
  void setCompleted(const MediaItem &item, bool completed);
  void setProgress(const MediaItem &item, quint32 progress);
  void setStatus(const QString &itemId, const QString &status);
  void setBacklog(const QString &itemId, bool backlog);
  void setTrackNextSeason(const QString &itemId, bool track);
  void setIgnored(const QString &itemId, bool ignored);
  void updateNotes(const QString &itemId, const QString &notes);
  void updateTitle(const QString &itemId, const QString &title);
  void updateTags(const QString &itemId, const QStringList &tags);
  void setItemType(const QString &itemId, const QString &type);
  void fullyIgnore(const QString &itemId);
  void deleteShow(const QString &itemId,
                  std::function<void(MutationOutcome)> completion = {});
  void restoreShow(const QString &itemId,
                   std::function<void(MutationOutcome)> completion = {});
  void permanentlyDeleteShow(const QString &itemId,
                             std::function<void(MutationOutcome)> completion = {});
  void refreshShows();

private:
  WatchlistModel *m_model = nullptr;
  WatchlistClient *m_client = nullptr;
};
