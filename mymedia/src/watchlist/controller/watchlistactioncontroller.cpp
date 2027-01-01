#include "api/watchlistclient.h"
#include "watchlist/controller/watchlistactioncontroller.h"

#include "watchlist/model/watchlistmodel.h"

#include <utility>

WatchlistActionController::WatchlistActionController(WatchlistModel *model,
                                                     WatchlistClient *client, QObject *parent)
    : QObject(parent), m_model(model), m_client(client) {}

void WatchlistActionController::setWatchedSeason(const QString &itemId,
                                                 std::optional<quint32> season,
                                                 std::optional<quint32> totalUnits) {
  if (m_client) {
    m_client->setWatchedSeason(itemId, season, totalUnits);
  }
}

void WatchlistActionController::toggleMovieWatched(const QString &itemId) {
  if (m_client) {
    m_client->toggleMovieWatched(itemId);
  }
}

void WatchlistActionController::setCompleted(const MediaItem &item, bool completed) {
  if (!m_model || !m_client) {
    return;
  }
  std::optional<quint32> newProgress = item.progress;
  const quint32 total = item.totalUnits.value_or(0);
  if (!completed && total > 0 && item.progress.value_or(0) >= total) {
    newProgress = total > 1 ? total - 1 : 0;
  }
  m_model->setProgress(item.id, newProgress, completed);
  m_client->setItemCompleted(item, completed);
  if (item.isGame() && completed) {
    m_model->setStatus(item.id, QString());
    m_client->setItemStatus(item.id, QString());
  }
}

void WatchlistActionController::setProgress(const MediaItem &item, quint32 progress) {
  if (!m_model || !m_client) {
    return;
  }
  const quint32 total = item.totalUnits.value_or(0);
  const bool completed = total > 0 && progress >= total;
  m_model->setProgress(item.id, progress, completed);
  m_client->setItemProgress(item, progress);
}

void WatchlistActionController::setStatus(const QString &itemId, const QString &status) {
  if (!m_model || !m_client) {
    return;
  }
  m_model->setStatus(itemId, status);
  m_client->setItemStatus(itemId, status);
}

void WatchlistActionController::setBacklog(const QString &itemId, bool backlog) {
  if (!m_model || !m_client) {
    return;
  }
  m_model->setBacklog(itemId, backlog);
  m_client->setBacklog(itemId, backlog);
}

void WatchlistActionController::setTrackNextSeason(const QString &itemId, bool track) {
  if (!m_model || !m_client) {
    return;
  }
  m_model->setTrackNextSeason(itemId, track);
  m_client->setTrackNextSeason(itemId, track);
}

void WatchlistActionController::setIgnored(const QString &itemId, bool ignored) {
  if (!m_model || !m_client) {
    return;
  }
  m_model->setIgnored(itemId, ignored);
  m_client->setIgnored(itemId, ignored);
}

void WatchlistActionController::updateNotes(const QString &itemId, const QString &notes) {
  if (!m_model || !m_client || itemId.isEmpty()) {
    return;
  }
  const MediaItem *show = m_model->showById(itemId);
  if (!show || show->isDeleted || show->notes == notes) {
    return;
  }
  m_model->updateNotes(itemId, notes);
  m_client->updateNotes(itemId, notes);
}

void WatchlistActionController::updateTitle(const QString &itemId, const QString &title) {
  if (!m_client || !m_model || itemId.isEmpty() || title.isEmpty()) {
    return;
  }
  const MediaItem *show = m_model->showById(itemId);
  if (!show || show->isDeleted) {
    return;
  }
  m_client->updateTitle(itemId, title);
}

void WatchlistActionController::updateTags(const QString &itemId, const QStringList &tags) {
  if (!m_model || !m_client || itemId.isEmpty()) {
    return;
  }
  const MediaItem *show = m_model->showById(itemId);
  if (!show || show->isDeleted) {
    return;
  }
  const QStringList normalized = normalizeTags(tags);
  if (show->tags == normalized) {
    return;
  }
  // Update the model optimistically before the patch settles: the details
  // editor already shows the new chip, and a stale model snapshot must never
  // make it remove and re-add the tag while the request is in flight.
  m_model->updateTags(itemId, normalized);
  m_client->updateTags(itemId, normalized);
}

void WatchlistActionController::setItemType(const QString &itemId, const QString &type) {
  if (!m_client || itemId.isEmpty()) {
    return;
  }
  m_client->setItemType(itemId, type);
}

void WatchlistActionController::fullyIgnore(const QString &itemId) {
  if (m_client) {
    m_client->fullyIgnoreShow(itemId);
  }
}

void WatchlistActionController::deleteShow(
    const QString &itemId, std::function<void(MutationOutcome)> completion) {
  if (!m_client) {
    return;
  }
  m_client->deleteShow(itemId, std::move(completion));
}

void WatchlistActionController::restoreShow(
    const QString &itemId, std::function<void(MutationOutcome)> completion) {
  if (!m_client) {
    return;
  }
  m_client->restoreShow(itemId, std::move(completion));
}

void WatchlistActionController::permanentlyDeleteShow(
    const QString &itemId, std::function<void(MutationOutcome)> completion) {
  if (!m_client) {
    return;
  }
  m_client->permanentlyDeleteShow(itemId, std::move(completion));
}

void WatchlistActionController::refreshShows() {
  if (m_client) {
    m_client->fetchShows();
  }
}
