// The durable item outbox.
//
// Queued mutations are saved before the first request. The cache overlays
// these edits while they are pending, and replay uses the same saved payload.
#include "watchlist/watchlistclient.h"

#include "watchlist/watchlistclientinternal.h"
#include "watchlist/watchlistmodels.h"

#include "OAICreateItemInput.h"
#include "OAIPatchItemInput.h"
#include "OAISetBacklogInput.h"
#include "OAISetProgressInput.h"

#include <common-qt/prelude.h>

#include <algorithm>
#include <QUuid>

using OpenAPI::OAIDefaultApi;
using namespace WatchlistClientInternal;

void WatchlistClient::loadPendingItemEdits() {
  if (!m_pendingItemEditStore) {
    return;
  }
  const WatchlistCache::PendingItemEditsLoad loaded =
      WatchlistCache::loadPendingItemEdits(QString(), *m_pendingItemEditStore);
  m_pendingItemEdits = loaded.operations;
  m_pendingItemEditsValid = loaded.valid;
  if (!m_pendingItemEditsValid) {
    // The file stays as it is: it may hold entries this version cannot read, and
    // writing over it would discard the user's only copy.
    qWarning() << "WatchlistClient: pending item edit outbox is malformed; preserving it";
  }
}

bool WatchlistClient::persistPendingItemEdits(
    const QList<WatchlistCache::PendingItemEdit> &edits) const {
  return m_pendingItemEditStore &&
         WatchlistCache::savePendingItemEdits(edits, QString(), *m_pendingItemEditStore);
}

WatchlistCache::PendingItemEdit WatchlistClient::newPendingItemEdit(
    WatchlistCache::PendingItemOp op, const QString &itemId, const QJsonObject &fields) const {
  WatchlistCache::PendingItemEdit edit;
  edit.operationId = QUuid::createUuid().toString(QUuid::WithoutBraces);
  // The id keeps its case: it is the request path a replay sends, and the cache
  // comparisons already ignore case.
  edit.itemId = itemId.trimmed();
  edit.destination = m_gateway.baseUrl().toString();
  edit.fields = fields;
  edit.op = op;
  return edit;
}

bool WatchlistClient::queueItemEdit(const WatchlistCache::PendingItemEdit &edit,
                                    const Mutation &mutation) {
  if (!rememberPendingItemEdit(edit)) {
    return false;
  }
  m_pendingItemEditMutations.insert(edit.operationId, mutation);
  // The cached row takes the value here, once: the command is durable, so the
  // user sees what they asked for whether the daemon answers now or after a
  // restart, and a replay runs for an entry the cache already reflects.
  if ((mutation.applyCachedNow || mutation.repaintCachedValue) && mutation.cachedFallback) {
    applyToCachedShow(edit.itemId, mutation.cachedFallback, mutation.fallbackIncludesTrashed);
  }
  if (mutation.repaintCachedValue) {
    emit showsLoaded(m_cachedShows);
  }
  // An earlier command for this item might be waiting for the daemon to
  // recover. New edits stay behind it without triggering retries.
  const auto *next = nextPendingItemEdit(edit.itemId);
  if (next && next->operationId == edit.operationId) {
    sendPendingItemEdit(edit);
  }
  return true;
}

bool WatchlistClient::hasPendingCreateFor(const QString &itemId) const {
  const QString cleanId = itemId.trimmed();
  if (m_createQueueingIds.contains(cleanId.toLower())) {
    return true;
  }
  const QString destination = m_gateway.baseUrl().toString();
  return std::any_of(m_pendingItemEdits.cbegin(), m_pendingItemEdits.cend(),
                     [&cleanId, &destination](const WatchlistCache::PendingItemEdit &edit) {
                       return edit.op == WatchlistCache::PendingItemOp::Create &&
                              edit.destination == destination &&
                              edit.itemId.compare(cleanId, Qt::CaseInsensitive) == 0;
                     });
}

std::function<void(std::function<void(const ApiCallResult &)>)>
WatchlistClient::itemEditSender(const WatchlistCache::PendingItemEdit &edit) {
  const QString id = edit.itemId;
  const QJsonObject fields = edit.fields;
  switch (edit.op) {
  case WatchlistCache::PendingItemOp::Patch: {
    OpenAPI::OAIPatchItemInput input;
    input.fromJson(QString::fromUtf8(QJsonDocument(fields).toJson(QJsonDocument::Compact)));
    // A create and a patch queued for one item stay in order, but a patch may
    // also be the only copy of a note: the id makes the retry recognizable.
    input.setOperationId(edit.operationId);
    return sendVia(this, m_gateway, QStringLiteral("patchItem"),
                   &OAIDefaultApi::patchItemSignalFull, &OAIDefaultApi::patchItemSignalErrorFull,
                   [id, input](OAIDefaultApi *api) { api->patchItem(id, input); });
  }
  case WatchlistCache::PendingItemOp::Progress: {
    // A watch position and its completion date move together, so the date is
    // also what says whether the item is completed.
    const QJsonValue completedAt = fields.value(QStringLiteral("completed_at"));
    OpenAPI::OAISetProgressInput input;
    if (const QJsonValue progress = fields.value(QStringLiteral("progress")); !progress.isNull()) {
      input.setProgress(static_cast<qint64>(progress.toInt()));
    }
    input.setCompleted(completedAt.isString());
    if (completedAt.isString()) {
      input.setCompletedAt(QDateTime::fromString(completedAt.toString(), Qt::ISODate));
    }
    return sendVia(this, m_gateway, QStringLiteral("setProgress"),
                   &OAIDefaultApi::setProgressSignalFull, &OAIDefaultApi::setProgressSignalErrorFull,
                   [id, input](OAIDefaultApi *api) { api->setProgress(id, input); });
  }
  case WatchlistCache::PendingItemOp::ClearProgress:
    return sendVia(this, m_gateway, QStringLiteral("clearProgress"),
                   &OAIDefaultApi::clearProgressSignalFull,
                   &OAIDefaultApi::clearProgressSignalErrorFull,
                   [id](OAIDefaultApi *api) { api->clearProgress(id); });
  case WatchlistCache::PendingItemOp::Backlog: {
    OpenAPI::OAISetBacklogInput input;
    input.setBacklog(fields.value(QStringLiteral("is_backlog")).toBool());
    return sendVia(this, m_gateway, QStringLiteral("setBacklog"),
                   &OAIDefaultApi::setBacklogSignalFull, &OAIDefaultApi::setBacklogSignalErrorFull,
                   [id, input](OAIDefaultApi *api) { api->setBacklog(id, input); });
  }
  case WatchlistCache::PendingItemOp::Create:
    // The daemon upserts by id, so this is a blind re-merge of the snapshot the
    // add carried. That is acceptable because the queued create is the add's
    // *first* send: narrowing it to the user-owned fields would strip the
    // catalogue metadata from every offline add, to protect a lost-reply replay
    // that only rewrites what this add wrote moments earlier and the daemon's
    // own refresh corrects. The narrower body would also need a second field
    // list kept in step with CreateItemInput.
    return sendVia(this, m_gateway, QStringLiteral("createItem"),
                   &OAIDefaultApi::createItemSignalFull, &OAIDefaultApi::createItemSignalErrorFull,
                   [fields](OAIDefaultApi *api) {
                     api->createItem(createItemInputFromMedia(MediaItem::fromJsonObject(fields)));
                   });
  case WatchlistCache::PendingItemOp::Delete:
    return sendVia(this, m_gateway, QStringLiteral("deleteItem"),
                   &OAIDefaultApi::deleteItemSignalFull, &OAIDefaultApi::deleteItemSignalErrorFull,
                   [id](OAIDefaultApi *api) { api->deleteItem(id); });
  case WatchlistCache::PendingItemOp::Restore:
    return sendVia(this, m_gateway, QStringLiteral("restoreItem"),
                   &OAIDefaultApi::restoreItemSignalFull,
                   &OAIDefaultApi::restoreItemSignalErrorFull,
                   [id](OAIDefaultApi *api) { api->restoreItem(id); });
  }
  return {};
}

bool WatchlistClient::rememberPendingItemEdit(const WatchlistCache::PendingItemEdit &edit) {
  if (!m_pendingItemEditsValid) {
    reportPendingItemEditStorageFailure(
        QStringLiteral("The pending edit file is malformed and was preserved."));
    return false;
  }

  QList<WatchlistCache::PendingItemEdit> updated = m_pendingItemEdits;
  updated.append(edit);
  if (!persistPendingItemEdits(updated)) {
    reportPendingItemEditStorageFailure(
        QStringLiteral("The edit was not sent because its outbox entry could not be saved."));
    return false;
  }
  m_pendingItemEdits = std::move(updated);
  return true;
}

void WatchlistClient::forgetPendingItemEdit(const QString &operationId) {
  QList<WatchlistCache::PendingItemEdit> updated = m_pendingItemEdits;
  updated.removeIf([&operationId](const WatchlistCache::PendingItemEdit &edit) {
    return edit.operationId == operationId;
  });
  m_pendingItemEdits = std::move(updated);
  m_pendingItemEditMutations.remove(operationId);
  // An entry that is gone cannot still be blocked, and keeping the id would
  // outlive every trace of it.
  m_blockedPendingItemEditIds.remove(operationId);
  if (!persistPendingItemEdits(m_pendingItemEdits)) {
    // The disk can replay this acknowledged operation after restart. PATCH
    // requests carry the same operation ID so the daemon can deduplicate them.
    qWarning() << "WatchlistClient: could not persist removal of acknowledged item edit"
               << operationId;
  }
}

void WatchlistClient::reportPendingItemEditStorageFailure(const QString &message) {
  ApiErrorInfo error;
  error.endpoint = QStringLiteral("pending_item_edits");
  error.method = QStringLiteral("PATCH");
  error.errorCode = QStringLiteral("PENDING_EDIT_SAVE_FAILED");
  error.message = message;
  emit requestFailed(error);
}

// A command already on the wire is left to finish: reaching a permanent delete
// takes the confirmations, so anything a click could have queued has answered.
// A queued delete is kept: the purge itself is not queued, so if it cannot reach
// the daemon this is the closest state the user asked for, and a delete replayed
// for a purged id is answered with a 404 the client already ignores.
void WatchlistClient::dropPendingItemEditsFor(const QString &itemId) {
  const QString cleanId = itemId.trimmed();
  if (cleanId.isEmpty()) {
    return;
  }
  QList<WatchlistCache::PendingItemEdit> updated;
  updated.reserve(m_pendingItemEdits.size());
  bool dropped = false;
  for (const WatchlistCache::PendingItemEdit &edit : std::as_const(m_pendingItemEdits)) {
    if (edit.op != WatchlistCache::PendingItemOp::Delete &&
        edit.itemId.compare(cleanId, Qt::CaseInsensitive) == 0) {
      m_pendingItemEditMutations.remove(edit.operationId);
      m_blockedPendingItemEditIds.remove(edit.operationId);
      dropped = true;
      continue;
    }
    updated.append(edit);
  }
  if (!dropped) {
    return;
  }
  m_pendingItemEdits = std::move(updated);
  if (!persistPendingItemEdits(m_pendingItemEdits)) {
    // A stale entry can only ask the daemon about an id it no longer has.
    qWarning() << "WatchlistClient: could not persist the removal of superseded item edits";
  }
}

void WatchlistClient::applyPendingItemEdits(QList<MediaItem> &items) const {
  const QString destination = m_gateway.baseUrl().toString();
  // A create queued while the daemon was unreachable has no row in its
  // snapshot, so rebuild it from the entry before overlaying the rest.
  for (const WatchlistCache::PendingItemEdit &edit : m_pendingItemEdits) {
    if (edit.op != WatchlistCache::PendingItemOp::Create || edit.destination != destination) {
      continue;
    }
    const bool present =
        std::any_of(items.cbegin(), items.cend(), [&edit](const MediaItem &item) {
          return item.id.compare(edit.itemId, Qt::CaseInsensitive) == 0;
        });
    if (present) {
      continue;
    }
    MediaItem created = MediaItem::fromJsonObject(edit.fields);
    created.isDeleted = false;
    items.append(created);
  }
  for (MediaItem &item : items) {
    QJsonObject merged;
    bool hasPendingEdit = false;
    for (const WatchlistCache::PendingItemEdit &edit : m_pendingItemEdits) {
      if (edit.destination != destination ||
          edit.itemId.compare(item.id, Qt::CaseInsensitive) != 0) {
        continue;
      }
      hasPendingEdit = true;
      for (auto field = edit.fields.constBegin(); field != edit.fields.constEnd(); ++field) {
        merged.insert(field.key(), field.value());
      }
    }
    if (!hasPendingEdit) {
      continue;
    }
    const QString localPath = item.localPath;
    QJsonObject object = item.toJsonObject();
    for (auto field = merged.constBegin(); field != merged.constEnd(); ++field) {
      object.insert(field.key(), field.value());
    }
    item = MediaItem::fromJsonObject(object);
    item.localPath = localPath;
  }
}

bool WatchlistClient::isReplayableItemEdit(const WatchlistCache::PendingItemEdit &edit,
                                           const QString &destination) const {
  return m_pendingItemEditsValid && edit.destination == destination &&
         !m_blockedPendingItemEditIds.contains(edit.operationId);
}

void WatchlistClient::fetchShowsForPendingItemEdits() {
  const QString destination = m_gateway.baseUrl().toString();
  if (std::any_of(m_pendingItemEdits.cbegin(), m_pendingItemEdits.cend(),
                  [this, &destination](const WatchlistCache::PendingItemEdit &edit) {
                    return isReplayableItemEdit(edit, destination);
                  })) {
    fetchShows();
  }
}

const WatchlistCache::PendingItemEdit *WatchlistClient::nextPendingItemEdit(
    const QString &itemId) const {
  const QString destination = m_gateway.baseUrl().toString();
  for (const WatchlistCache::PendingItemEdit &edit : m_pendingItemEdits) {
    if (isReplayableItemEdit(edit, destination) &&
        edit.itemId.compare(itemId, Qt::CaseInsensitive) == 0) {
      return &edit;
    }
  }
  return nullptr;
}

void WatchlistClient::resendPendingItemEdits() {
  const QString destination = m_gateway.baseUrl().toString();
  QSet<QString> seenItems;
  for (const WatchlistCache::PendingItemEdit &edit : std::as_const(m_pendingItemEdits)) {
    if (!isReplayableItemEdit(edit, destination)) {
      continue;
    }
    const QString itemId = edit.itemId.toLower();
    if (seenItems.contains(itemId)) {
      continue;
    }
    // The oldest command owns this item's turn even if it is already on the wire.
    seenItems.insert(itemId);
    sendPendingItemEdit(edit);
  }
}

void WatchlistClient::sendPendingItemEdit(const WatchlistCache::PendingItemEdit &edit) {
  if (m_inFlightItemEditIds.contains(edit.operationId)) {
    return;
  }
  // The send is always derived from the entry, so a command recovered from disk
  // and one queued a moment ago take exactly the same path.
  Mutation mutation;
  auto queued = m_pendingItemEditMutations.find(edit.operationId);
  if (queued != m_pendingItemEditMutations.end()) {
    mutation = *queued;
    // Offline acceptance already settles the caller. The durable command can
    // retry independently of that callback.
    queued->completion = {};
  } else {
    // Recovered operations are replayed after a successful list fetch has
    // already overlaid this outbox. A second read can race the just-accepted
    // write and replace the first-paint value with the pre-write snapshot.
    mutation.refresh = RefreshPolicy::Never;
  }
  mutation.send = itemEditSender(edit);
  mutation.suppressRefreshOnOffline = true;
  mutation.suppressRefreshOnOperationIdReuse = true;

  if (mutation.cachedFallback && (mutation.applyCachedNow || mutation.repaintCachedValue)) {
    // This value was applied on enqueue. Reapplying it after a failure can
    // overwrite a newer optimistic edit for the same item.
    mutation.cachedFallback = {};
    mutation.repaintCachedValue = true;
  }
  const auto originalCompletion = std::move(mutation.completion);
  mutation.completion = [this, edit, originalCompletion](MutationOutcome outcome,
                                                         const ApiCallResult &result) {
    m_inFlightItemEditIds.remove(edit.operationId);
    finishPendingItemEdit(edit, result);
    if (originalCompletion) {
      originalCompletion(outcome, result);
    }
  };

  m_inFlightItemEditIds.insert(edit.operationId);
  mutateItem(edit.itemId, mutation);
}

void WatchlistClient::finishPendingItemEdit(const WatchlistCache::PendingItemEdit &edit,
                                            const ApiCallResult &result) {
  // No status and no transport error means no request was made at all (the
  // client is shutting down). That is not an acknowledgement: keep the entry.
  if (result.httpStatus == 0 && !result.networkFailed()) {
    return;
  }
  // An error body that is not an object decodes to an empty one, so a missing
  // code and a non-object body both read as "no code".
  const QString errorCode =
      result.parsedJson().object().value(QStringLiteral("code")).toString();
  if (errorCode == QStringLiteral("OPERATION_ID_REUSED")) {
    // This is not an ordinary validation refusal: dropping it would lose the
    // user's only copy. Keep it durable and stop replaying it automatically.
    m_blockedPendingItemEditIds.insert(edit.operationId);
    m_pendingItemEditMutations.remove(edit.operationId);
    return;
  }
  // A transport failure stays queued for the next successful read; only an
  // answer settles the entry, because a retry here would spin against a
  // daemon that is already known to be unreachable.
  if (!result.failed() || isRefusalStatus(result.httpStatus)) {
    forgetPendingItemEdit(edit.operationId);
    if (!result.failed() && edit.op == WatchlistCache::PendingItemOp::Create) {
      m_attemptedSynopsisIds.remove(edit.itemId);
      const MediaItem created = MediaItem::fromJsonObject(edit.fields);
      // The daemon refreshes TV metadata as part of CreateItem. Movies still
      // need this client-triggered OMDb lookup; a second TV request can race
      // the just-created item's visibility and report a misleading 404.
      if (created.isMovie()) {
        ensureMovieSynopsis(edit.itemId);
      }
    }
    if (edit.destination == m_gateway.baseUrl().toString()) {
      if (const auto *next = nextPendingItemEdit(edit.itemId)) {
        sendPendingItemEdit(*next);
      }
    }
  }
}
