#include "bookmarks/sync/bookmarkservice.h"

#include <common-qt/core.h>
#include <common-qt/heap_footprint.h>
#include <common-qt/json_store.h>
#include <common-qt/prelude.h>

#include <QFileInfo>
#include <QDateTime>
#include <QJsonObject>
#include <QPointer>
#include <QUrl>
#include <QUuid>

#include <algorithm>

namespace {

constexpr int kMaxRecoverableBookmarkRequests = 128;
constexpr qint64 kRecoverableBookmarkRequestLifetimeMs = 30 * 60 * 1000;

QString profileBindingPath() {
  return CommonUi::JsonStore::dataPath(QStringLiteral("mymedia"),
                                       QStringLiteral("bookmark_profile.json"));
}

QString newOperationId() {
  return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

} // namespace

BookmarkService::BookmarkService(const Config &config, QObject *parent)
    : BookmarkService(config, BookmarkOutbox::defaultPath(), profileBindingPath(), parent) {}

BookmarkService::BookmarkService(const Config &config, QString outboxPath,
                                 QString profileBindingPath, QObject *parent)
    : QObject(parent), m_config(config), m_profileBindingPath(std::move(profileBindingPath)),
      m_outbox(std::move(outboxPath)) {
  m_bridge = new BookmarkBridgeClient(this);
  m_flushTimer = new QTimer(this);
  m_flushTimer->setSingleShot(true);
  m_flushTimer->setInterval(500);
  m_responseTimer = new QTimer(this);
  m_responseTimer->setSingleShot(true);
  m_responseTimer->setInterval(10000);
  m_journalPollTimer = new QTimer(this);
  m_journalPollTimer->setInterval(2000);
  connect(m_flushTimer, &QTimer::timeout, this, &BookmarkService::flushOutbox);
  connect(m_responseTimer, &QTimer::timeout, this, &BookmarkService::onRequestTimeout);
  connect(m_journalPollTimer, &QTimer::timeout, this, &BookmarkService::pollBookmarkJournal);
  connect(m_bridge, &BookmarkBridgeClient::snapshotChanged, this,
          &BookmarkService::onBridgeSnapshot);
  connect(m_bridge, &BookmarkBridgeClient::connectionChanged, this,
          &BookmarkService::onBridgeConnectionChanged);
  connect(m_bridge, &BookmarkBridgeClient::resultsReady, this,
          &BookmarkService::onBatchResult);

  loadProfileBinding();
  if (!m_outbox.isUsable())
    emit serviceError(m_outbox.lastError());
  start();
}

QList<CommonUi::BookmarkItem> BookmarkService::displayedOrOfflineBookmarks(
    const BookmarkService *service, const QString &offlinePath) {
  if (service) {
    return service->displayedBookmarks();
  }
  return offlinePath.isEmpty() ? QList<CommonUi::BookmarkItem>()
                               : CommonUi::ChromiumBookmarks::load(offlinePath);
}

const QList<CommonUi::BookmarkItem> &BookmarkService::bookmarks() const {
  return m_hasAuthoritativeSnapshot ? m_bridge->bookmarks() : m_offlineBookmarks;
}

bool BookmarkService::canDelete(const CommonUi::BookmarkItem &entry) {
  return !entry.profileId.isEmpty() && !entry.id.isEmpty() &&
         !entry.id.startsWith(QStringLiteral("pending:")) && !entry.parentId.isEmpty() &&
         !entry.url.isEmpty() && entry.dateAdded > 0 && entry.unmodifiableKnown &&
         !entry.unmodifiable;
}

BookmarkService::EventSummary BookmarkService::eventSummary() const {
  EventSummary summary;
  const QString activeProfile = profileId();
  for (const BookmarkOutbox::Entry &entry : operations()) {
    if (entry.originNodeId != localNodeId()) {
      ++summary.remote;
      continue;
    }
    if (entry.status == BookmarkBridge::Status::Pending ||
        entry.status == BookmarkBridge::Status::Applying) {
      if (entry.status == BookmarkBridge::Status::Pending && !activeProfile.isEmpty() &&
          entry.operation.profileId != activeProfile) {
        ++summary.waitingForProfile;
      } else {
        ++summary.pending;
      }
    }
    if (entry.status == BookmarkBridge::Status::RetryableFailure ||
        entry.status == BookmarkBridge::Status::PermanentFailure ||
        entry.status == BookmarkBridge::Status::Conflict ||
        entry.status == BookmarkBridge::Status::ProfileMismatch ||
        entry.status == BookmarkBridge::Status::OutcomeUnknown ||
        entry.status == BookmarkBridge::Status::NeedsReview) {
      ++summary.unresolved;
    }
  }
  return summary;
}

std::optional<BookmarkBridge::Status> BookmarkService::operationStatus(
    const QString &operationId) const {
  const QList<BookmarkOutbox::Entry> &entries = operations();
  const auto found = std::find_if(
      entries.cbegin(), entries.cend(), [&operationId](const BookmarkOutbox::Entry &entry) {
        return entry.operation.operationId == operationId;
      });
  if (found == entries.cend()) {
    return std::nullopt;
  }
  return found->status;
}

void BookmarkService::start() {
  if (m_started)
    return;
  m_started = true;
  loadOfflineFallback();
  m_journalPollTimer->start();
  m_bridge->start();
}

QString BookmarkService::profileId() const {
  if (m_bridge->isBrowserConnected() && !m_bridge->profileId().isEmpty())
    return m_bridge->profileId();
  return m_lastKnownProfileId;
}

quint64 BookmarkService::sessionId() const {
  return m_bridge->sessionId();
}

bool BookmarkService::isDaemonConnected() const {
  return m_bridge->isDaemonConnected();
}

bool BookmarkService::isBrowserConnected() const {
  return m_bridge->isBrowserConnected();
}

QString BookmarkService::statusText() const {
  QString status;
  if (isBrowserConnected())
    status = QStringLiteral("Chrome connected");
  else if (m_offlineJsonSnapshot)
    status = QStringLiteral("Offline bookmark file · read only");
  else if (m_hasAuthoritativeSnapshot)
    status = QStringLiteral("Chrome unavailable · showing last live snapshot");
  else if (!m_profileBindingError.isEmpty())
    status = QStringLiteral("Chrome profile binding needs review");
  else
    status = QStringLiteral("Chrome unavailable");
  if (!m_outbox.isUsable())
    status += QStringLiteral(" · shared bookmark journal unavailable");
  return status;
}

void BookmarkService::pollBookmarkJournal() {
  bool changed = false;
  if (!m_outbox.reload(&changed)) {
    const QString error = m_outbox.lastError();
    if (!error.isEmpty() && error != m_lastJournalError) {
      m_lastJournalError = error;
      emit serviceError(QStringLiteral("Could not load the shared bookmark journal: %1").arg(error));
    }
    emit stateChanged();
    return;
  }
  m_lastJournalError.clear();
  if (!changed)
    return;
  emit operationsChanged();
  emit stateChanged();
  scheduleFlush();
}

QList<CommonUi::BookmarkItem> BookmarkService::displayedBookmarks() const {
  QList<CommonUi::BookmarkItem> entries = bookmarks();
  const QString activeProfile = profileId();
  const QList<BookmarkBridge::Operation> hiddenDeletes =
      m_outbox.hiddenDeleteOperations(activeProfile);
  QHash<QString, QList<const BookmarkBridge::Operation *>> hiddenByBookmark;
  for (const BookmarkBridge::Operation &operation : hiddenDeletes) {
    hiddenByBookmark[operation.bookmarkId].append(&operation);
  }
  entries.erase(std::remove_if(entries.begin(), entries.end(),
                               [&hiddenByBookmark, &activeProfile](
                                   const CommonUi::BookmarkItem &entry) {
                                 if (entry.profileId != activeProfile)
                                   return false;
                                 const auto bucket = hiddenByBookmark.constFind(entry.id);
                                 if (bucket == hiddenByBookmark.cend())
                                   return false;
                                 return std::any_of(
                                     bucket->cbegin(), bucket->cend(),
                                     [&entry](const BookmarkBridge::Operation *operation) {
                                       return operation->parentId == entry.parentId &&
                                              operation->url == entry.url &&
                                              operation->title == entry.title &&
                                              operation->expectedDateAddedMs == entry.dateAdded;
                                     });
                               }),
                entries.end());

  QSet<QString> presentIds;
  for (const CommonUi::BookmarkItem &entry : entries) {
    if (entry.profileId == activeProfile)
      presentIds.insert(entry.id);
  }
  for (const BookmarkOutbox::Entry &operation : m_outbox.unconfirmedCreates(activeProfile)) {
    if (operation.resultBookmark) {
      if (!presentIds.contains(operation.resultBookmark->id)) {
        entries.append(*operation.resultBookmark);
        presentIds.insert(operation.resultBookmark->id);
      }
      continue;
    }
    CommonUi::BookmarkItem pending;
    pending.id = QStringLiteral("pending:") + operation.operation.operationId;
    pending.profileId = operation.operation.profileId;
    pending.title = operation.operation.title.isEmpty() ? operation.operation.url
                                                        : operation.operation.title;
    pending.url = operation.operation.url;
    switch (operation.status) {
    case BookmarkBridge::Status::Applying:
      pending.folderPath = QStringLiteral("(applying)");
      break;
    case BookmarkBridge::Status::OutcomeUnknown:
      pending.folderPath = QStringLiteral("(outcome unknown)");
      break;
    case BookmarkBridge::Status::RetryableFailure:
      pending.folderPath = QStringLiteral("(retry available)");
      break;
    case BookmarkBridge::Status::PermanentFailure:
    case BookmarkBridge::Status::Conflict:
    case BookmarkBridge::Status::ProfileMismatch:
    case BookmarkBridge::Status::NeedsReview:
      pending.folderPath = QStringLiteral("(review needed)");
      break;
    default:
      pending.folderPath = QStringLiteral("(queued)");
      break;
    }
    pending.titleLower = pending.title.toCaseFolded();
    pending.urlLower = pending.url.toCaseFolded();
    pending.folderLower = pending.folderPath.toCaseFolded();
    pending.dateAdded = operation.queuedAtMs;
    entries.append(std::move(pending));
  }
  return entries;
}

void BookmarkService::loadProfileBinding() {
  if (!QFileInfo::exists(m_profileBindingPath))
    return;
  QString error;
  const QJsonObject object = CommonUi::JsonStore::readObject(m_profileBindingPath, &error);
  if (!error.isEmpty()) {
    m_profileBindingError = error;
    emit serviceError(QStringLiteral("Could not read the saved Chrome profile binding: %1")
                          .arg(error));
    return;
  }
  if (object.value(QStringLiteral("version")).toInt(-1) != 1 ||
      !object.value(QStringLiteral("profile_id")).isString() ||
      object.value(QStringLiteral("profile_id")).toString().isEmpty()) {
    m_profileBindingError = QStringLiteral("Saved Chrome profile binding is malformed.");
    emit serviceError(m_profileBindingError);
    return;
  }
  m_lastKnownProfileId = object.value(QStringLiteral("profile_id")).toString();
}

bool BookmarkService::saveProfileBinding(const QString &profileId, QString *error) {
  if (profileId.isEmpty()) {
    if (error)
      *error = QStringLiteral("Chrome did not provide a profile identity.");
    return false;
  }
  if (!CommonUi::JsonStore::write(
          m_profileBindingPath,
          QJsonObject{{QStringLiteral("version"), 1},
                      {QStringLiteral("profile_id"), profileId}},
          error)) {
    return false;
  }
  m_lastKnownProfileId = profileId;
  m_profileBindingError.clear();
  return true;
}

void BookmarkService::loadOfflineFallback() {
  const QString path = m_config.resolvedBookmarksPath();
  const QPointer<BookmarkService> guard(this);
  CommonUi::AsyncTask<QList<CommonUi::BookmarkItem>>::run(
      this, [path](const auto &) { return CommonUi::ChromiumBookmarks::load(path); },
      [guard](QList<CommonUi::BookmarkItem> entries) {
        if (!guard || guard->m_hasAuthoritativeSnapshot)
          return;
        guard->m_offlineBookmarks = std::move(entries);
        guard->m_offlineJsonSnapshot = true;
        emit guard->bookmarksChanged();
        emit guard->stateChanged();
        CommonUi::releaseFreeHeap();
      },
      [guard](const QString &error) {
        if (!guard || guard->m_hasAuthoritativeSnapshot)
          return;
        guard->m_offlineBookmarks.clear();
        guard->m_offlineJsonSnapshot = false;
        if (!error.isEmpty())
          emit guard->serviceError(error);
        emit guard->bookmarksChanged();
        emit guard->stateChanged();
        CommonUi::releaseFreeHeap();
      });
}

QString BookmarkService::enqueueCreate(const QString &url, const QString &title, QString *error) {
  if (!m_outbox.isUsable()) {
    if (error)
      *error = m_outbox.lastError();
    return {};
  }
  const QString boundProfile = profileId();
  if (boundProfile.isEmpty()) {
    if (error)
      *error = QStringLiteral("Connect Chrome once to establish a safe bookmark profile before "
                              "queueing changes.");
    return {};
  }
  const QUrl parsed(url);
  if (url.trimmed().isEmpty() || !parsed.isValid() || parsed.scheme().isEmpty()) {
    if (error)
      *error = QStringLiteral("Enter an absolute bookmark URL.");
    return {};
  }
  BookmarkBridge::Operation operation;
  operation.operationId = newOperationId();
  operation.profileId = boundProfile;
  operation.action = BookmarkBridge::Action::Create;
  operation.url = url.trimmed();
  operation.title = title.trimmed().isEmpty() ? operation.url : title.trimmed();
  QString queueError;
  if (!m_outbox.enqueue({operation}, &queueError)) {
    if (error)
      *error = queueError;
    emit serviceError(queueError);
    return {};
  }
  emit operationsChanged();
  emit stateChanged();
  scheduleFlush();
  return operation.operationId;
}

QString BookmarkService::enqueueDelete(const CommonUi::BookmarkItem &bookmark, QString *error) {
  if (!m_outbox.isUsable()) {
    if (error)
      *error = m_outbox.lastError();
    return {};
  }
  if (bookmark.profileId.isEmpty() || bookmark.id.isEmpty() || bookmark.parentId.isEmpty() ||
      bookmark.url.isEmpty() || bookmark.dateAdded <= 0) {
    if (error)
      *error = QStringLiteral("This bookmark has no verified Chrome instance identity and cannot "
                              "be deleted safely.");
    return {};
  }
  if (!bookmark.unmodifiableKnown) {
    if (error)
      *error = QStringLiteral("Chrome's bookmark permission metadata is unavailable.");
    return {};
  }
  if (bookmark.unmodifiable) {
    if (error)
      *error = QStringLiteral("Chrome marks this bookmark as managed and read only.");
    return {};
  }
  BookmarkBridge::Operation operation;
  operation.operationId = newOperationId();
  operation.profileId = bookmark.profileId;
  operation.action = BookmarkBridge::Action::Delete;
  operation.bookmarkId = bookmark.id;
  operation.parentId = bookmark.parentId;
  operation.url = bookmark.url;
  operation.title = bookmark.title;
  operation.expectedDateAddedMs = bookmark.dateAdded;
  QString queueError;
  if (!m_outbox.enqueue({operation}, &queueError)) {
    if (error)
      *error = queueError;
    emit serviceError(queueError);
    return {};
  }
  emit operationsChanged();
  emit stateChanged();
  scheduleFlush();
  return operation.operationId;
}

int BookmarkService::enqueueDeleteMany(const QList<CommonUi::BookmarkItem> &bookmarks,
                                       int *skipped, QString *error) {
  if (skipped)
    *skipped = 0;
  if (!m_outbox.isUsable()) {
    if (error)
      *error = m_outbox.lastError();
    return -1;
  }
  QList<BookmarkBridge::Operation> operations;
  for (const CommonUi::BookmarkItem &bookmark : bookmarks) {
    if (bookmark.profileId.isEmpty() || bookmark.id.isEmpty() || bookmark.parentId.isEmpty() ||
        bookmark.url.isEmpty() || bookmark.dateAdded <= 0 || !bookmark.unmodifiableKnown ||
        bookmark.unmodifiable) {
      if (skipped)
        ++*skipped;
      continue;
    }
    BookmarkBridge::Operation operation;
    operation.operationId = newOperationId();
    operation.profileId = bookmark.profileId;
    operation.action = BookmarkBridge::Action::Delete;
    operation.bookmarkId = bookmark.id;
    operation.parentId = bookmark.parentId;
    operation.url = bookmark.url;
    operation.title = bookmark.title;
    operation.expectedDateAddedMs = bookmark.dateAdded;
    operations.append(std::move(operation));
  }
  if (operations.isEmpty())
    return 0;
  QString queueError;
  if (!m_outbox.enqueue(operations, &queueError)) {
    if (error)
      *error = queueError;
    emit serviceError(queueError);
    return -1;
  }
  emit operationsChanged();
  emit stateChanged();
  scheduleFlush();
  return operations.size();
}

bool BookmarkService::cancelUnsent(const QString &operationId, QString *error) {
  if (!m_outbox.cancelUnsent(operationId, error))
    return false;
  emit operationsChanged();
  emit stateChanged();
  return true;
}

bool BookmarkService::retry(const QString &operationId, QString *error) {
  if (!m_outbox.retry(operationId, error))
    return false;
  emit operationsChanged();
  emit stateChanged();
  scheduleFlush();
  return true;
}

bool BookmarkService::dismissUnresolved(const QString &operationId, QString *error) {
  if (!m_outbox.dismissUnresolved(operationId, error))
    return false;
  emit operationsChanged();
  emit stateChanged();
  return true;
}

void BookmarkService::onBridgeSnapshot() {
  if (!m_bridge->hasAuthoritativeSnapshot() || m_bridge->profileId().isEmpty())
    return;
  const QString nextProfile = m_bridge->profileId();
  const quint64 nextRevision = m_bridge->snapshotRevision();
  m_currentSnapshotProfileId = nextProfile;
  m_snapshotRevision = nextRevision;
  pruneRecoverableRequests();
  m_hasAuthoritativeSnapshot = true;
  m_offlineJsonSnapshot = false;
  if (m_bridge->isBrowserConnected()) {
    QString error;
    const quint64 liveSession = m_bridge->sessionId();
    const bool newLiveGeneration = liveSession != m_lastRetrySessionId ||
                                   nextProfile != m_lastRetryProfileId;
    if (newLiveGeneration &&
        !m_outbox.resumeRetryableFailures(nextProfile, &error) && !error.isEmpty()) {
      emit serviceError(QStringLiteral("Could not resume retryable bookmark operations: %1")
                            .arg(error));
    }
    m_lastRetrySessionId = liveSession;
    m_lastRetryProfileId = nextProfile;
    if (!saveProfileBinding(nextProfile, &error)) {
      emit serviceError(QStringLiteral("Chrome is connected, but the local profile binding could "
                                      "not be saved: %1")
                            .arg(error));
    }
    if (!m_outbox.resumeProfileMismatches(nextProfile, &error) && !error.isEmpty())
      emit serviceError(QStringLiteral("Could not resume operations for the matching Chrome "
                                       "profile: %1")
                            .arg(error));
    reconcileCurrentSnapshot();
    scheduleFlush();
  }
  emit bookmarksChanged();
  emit stateChanged();
}

void BookmarkService::onBridgeConnectionChanged() {
  if (!m_bridge->isBrowserConnected() && !m_activeRequestId.isEmpty())
    recoverActiveRequest(QStringLiteral("The Chrome bridge disconnected during the batch."));
  if (m_bridge->isBrowserConnected()) {
    onBridgeSnapshot();
    scheduleFlush();
  }
  emit stateChanged();
}

void BookmarkService::onBatchResult(const BookmarkBridgeBatchResult &result) {
  if (result.sessionId == 0 || result.sessionId != m_bridge->sessionId())
    return;

  const bool active = !m_activeRequestId.isEmpty() && result.requestId == m_activeRequestId &&
                      result.profileId == m_activeProfileId &&
                      result.sessionId == m_activeSessionId;
  ActiveRequest request;
  if (active) {
    request.requestId = m_activeRequestId;
    request.profileId = m_activeProfileId;
    request.sessionId = m_activeSessionId;
    request.expectedOperationIds = m_activeOperationIds;
    request.startedAtMs = QDateTime::currentMSecsSinceEpoch();
  } else {
    const auto previous = m_recoverableRequests.constFind(result.requestId);
    if (previous == m_recoverableRequests.cend() ||
        previous->profileId != result.profileId || previous->sessionId != result.sessionId)
      return;
    request = *previous;
  }
  if (request.profileId != result.profileId || request.sessionId != result.sessionId)
    return;

  for (const BookmarkBridge::Result &operationResult : result.results) {
    if (!request.expectedOperationIds.contains(operationResult.operationId) ||
        request.receivedOperationIds.contains(operationResult.operationId) ||
        operationResult.profileId != request.profileId) {
      continue;
    }
    QString error;
    if (!m_outbox.applyResult(operationResult, m_snapshotRevision, &error)) {
      if (!error.isEmpty())
        emit serviceError(error);
      continue;
    }
    request.receivedOperationIds.insert(operationResult.operationId);
  }

  QStringList unanswered;
  for (const QString &operationId : request.expectedOperationIds) {
    if (!request.receivedOperationIds.contains(operationId))
      unanswered.append(operationId);
  }
  if (!unanswered.isEmpty()) {
    QString error;
    if (!m_outbox.markUnanswered(unanswered,
                                 QStringLiteral("The bridge returned a partial batch response."),
                                 &error)) {
      if (!error.isEmpty())
        emit serviceError(error);
    }
  }

  if (active) {
    m_responseTimer->stop();
    m_activeRequestId.clear();
    m_activeProfileId.clear();
    m_activeSessionId = 0;
    m_activeOperationIds.clear();
  }
  if (unanswered.isEmpty()) {
    m_recoverableRequests.remove(result.requestId);
  } else {
    request.startedAtMs = QDateTime::currentMSecsSinceEpoch();
    m_recoverableRequests.insert(result.requestId, request);
  }
  pruneRecoverableRequests();
  if (m_hasAuthoritativeSnapshot)
    reconcileCurrentSnapshot();
  emit operationsChanged();
  emit stateChanged();
  if (m_outbox.hasPending())
    scheduleFlush();
}

void BookmarkService::scheduleFlush() {
  if (!m_outbox.isUsable() || !m_bridge->isBrowserConnected() ||
      !m_activeRequestId.isEmpty() || !m_outbox.hasPending())
    return;
  if (!m_flushTimer->isActive())
    m_flushTimer->start();
}

void BookmarkService::flushOutbox() {
  if (!m_outbox.isUsable() || !m_activeRequestId.isEmpty() ||
      !m_bridge->isDaemonConnected() || !m_bridge->isBrowserConnected())
    return;
  const QString targetProfile = m_bridge->profileId();
  const quint64 targetSession = m_bridge->sessionId();
  const QList<BookmarkBridge::Operation> operations =
      m_outbox.pendingBatch(targetProfile, 100);
  if (operations.isEmpty())
    return;

  QStringList ids;
  for (const BookmarkBridge::Operation &operation : operations)
    ids.append(operation.operationId);
  QString error;
  if (!m_outbox.markApplying(ids, &error)) {
    emit serviceError(QStringLiteral("Could not persist bookmark dispatch state: %1").arg(error));
    emit stateChanged();
    return;
  }
  emit operationsChanged();

  const QString requestId = m_bridge->apply(targetProfile, targetSession, operations);
  if (requestId.isEmpty()) {
    // A failed local socket write does not prove that the daemon received no
    // bytes. Keep creates ambiguous; identity-checked deletes are safe to retry.
    if (!m_outbox.markUnanswered(ids, QStringLiteral("The bridge send outcome is unknown."),
                                 &error))
      emit serviceError(QStringLiteral("Could not recover an uncertain bookmark send: %1")
                            .arg(error));
    emit operationsChanged();
    emit stateChanged();
    return;
  }

  m_activeRequestId = requestId;
  m_activeProfileId = targetProfile;
  m_activeSessionId = targetSession;
  m_activeOperationIds = QSet<QString>(ids.begin(), ids.end());
  m_responseTimer->start();
  emit stateChanged();
}

void BookmarkService::onRequestTimeout() {
  recoverActiveRequest(QStringLiteral("The Chrome bridge did not return a complete batch response."));
}

void BookmarkService::recoverActiveRequest(const QString &reason) {
  if (m_activeRequestId.isEmpty())
    return;
  m_responseTimer->stop();
  const QStringList ids = m_activeOperationIds.values();
  ActiveRequest request;
  request.requestId = m_activeRequestId;
  request.profileId = m_activeProfileId;
  request.sessionId = m_activeSessionId;
  request.expectedOperationIds = m_activeOperationIds;
  request.startedAtMs = QDateTime::currentMSecsSinceEpoch();
  m_recoverableRequests.insert(request.requestId, request);
  QString error;
  if (!m_outbox.markUnanswered(ids, reason, &error)) {
    emit serviceError(QStringLiteral("Could not persist bookmark batch recovery: %1").arg(error));
  }
  m_activeRequestId.clear();
  m_activeProfileId.clear();
  m_activeSessionId = 0;
  m_activeOperationIds.clear();
  pruneRecoverableRequests();
  emit operationsChanged();
  emit stateChanged();
  scheduleFlush();
}

void BookmarkService::pruneRecoverableRequests() {
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const QString currentProfile = m_bridge->profileId();
  const quint64 currentSession = m_bridge->sessionId();
  for (auto it = m_recoverableRequests.begin(); it != m_recoverableRequests.end();) {
    const bool expired = it->startedAtMs > 0 &&
                         now - it->startedAtMs > kRecoverableBookmarkRequestLifetimeMs;
    const bool mismatched = currentSession > 0 &&
                            (it->sessionId != currentSession ||
                             (!currentProfile.isEmpty() && it->profileId != currentProfile));
    if (expired || mismatched)
      it = m_recoverableRequests.erase(it);
    else
      ++it;
  }
  while (m_recoverableRequests.size() > kMaxRecoverableBookmarkRequests) {
    auto oldest = m_recoverableRequests.begin();
    for (auto it = m_recoverableRequests.begin(); it != m_recoverableRequests.end(); ++it) {
      if (it->startedAtMs < oldest->startedAtMs)
        oldest = it;
    }
    m_recoverableRequests.erase(oldest);
  }
}

void BookmarkService::reconcileCurrentSnapshot() {
  if (!m_bridge->isBrowserConnected() || !m_bridge->hasAuthoritativeSnapshot())
    return;
  const QList<CommonUi::BookmarkItem> &current = bookmarks();
  QStringList ids;
  ids.reserve(current.size());
  for (const CommonUi::BookmarkItem &bookmark : current)
    ids.append(bookmark.id);
  QString error;
  if (!m_outbox.reconcileSnapshot(m_currentSnapshotProfileId, m_snapshotRevision, ids, &error)) {
    if (!error.isEmpty())
      emit serviceError(QStringLiteral("Could not reconcile bookmark snapshot: %1").arg(error));
    return;
  }
  emit operationsChanged();
}
