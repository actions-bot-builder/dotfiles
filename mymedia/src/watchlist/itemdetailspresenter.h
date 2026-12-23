#pragma once

#include "core/anilistmodels.h"
#include "core/models.h"
#include "watchlist/watchlisttypes.h"
#include "watchlist/watchordermodels.h"

#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

class CatalogueController;
class WatchlistActionController;
class WatchlistModel;
class WatchlistClient;

/// Coordinates the details view's cached lookups and direct mutations so the
/// widget does not reach into controller state or pair model writes itself.
class ItemDetailsPresenter : public QObject {
  Q_OBJECT
public:
  ItemDetailsPresenter(WatchlistModel *model, WatchlistActionController *actions,
                       WatchlistClient *client, CatalogueController *catalogue,
                       QObject *parent = nullptr);

  bool hasClient() const { return m_client != nullptr && m_actions != nullptr; }
  bool isItemDeleted(const MediaItem &item) const;

  QString mainWatchlistIdFor(const QString &imdbId) const;
  WatchOrderRecord cachedWatchOrder(const QString &imdbId) const;
  const QHash<QString, WatchOrderRecord> &cachedWatchOrdersById() const;
  int relatedTitlesCount(const QString &imdbId) const;
  void ensureRelatedTitlesLoaded(const QString &imdbId);
  bool listFetchPending() const;
  quint64 airingAnilistIdFor(const QString &imdbId) const;

  /// Fetches the AniList watch order once per title when it is missing and no
  /// list snapshot is still in flight.
  void requestMissingWatchOrder(const QString &imdbId);
  void ensureSynopsisFor(const MediaItem &item);
  QPixmap cachedPoster(const QString &imdbId) const;
  void ensurePosterFor(const MediaItem &item);
  void fetchAnimeAiring(
      const QString &title, quint64 anilistId,
      std::function<void(bool success, const AniListAiringSchedule &schedule)> callback);

  /// Applies notes to the model immediately and dispatches the change; ignores
  /// deleted or unchanged titles.
  void updateNotes(const QString &imdbId, const QString &notes);
  void updateTitle(const QString &imdbId, const QString &title);
  void updateTags(const QString &imdbId, const QStringList &tags);
  void setItemType(const QString &imdbId, const QString &type);

  QList<PlaylistEntry> cachedPlaylists() const;
  void fetchPlaylists();
  void setPlaylistMembership(
      const QString &name, const QStringList &ids, bool present,
      std::function<void(bool success, const QString &error)> completion = {});
  void createPlaylist(
      const QString &name,
      std::function<void(bool success, const QString &error)> completion = {});
  void deletePlaylist(
      const QString &name,
      std::function<void(bool success, const QString &error)> completion = {});

signals:
  void watchOrdersUpdated();
  void watchOrderUpdated(const QString &watchlistId, const WatchOrderRecord &record);
  void showsFetchCompleted(const QString &revision, bool succeeded);
  void playlistsUpdated();
  void relatedTitlesCacheLoaded(const QString &imdbId);

private:
  WatchlistModel *m_model = nullptr;
  WatchlistActionController *m_actions = nullptr;
  WatchlistClient *m_client = nullptr;
  CatalogueController *m_catalogue = nullptr;
  QSet<QString> m_watchOrderFetchRequested;
};
