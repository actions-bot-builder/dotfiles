#include "watchlist/controller/itemdetailspresenter.h"

#include "catalogue/cataloguecontroller.h"
#include "core/models.h"
#include "watchlist/controller/watchlistactioncontroller.h"
#include "watchlist/model/watchlistmodel.h"
#include "api/watchlistclient.h"

ItemDetailsPresenter::ItemDetailsPresenter(WatchlistModel *model,
                                           WatchlistActionController *actions,
                                           WatchlistClient *client,
                                           CatalogueController *catalogue, QObject *parent)
    : QObject(parent), m_model(model), m_actions(actions), m_client(client),
      m_catalogue(catalogue) {
  if (m_catalogue) {
    connect(m_catalogue, &CatalogueController::relatedTitlesCacheLoaded, this,
            &ItemDetailsPresenter::relatedTitlesCacheLoaded);
  }
  if (m_client) {
    connect(m_client, &WatchlistClient::watchOrdersUpdated, this,
            &ItemDetailsPresenter::watchOrdersUpdated);
    connect(m_client, &WatchlistClient::watchOrderUpdated, this,
            &ItemDetailsPresenter::watchOrderUpdated);
    connect(m_client, &WatchlistClient::showsFetchCompleted, this,
            &ItemDetailsPresenter::showsFetchCompleted);
    connect(m_client, &WatchlistClient::playlistsUpdated, this,
            &ItemDetailsPresenter::playlistsUpdated);
  }
}

bool ItemDetailsPresenter::isItemDeleted(const MediaItem &item) const {
  return item.isDeleted || (m_model && m_model->isSessionDeleted(item.id));
}

QString ItemDetailsPresenter::mainWatchlistIdFor(const QString &imdbId) const {
  return m_client ? m_client->mainWatchlistIdFor(imdbId) : QString();
}

WatchOrderRecord ItemDetailsPresenter::cachedWatchOrder(const QString &imdbId) const {
  return m_client ? m_client->cachedWatchOrder(imdbId) : WatchOrderRecord();
}

const QHash<QString, WatchOrderRecord> &ItemDetailsPresenter::cachedWatchOrdersById() const {
  static const QHash<QString, WatchOrderRecord> empty;
  return m_client ? m_client->cachedWatchOrdersById() : empty;
}

int ItemDetailsPresenter::relatedTitlesCount(const QString &imdbId) const {
  return m_catalogue ? m_catalogue->cachedRelatedTitles(imdbId).size() : 0;
}

void ItemDetailsPresenter::ensureRelatedTitlesLoaded(const QString &imdbId) {
  if (m_catalogue) {
    m_catalogue->loadCachedRelatedTitles(imdbId);
  }
}

bool ItemDetailsPresenter::listFetchPending() const {
  return m_client && m_client->listFetchPending();
}

quint64 ItemDetailsPresenter::airingAnilistIdFor(const QString &imdbId) const {
  return m_client ? m_client->airingAnilistIdFor(imdbId) : 0;
}

void ItemDetailsPresenter::requestMissingWatchOrder(const QString &imdbId) {
  const MediaItem *item = m_model ? m_model->showById(imdbId) : nullptr;
  if (!m_client || !item || !item->tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive) ||
      (!item->isTV() && !item->isMovie()) || m_watchOrderFetchRequested.contains(imdbId) ||
      m_client->listFetchPending() || !m_client->cachedWatchOrder(imdbId).isEmpty() ||
      !m_client->mainWatchlistIdFor(imdbId).isEmpty()) {
    return;
  }
  m_watchOrderFetchRequested.insert(imdbId);
  m_client->fetchWatchOrder(item->title, item->id, false, {});
}

void ItemDetailsPresenter::ensureSynopsisFor(const MediaItem &item) {
  if (!m_client || !(item.isMovie() || item.isTV())) {
    return;
  }
  if (item.isMovie()) {
    m_client->ensureMovieSynopsis(item.id);
  } else {
    m_client->ensureSynopsis(item.id);
  }
}

QPixmap ItemDetailsPresenter::cachedPoster(const QString &imdbId) const {
  return m_catalogue ? m_catalogue->cachedPoster(imdbId) : QPixmap();
}

void ItemDetailsPresenter::ensurePosterFor(const MediaItem &item) {
  if (m_catalogue) {
    m_catalogue->ensurePosterFor(item);
  }
}

void ItemDetailsPresenter::fetchAnimeAiring(
    const QString &title, quint64 anilistId,
    std::function<void(bool success, const AniListAiringSchedule &schedule)> callback) {
  if (!m_client) {
    return;
  }
  m_client->fetchAnimeAiring(title, anilistId, std::move(callback));
}

void ItemDetailsPresenter::updateNotes(const QString &imdbId, const QString &notes) {
  if (m_actions) {
    m_actions->updateNotes(imdbId, notes);
  }
}

void ItemDetailsPresenter::updateTitle(const QString &imdbId, const QString &title) {
  if (m_actions) {
    m_actions->updateTitle(imdbId, title);
  }
}

void ItemDetailsPresenter::updateTags(const QString &imdbId, const QStringList &tags) {
  if (m_actions) {
    m_actions->updateTags(imdbId, tags);
  }
}

void ItemDetailsPresenter::setItemType(const QString &imdbId, const QString &type) {
  if (m_actions) {
    m_actions->setItemType(imdbId, type);
  }
}

QList<PlaylistEntry> ItemDetailsPresenter::cachedPlaylists() const {
  return m_client ? m_client->cachedPlaylists() : QList<PlaylistEntry>();
}

void ItemDetailsPresenter::fetchPlaylists() {
  if (m_client) {
    m_client->fetchPlaylists();
  }
}

void ItemDetailsPresenter::setPlaylistMembership(
    const QString &name, const QStringList &ids, bool present,
    std::function<void(bool success, const QString &error)> completion) {
  if (m_client) {
    m_client->setPlaylistMembership(name, ids, present, std::move(completion));
  }
}

void ItemDetailsPresenter::createPlaylist(
    const QString &name, std::function<void(bool success, const QString &error)> completion) {
  if (m_client) {
    m_client->createPlaylist(name, std::move(completion));
  }
}

void ItemDetailsPresenter::deletePlaylist(
    const QString &name, std::function<void(bool success, const QString &error)> completion) {
  if (m_client) {
    m_client->deletePlaylist(name, std::move(completion));
  }
}
