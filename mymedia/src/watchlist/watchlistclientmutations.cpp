#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistclientinternal.h"
#include "watchlist/watchlistapicall.h"
#include "watchlist/watchlistmodels.h"

#include "OAIPatchItemInput.h"

#include <common-qt/prelude.h>

using OpenAPI::OAIDefaultApi;
using OpenAPI::OAIHttpRequestWorker;
using namespace WatchlistClientInternal;

namespace {

/// The progress pair as the item-shaped delta the cache takes. A completion
/// date is what marks an item watched, so "not completed" is written as null
/// and so is a missing position.
QJsonObject progressFields(std::optional<quint32> progress, bool completed) {
  QJsonObject fields;
  fields.insert(QStringLiteral("progress"),
                progress.has_value() ? QJsonValue(static_cast<qint64>(progress.value()))
                                     : QJsonValue(QJsonValue::Null));
  fields.insert(QStringLiteral("completed_at"),
                completed ? QJsonValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODate))
                          : QJsonValue(QJsonValue::Null));
  return fields;
}

/// Undoing a progress mark also drops the season the premiere was pinned to, so
/// the delta has to say so or the cached row keeps the old pin.
QJsonObject clearedProgressFields() {
  return QJsonObject{{QStringLiteral("progress"), QJsonValue(QJsonValue::Null)},
                     {QStringLiteral("completed_at"), QJsonValue(QJsonValue::Null)},
                     {QStringLiteral("premiere_started_season"), QJsonValue(QJsonValue::Null)},
                     {QStringLiteral("premiere_started_date"), QString()}};
}

}

void WatchlistClient::addShow(const QString &imdbId, const QString &title,
                              std::optional<quint32> currentSeason, bool isMovie, bool watched,
                              const QString &notes, const QStringList &tags, bool isBacklog,
                              bool isIgnored, const QString &type, const QString &creator,
                              const QDateTime &watchedAt,
                              std::function<void(bool success, bool offline)> completion) {
  MediaItem item;
  item.id = imdbId.trimmed();
  item.type = type.isEmpty() ? (isMovie ? QStringLiteral("movie") : QStringLiteral("tv")) : type;
  item.title = title.trimmed();
  item.creator = creator;
  item.addedAt = QDateTime::currentDateTime().toUTC();
  item.notes = notes.trimmed();
  item.tags = normalizeTags(tags);
  item.isBacklog = isBacklog;
  item.isIgnored = isIgnored;
  if (item.isTV() || item.isMovie()) {
    item.unitName = QStringLiteral("Season");
  } else if (item.isManga()) {
    item.unitName = QStringLiteral("Chapter");
  } else if (item.isNovel()) {
    item.unitName = QStringLiteral("Volume");
  } else if (item.isBook()) {
    item.unitName = QStringLiteral("Page");
  }
  if (currentSeason.has_value()) {
    item.progress = currentSeason;
  }
  if (watched) {
    QDateTime completedAt = initialWatchedAt(item, watchedAt);
    if (const MediaItem *cached = findCachedShow(item.id)) {
      completedAt = initialWatchedAt(*cached, completedAt);
    }
    item.completedAt = completedAt;
  }
  addItem(item, [completion](bool success, bool offline, const QString &) {
    if (completion) {
      completion(success, offline);
    }
  });
}

void WatchlistClient::addItem(
    MediaItem item,
    std::function<void(bool success, bool offline, const QString &error)> completion) {
  if (item.id.trimmed().isEmpty() || item.title.trimmed().isEmpty()) {
    if (completion) {
      completion(false, false, QStringLiteral("An item id and title are required"));
    }
    return;
  }
  item.id = item.id.trimmed();
  item.title = item.title.trimmed();
  if (item.type.isEmpty()) {
    item.type = QStringLiteral("tv");
  }
  if (item.addedAt.isNull() || !item.addedAt.isValid()) {
    item.addedAt = QDateTime::currentDateTime().toUTC();
  }
  const QString cleanId = item.id;
  item.tags = normalizeTags(item.tags);
  // A create is an upsert of the whole item, so the item's own JSON is both the
  // body a replay sends and the row the list shows until the daemon answers.
  const QJsonObject fields = item.toJsonObject();
  std::optional<MediaItem> previous;
  if (const MediaItem *cached = findCachedShow(cleanId)) {
    previous = *cached;
  }
  m_createQueueingIds.insert(cleanId.toLower());
  applyOptimisticAdd(item);

  Mutation mutation;
  mutation.refresh = RefreshPolicy::Always;
  mutation.rejectedRollback = [this, cleanId]() {
    m_cachedShows.removeIf([&cleanId](const MediaItem &show) {
      return show.id.compare(cleanId, Qt::CaseInsensitive) == 0;
    });
    saveCachedShows();
  };
  mutation.completion = [this, cleanId, completion](MutationOutcome outcome,
                                                    const ApiCallResult &result) {
    m_serverOnline = result.httpStatus > 0;
    if (outcome == MutationOutcome::Rejected) {
      // Nothing was created: the rollback dropped the optimistic row, so the
      // caller can keep the input it typed.
      const ApiErrorInfo error =
          WatchlistGateway::describeFailure(QStringLiteral("createItem"), result);
      emit itemAddCompleted(cleanId, false, false, error.message);
      emit requestFailed(error);
      if (completion) {
        completion(false, false, error.message);
      }
      return;
    }
    // Offline counts as accepted: the entry is durable and replays on its own.
    const bool offline = outcome == MutationOutcome::Offline;
    emit itemAddCompleted(cleanId, true, offline, QString());
    if (completion) {
      completion(true, offline, QString());
    }
  };
  const WatchlistCache::PendingItemEdit edit =
      newPendingItemEdit(WatchlistCache::PendingItemOp::Create, cleanId, fields);
  const bool queued = queueItemEdit(edit, mutation);
  m_createQueueingIds.remove(cleanId.toLower());
  if (!queued) {
    // Without a durable entry nothing would ever reach the daemon, so undo the
    // paint: the row the add replaced, or the row the add inserted.
    if (previous.has_value()) {
      updateCachedShow(*previous);
    } else {
      mutation.rejectedRollback();
    }
    emit showsLoaded(m_cachedShows);
    if (completion) {
      completion(false, false, QStringLiteral("The add could not be saved for retry"));
    }
  }
}

void WatchlistClient::applyOptimisticAdd(const MediaItem &item) {
  MediaItem added = item;
  added.isDeleted = false;
  if (const MediaItem *existing = findCachedShow(item.id)) {
    // A title added again keeps the date it first entered the list, and the
    // media path the daemon resolved from the folders.
    if (existing->addedAt.isValid()) {
      added.addedAt = existing->addedAt;
    }
    if (added.localPath.isEmpty()) {
      added.localPath = existing->localPath;
    }
  }
  updateCachedShow(added);
  QSet<QString> diskIgnored = cachedIgnoredIds();
  const QString key = added.id.toLower();
  if (added.isIgnored) {
    diskIgnored.insert(key);
  } else {
    diskIgnored.remove(key);
  }
  // Repaints the list as a side effect, so the row shows before the answer.
  setIgnoredIds(diskIgnored);
}

void WatchlistClient::deleteShow(const QString &imdbId,
                                 std::function<void(MutationOutcome)> completion) {
  const QString cleanId = imdbId.trimmed();
  if (cleanId.isEmpty()) {
    if (completion) {
      completion(MutationOutcome::Rejected);
    }
    return;
  }
  Mutation mutation;
  mutation.cachedFallback = [](MediaItem &show) { show.isDeleted = true; };
  mutation.repaintCachedValue = true;
  mutation.completion = [completion](MutationOutcome outcome, const ApiCallResult &) {
    if (completion) {
      completion(outcome);
    }
  };
  // Without a durable entry the row is left untouched, so the caller has to be
  // told: it is waiting on this outcome to settle its own pending state.
  if (!queueItemEdit(newPendingItemEdit(WatchlistCache::PendingItemOp::Delete, cleanId,
                                        QJsonObject{{QStringLiteral("is_deleted"), true}}),
                     mutation) &&
      completion) {
    completion(MutationOutcome::Rejected);
  }
}

void WatchlistClient::restoreShow(const QString &imdbId,
                                  std::function<void(MutationOutcome)> completion) {
  const QString cleanId = imdbId.trimmed();
  if (cleanId.isEmpty()) {
    if (completion) {
      completion(MutationOutcome::Rejected);
    }
    return;
  }
  Mutation mutation;
  mutation.cachedFallback = [](MediaItem &show) { show.isDeleted = false; };
  mutation.repaintCachedValue = true;
  mutation.completion = [completion](MutationOutcome outcome, const ApiCallResult &) {
    if (completion) {
      completion(outcome);
    }
  };
  if (!queueItemEdit(newPendingItemEdit(WatchlistCache::PendingItemOp::Restore, cleanId,
                                        QJsonObject{{QStringLiteral("is_deleted"), false}}),
                     mutation) &&
      completion) {
    completion(MutationOutcome::Rejected);
  }
}

void WatchlistClient::markWatched(const QString &imdbId, std::optional<quint32> season,
                                  bool completed) {
  const QString cleanId = imdbId.trimmed();
  if (cleanId.isEmpty()) {
    return;
  }
  Mutation mutation;
  mutation.cachedFallback = [season, completed](MediaItem &show) {
    show.completedAt = completed ? QDateTime::currentDateTime().toUTC() : QDateTime();
    if (season.has_value()) {
      show.progress = season.value();
    }
  };
  mutation.fallbackIncludesTrashed = false;
  mutation.repaintCachedValue = true;
  mutation.refresh = RefreshPolicy::Always;
  queueItemEdit(newPendingItemEdit(WatchlistCache::PendingItemOp::Progress, cleanId,
                                   progressFields(season, completed)),
                mutation);
}

void WatchlistClient::postProgress(const QString &id, std::optional<quint32> progress,
                                   bool completed) {
  const QString cleanId = id.trimmed();
  if (cleanId.isEmpty()) {
    return;
  }
  // A scrub is an absolute position, so it survives as one queued command; a
  // later scrub of the same item queues behind it and wins on replay.
  Mutation mutation;
  mutation.cachedFallback = [progress, completed](MediaItem &show) {
    if (progress.has_value()) {
      show.progress = progress.value() > 0 ? progress : std::nullopt;
    }
    show.completedAt = completed ? QDateTime::currentDateTimeUtc() : QDateTime();
  };
  mutation.fallbackIncludesTrashed = false;
  mutation.repaintCachedValue = true;
  mutation.refresh = RefreshPolicy::Always;
  queueItemEdit(
      newPendingItemEdit(WatchlistCache::PendingItemOp::Progress, cleanId,
                         progressFields(progress, completed)),
      mutation);
}

void WatchlistClient::setItemProgress(const MediaItem &item, quint32 progress) {
  const quint32 total = item.totalUnits.value_or(0);
  postProgress(item.id, progress, total > 0 && progress >= total);
}

void WatchlistClient::setItemCompleted(const MediaItem &item, bool completed) {
  if (completed) {
    markWatched(item.id, std::nullopt);
    return;
  }
  const quint32 total = item.totalUnits.value_or(0);
  std::optional<quint32> progress = item.progress;
  if (total > 0 && item.progress.value_or(0) >= total) {
    progress = total > 1 ? total - 1 : 0;
  }
  postProgress(item.id, progress, false);
}

void WatchlistClient::setItemStatus(const QString &id, const QString &status) {
  const QString normalizedStatus = status.trimmed();
  OpenAPI::OAIPatchItemInput fields;
  fields.setStatus(normalizedStatus);
  patchItem(id, fields, [normalizedStatus](MediaItem &show) { show.status = normalizedStatus; },
            RefreshPolicy::Never, true);
}

void WatchlistClient::setWatchedSeason(const QString &imdbId, std::optional<quint32> season,
                                       std::optional<quint32> totalUnits) {
  const auto resetSeason = [](MediaItem &show) {
    show.progress = std::nullopt;
    show.completedAt = QDateTime();
    show.premiereStartedSeason = std::nullopt;
    show.premiereStartedDate.clear();
  };

  if (season.has_value() && season.value() > 0) {
    // A season is a position, not a completion mark: only the last known
    // season completes the show. Sending completed=true for an earlier season
    // made the server jump progress to the total and the UI say "up to date".
    if (!totalUnits.has_value()) {
      if (const MediaItem *cached = findCachedShow(imdbId)) {
        totalUnits = cached->totalUnits;
      }
    }
    const bool completed =
        totalUnits.has_value() && totalUnits.value() > 0 && season.value() >= totalUnits.value();
    if (!m_serverOnline) {
      applyToCachedShow(
          imdbId,
          [season, completed](MediaItem &show) {
            show.progress = season.value();
            show.completedAt = completed ? QDateTime::currentDateTime().toUTC() : QDateTime();
            show.premiereStartedSeason = std::nullopt;
            show.premiereStartedDate.clear();
          },
          false);
    }
    markWatched(imdbId, season.value(), completed);
    return;
  }

  if (!m_serverOnline) {
    applyToCachedShow(imdbId, resetSeason, false);
  }
  const QString cleanId = imdbId.trimmed().toLower();
  Mutation mutation;
  mutation.cachedFallback = resetSeason;
  mutation.fallbackIncludesTrashed = false;
  mutation.repaintCachedValue = true;
  mutation.refresh = RefreshPolicy::Always;
  queueItemEdit(newPendingItemEdit(WatchlistCache::PendingItemOp::ClearProgress, cleanId,
                                   clearedProgressFields()),
                mutation);
}

void WatchlistClient::toggleMovieWatched(const QString &imdbId) {
  const MediaItem *cached = findCachedShow(imdbId);
  const bool currentlyWatched = cached && cached->completedAt.isValid();
  if (!currentlyWatched) {
    markWatched(imdbId, std::nullopt);
  } else {
    setWatchedSeason(imdbId, std::nullopt);
  }
}

void WatchlistClient::patchItem(const QString &imdbId, const OpenAPI::OAIPatchItemInput &fields,
                                const ItemMutator &applyLocal, RefreshPolicy refresh,
                                bool applyNow) {
  const QString cleanId = imdbId.trimmed();
  const QJsonObject patch = fields.asJsonObject();
  const QString trackedId = cleanId.toLower();
  if (patch.isEmpty() || trackedId.isEmpty()) {
    return;
  }
  Mutation mutation;
  mutation.cachedFallback = applyLocal;
  mutation.fallbackIncludesTrashed = false;
  mutation.applyCachedNow = applyNow;
  mutation.refresh = refresh;
  mutation.suppressRefreshOnOffline = true;
  mutation.suppressRefreshOnOperationIdReuse = true;
  queueItemEdit(newPendingItemEdit(WatchlistCache::PendingItemOp::Patch, trackedId, patch), mutation);
}

void WatchlistClient::updateNotes(const QString &imdbId, const QString &notes) {
  OpenAPI::OAIPatchItemInput fields;
  fields.setNotes(notes);
  patchItem(imdbId, fields, [notes](MediaItem &show) { show.notes = notes; },
            RefreshPolicy::Never, true);
}

void WatchlistClient::updateTitle(const QString &imdbId, const QString &title) {
  const QString normalizedTitle = title.trimmed();
  if (normalizedTitle.isEmpty()) {
    return;
  }

  const MediaItem *existing = findCachedShow(imdbId);
  if (!existing || existing->title == normalizedTitle) {
    return;
  }

  OpenAPI::OAIPatchItemInput fields;
  fields.setTitle(normalizedTitle);
  patchItem(imdbId.trimmed().toLower(), fields,
            [normalizedTitle](MediaItem &show) { show.title = normalizedTitle; },
            RefreshPolicy::Never, true);
  emit showsLoaded(m_cachedShows);
}

void WatchlistClient::updateTags(const QString &imdbId, const QStringList &tags) {
  const QStringList normalizedTags = normalizeTags(tags);
  OpenAPI::OAIPatchItemInput fields;
  fields.setTags(normalizedTags);
  patchItem(imdbId, fields,
            [normalizedTags](MediaItem &show) { show.tags = normalizedTags; },
            RefreshPolicy::Always, false);
}

void WatchlistClient::fullyIgnoreShow(const QString &imdbId) {
  const QString cleanId = imdbId.trimmed().toLower();
  if (cleanId.isEmpty()) {
    return;
  }

  // A queued create or edit for the id would replay after the purge and bring
  // the row back; the destructive request supersedes them.
  dropPendingItemEditsFor(cleanId);
  m_cachedShows.removeIf([&](const MediaItem &s) { return s.id.toLower() == cleanId; });
  m_cachedIgnoredIds.insert(cleanId);
  saveCachedShows();
  emit showsLoaded(m_cachedShows);

  Mutation mutation;
  mutation.send = sendVia(this, m_gateway, QStringLiteral("fullyIgnoreItem"),
                          &OAIDefaultApi::fullyIgnoreItemSignalFull,
                          &OAIDefaultApi::fullyIgnoreItemSignalErrorFull,
                          [cleanId](OAIDefaultApi *api) { api->fullyIgnoreItem(cleanId); });
  mutation.refresh = RefreshPolicy::Always;
  mutateItem(cleanId, mutation);
}

void WatchlistClient::permanentlyDeleteShow(const QString &imdbId,
                                            std::function<void(MutationOutcome)> completion) {
  const QString cleanId = imdbId.trimmed().toLower();
  if (cleanId.isEmpty()) {
    if (completion) {
      completion(MutationOutcome::Rejected);
    }
    return;
  }

  // The purge is the part that matters: it removes the title from both the
  // active list and the trash. Dropping the local copy first keeps the list
  // responsive while the two requests settle.
  //
  // Queued commands for this id go too: a replayed create would bring back the
  // row the user just erased.
  dropPendingItemEditsFor(cleanId);
  m_cachedShows.removeIf([&](const MediaItem &s) { return s.id.toLower() == cleanId; });
  m_cachedIgnoredIds.remove(cleanId);
  saveCachedShows();
  emit showsLoaded(m_cachedShows);

  Mutation purge;
  purge.send = sendVia(this, m_gateway, QStringLiteral("fullyIgnoreItem"),
                       &OAIDefaultApi::fullyIgnoreItemSignalFull,
                       &OAIDefaultApi::fullyIgnoreItemSignalErrorFull,
                       [cleanId](OAIDefaultApi *api) { api->fullyIgnoreItem(cleanId); });
  purge.refresh = RefreshPolicy::Never;
  purge.repaintCachedValue = true;
  purge.completion = [this, cleanId, completion](MutationOutcome outcome, const ApiCallResult &) {
    if (outcome != MutationOutcome::Applied) {
      if (completion) {
        completion(outcome);
      }
      return;
    }
    // Fully ignoring leaves a tombstone that filters the id out of the
    // ignored list. Remove it too, so adding the title again creates a new
    // entry instead of reviving the one that was deleted.
    Mutation clearIgnored;
    clearIgnored.send = sendVia(this, m_gateway, QStringLiteral("removeIgnored"),
                                &OAIDefaultApi::removeIgnoredSignalFull,
                                &OAIDefaultApi::removeIgnoredSignalErrorFull,
                                [cleanId](OAIDefaultApi *api) { api->removeIgnored(cleanId); });
    clearIgnored.refresh = RefreshPolicy::Always;
    clearIgnored.completion = [completion](MutationOutcome, const ApiCallResult &) {
      if (completion) {
        // The purge already did the destructive part; a failed tombstone
        // cleanup must not look like the title survived. Re-adding clears the
        // tombstone anyway.
        completion(MutationOutcome::Applied);
      }
    };
    mutateItem(cleanId, clearIgnored);
  };
  mutateItem(cleanId, purge);
}

void WatchlistClient::setIgnored(const QString &imdbId, bool ignored) {
  const QString cleanId = imdbId.trimmed().toLower();
  if (cleanId.isEmpty()) {
    return;
  }

  // Deliberately not queued in the item outbox. The toggle is not one field on
  // one item: the daemon keeps a separate ignored list, read through its own
  // endpoint, so a durable toggle would also have to be overlaid by
  // fetchIgnoredIds() and by setIgnoredIds(), and an offline toggle would still
  // be undone by the first ignored-list read after a restart. One more store to
  // reconcile for a filter (not content) is not worth two more overlay points;
  // the toggle simply reverts with the daemon's answer.
  if (ignored) {
    m_cachedIgnoredIds.insert(cleanId);
  } else {
    m_cachedIgnoredIds.remove(cleanId);
  }
  applyToCachedShow(cleanId, [ignored](MediaItem &show) { show.isIgnored = ignored; });
  saveCachedShows();
  // Optimistic UI update: the list must reflect the toggle immediately, even
  // while the request is in flight or the backend is unreachable.
  emit showsLoaded(m_cachedShows);

  Mutation mutation;
  if (ignored) {
    mutation.send =
        sendVia(this, m_gateway, QStringLiteral("addIgnored"), &OAIDefaultApi::addIgnoredSignalFull,
                &OAIDefaultApi::addIgnoredSignalErrorFull,
                [cleanId](OAIDefaultApi *api) { api->addIgnored(cleanId); });
  } else {
    mutation.send = sendVia(this, m_gateway, QStringLiteral("removeIgnored"),
                            &OAIDefaultApi::removeIgnoredSignalFull,
                            &OAIDefaultApi::removeIgnoredSignalErrorFull,
                            [cleanId](OAIDefaultApi *api) { api->removeIgnored(cleanId); });
  }
  mutation.cachedFallback = [ignored](MediaItem &show) { show.isIgnored = ignored; };
  mutation.fallbackIncludesTrashed = false;
  // The old failure path re-applied the toggle to the cached ignored set, which
  // after the optimistic update was a no-op: a refused 4xx left the ignored flag
  // switched on (and written to the cache) until the reconciling fetch landed.
  mutation.rejectedRollback = [this, cleanId, ignored]() {
    if (ignored) {
      m_cachedIgnoredIds.remove(cleanId);
    } else {
      m_cachedIgnoredIds.insert(cleanId);
    }
    applyToCachedShow(cleanId, [ignored](MediaItem &show) { show.isIgnored = !ignored; });
    saveCachedShows();
  };
  mutation.refresh = RefreshPolicy::Always;
  mutateItem(cleanId, mutation);
}

void WatchlistClient::setItemType(const QString &imdbId, const QString &type) {
  const QString cleanType = type.trimmed().toLower();
  if (cleanType != QStringLiteral("movie") && cleanType != QStringLiteral("tv")) {
    return;
  }
  const QString cleanId = imdbId.trimmed().toLower();
  if (cleanId.isEmpty()) {
    return;
  }
  // The synopsis came from the old medium's provider (TVMaze for a series,
  // OMDb for a film); the corrected medium must be allowed to ask again.
  m_attemptedSynopsisIds.remove(cleanId);
  OpenAPI::OAIPatchItemInput fields;
  fields.setType(cleanType);
  patchItem(
      cleanId, fields,
      [cleanType](MediaItem &show) {
        show.type = cleanType;
        // The daemon drops these with the override; the cached copy is what the
        // details panel paints until the reconciling fetch lands.
        if (cleanType == QStringLiteral("movie")) {
          show.synopsis.clear();
          show.status.clear();
          show.totalUnits.reset();
          show.progress.reset();
        }
      },
      RefreshPolicy::Always, true);
}

void WatchlistClient::setTrackNextSeason(const QString &imdbId, bool track) {
  OpenAPI::OAIPatchItemInput fields;
  fields.setTrackNextSeason(track);
  patchItem(imdbId, fields, [track](MediaItem &show) { show.trackNextSeason = track; },
            RefreshPolicy::Never, true);
}

// These only change this host's view of an item: no reconciling fetch is
// needed, but the rows that show collections or status flags must repaint.
void WatchlistClient::patchLocalItem(const QString &imdbId, OpenAPI::OAIPatchItemInput fields,
                                     const ItemMutator &applyLocal) {
  patchItem(imdbId, fields, applyLocal, RefreshPolicy::Never, true);
  // Only repaint for an item the list already holds: a just-created item is
  // missing from the cache until the create reply lands, and emitting the cache
  // as the whole list would drop the new row for a moment.
  if (findCachedShow(imdbId)) {
    emit showsLoaded(m_cachedShows);
  }
}

void WatchlistClient::setItemCollection(const QString &imdbId, const QString &collection) {
  OpenAPI::OAIPatchItemInput fields;
  fields.setCollection(collection);
  patchLocalItem(imdbId, fields, [collection](MediaItem &show) { show.collection = collection; });
}

void WatchlistClient::setItemPosterStatus(const QString &imdbId, const QString &posterStatus) {
  OpenAPI::OAIPatchItemInput fields;
  fields.setPosterStatus(posterStatus);
  patchLocalItem(imdbId, fields,
                 [posterStatus](MediaItem &show) { show.posterStatus = posterStatus; });
}

void WatchlistClient::setItemKindleIgnored(const QString &imdbId, bool ignored) {
  OpenAPI::OAIPatchItemInput fields;
  fields.setKindleIgnored(ignored);
  patchLocalItem(imdbId, fields, [ignored](MediaItem &show) { show.kindleIgnored = ignored; });
}

void WatchlistClient::setBacklog(const QString &imdbId, bool backlog) {
  const QString cleanId = imdbId.trimmed();
  if (cleanId.isEmpty()) {
    return;
  }
  Mutation mutation;
  mutation.cachedFallback = [backlog](MediaItem &show) { show.isBacklog = backlog; };
  mutation.fallbackIncludesTrashed = false;
  mutation.repaintCachedValue = true;
  mutation.refresh = RefreshPolicy::Always;
  queueItemEdit(newPendingItemEdit(WatchlistCache::PendingItemOp::Backlog, cleanId,
                                   QJsonObject{{QStringLiteral("is_backlog"), backlog}}),
                mutation);
}
