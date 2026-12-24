#include "bookmarks/import/bookmarkimportcontroller.h"

#include "catalogue/cataloguecontroller.h"
#include "core/models.h"
#include "bookmarks/sync/bookmarkservice.h"
#include "api/watchlistclient.h"

#include <QPointer>

#include <algorithm>
#include <utility>

BookmarkEntry BookmarkImportController::bookmarkEntryForSource(const BookmarkSourceIdentity &source) {
  BookmarkEntry entry;
  entry.profileId = source.profileId;
  entry.id = source.bookmarkId;
  entry.parentId = source.parentId;
  entry.url = source.url;
  entry.title = source.title;
  entry.folderPath = source.folderPath;
  entry.dateAdded = source.dateAdded;
  entry.unmodifiable = source.unmodifiable;
  entry.unmodifiableKnown = source.unmodifiableKnown;
  entry.syncing = source.syncing;
  entry.syncingKnown = source.syncingKnown;
  entry.titleLower = entry.title.toCaseFolded();
  entry.urlLower = entry.url.toCaseFolded();
  entry.folderLower = entry.folderPath.toCaseFolded();
  return entry;
}

bool BookmarkImportController::isDeletableSource(const BookmarkSourceIdentity &source) {
  return BookmarkService::canDelete(bookmarkEntryForSource(source));
}

BookmarkImportController::BookmarkImportController(
    const QString &bookmarksPath, const QStringList &scanFolders,
    const QSet<QString> &existingImdbIds, QSet<QString> ignoredImdbIds,
    CatalogueController *catalogue, WatchlistClient *client,
    BookmarkService *bookmarkService, QObject *parent)
    : QObject(parent), m_catalogue(catalogue), m_client(client),
      m_bookmarkService(bookmarkService), m_bookmarksPath(bookmarksPath),
      m_scanFolders(scanFolders), m_ignoredImdbIds(std::move(ignoredImdbIds)) {
  for (const QString &id : existingImdbIds) {
    m_existingImdbIds.insert(id.toLower());
  }
  if (m_bookmarkService) {
    connect(m_bookmarkService, &BookmarkService::stateChanged, this,
            &BookmarkImportController::onBookmarkServiceChanged);
  }
  if (m_client) {
    connect(m_client, &WatchlistClient::itemAddCompleted, this,
            &BookmarkImportController::onItemAddCompleted);
  }
  refreshCandidates();
}

bool BookmarkImportController::bookmarkServiceAvailable() const {
  return m_bookmarkService != nullptr;
}

bool BookmarkImportController::hasLibraryClient() const {
  return m_client != nullptr;
}

const BookmarkCandidate *BookmarkImportController::candidateAt(int row) const {
  if (row < 0 || row >= m_candidates.size()) {
    return nullptr;
  }
  return &m_candidates.at(row);
}

const BookmarkCandidate *BookmarkImportController::candidateById(const QString &imdbId) const {
  const int row = findCandidateRow(imdbId);
  return row >= 0 ? &m_candidates.at(row) : nullptr;
}

int BookmarkImportController::findCandidateRow(const QString &imdbId) const {
  for (int i = 0; i < m_candidates.size(); ++i) {
    if (m_candidates.at(i).id.compare(imdbId, Qt::CaseInsensitive) == 0) {
      return i;
    }
  }
  return -1;
}

void BookmarkImportController::sortCandidates() {
  std::sort(m_candidates.begin(), m_candidates.end(),
            [](const BookmarkCandidate &a, const BookmarkCandidate &b) {
              if (a.ignored != b.ignored)
                return !a.ignored;
              if (a.dateAdded != b.dateAdded)
                return a.dateAdded > b.dateAdded;
              return a.originalIndex < b.originalIndex;
            });
}

void BookmarkImportController::refreshCandidates(const QString &targetImdbId) {
  QHash<QString, BookmarkCandidate> previous;
  for (const BookmarkCandidate &candidate : m_candidates) {
    previous.insert(candidate.id, candidate);
  }

  const QList<BookmarkEntry> entries =
      BookmarkService::displayedOrOfflineBookmarks(m_bookmarkService, m_bookmarksPath);
  QList<BookmarkCandidate> refreshed = bookmarkCandidatesFromEntries(
      entries, m_scanFolders, m_existingImdbIds, m_ignoredImdbIds);
  for (BookmarkCandidate &candidate : refreshed) {
    const auto old = previous.constFind(candidate.id);
    if (old == previous.cend()) {
      continue;
    }
    candidate.title = old->title;
    candidate.notes = old->notes;
    candidate.tags = old->tags;
    candidate.ignored = old->ignored;
  }
  m_candidates = std::move(refreshed);
  sortCandidates();
  emit candidatesChanged(targetImdbId);
}

void BookmarkImportController::onBookmarkServiceChanged() {
  refreshCandidates(m_activeId);
}

void BookmarkImportController::toggleIgnored(const QString &imdbId) {
  if (imdbId.isEmpty()) {
    return;
  }
  if (m_ignoredImdbIds.contains(imdbId)) {
    m_ignoredImdbIds.remove(imdbId);
  } else {
    m_ignoredImdbIds.insert(imdbId);
  }
  for (BookmarkCandidate &candidate : m_candidates) {
    if (candidate.id == imdbId) {
      candidate.ignored = m_ignoredImdbIds.contains(imdbId);
      break;
    }
  }
  emit ignoredIdsChanged(m_ignoredImdbIds);
  sortCandidates();
  emit candidatesChanged(imdbId);
}

void BookmarkImportController::setCandidateTitle(int row, const QString &title) {
  if (row >= 0 && row < m_candidates.size()) {
    m_candidates[row].title = title;
  }
}

void BookmarkImportController::setCandidateNotes(int row, const QString &notes) {
  if (row >= 0 && row < m_candidates.size()) {
    m_candidates[row].notes = notes;
  }
}

void BookmarkImportController::setCandidateTags(int row, const QStringList &tags) {
  if (row >= 0 && row < m_candidates.size()) {
    m_candidates[row].tags = tags;
  }
}

bool BookmarkImportController::removeCandidate(const QString &imdbId) {
  const int row = findCandidateRow(imdbId);
  if (row < 0) {
    return false;
  }
  m_candidates.removeAt(row);
  return true;
}

QString BookmarkImportController::cachedSynopsis(const QString &imdbId) const {
  const auto synopsis = m_synopsisCache.peek(imdbId);
  return synopsis ? *synopsis : QString();
}

bool BookmarkImportController::hasCachedSynopsis(const QString &imdbId) const {
  return m_synopsisCache.contains(imdbId);
}

void BookmarkImportController::fetchCandidatePreview(const QString &imdbId, bool isMovie) {
  if (imdbId.isEmpty()) {
    return;
  }
  if (const auto cached = m_synopsisCache.peek(imdbId)) {
    emit synopsisReady(imdbId, *cached);
    return;
  }
  if (m_pendingSynopsisIds.contains(imdbId)) {
    return;
  }
  m_pendingSynopsisIds.insert(imdbId);

  QPointer<BookmarkImportController> guard(this);
  const auto finish = [guard, imdbId](const QString &synopsis) {
    if (!guard) {
      return;
    }
    guard->m_pendingSynopsisIds.remove(imdbId);
    guard->m_synopsisCache.insert(imdbId, synopsis);
    emit guard->synopsisReady(imdbId, synopsis);
  };

  if (!m_client) {
    finish(QStringLiteral("No synopsis available."));
    return;
  }

  m_client->fetchMetadataPreview(
      imdbId, isMovie, [guard, imdbId, finish](bool success, const MetadataPreview &preview) {
        if (!guard) {
          return;
        }
        if (!success) {
          finish(QStringLiteral("No synopsis available."));
          return;
        }
        finish(preview.synopsis.isEmpty() ? QStringLiteral("No synopsis available.")
                                          : preview.synopsis);
        if (!preview.posterUrl.isEmpty() && guard->m_catalogue) {
          guard->m_catalogue->fetchSearchPoster(imdbId, preview.posterUrl);
        }
        if (!preview.genres.isEmpty() && !guard->m_appliedTagIds.contains(imdbId)) {
          guard->applyFetchedTags(imdbId, preview.genres);
        }
      });
}

void BookmarkImportController::applyFetchedTags(const QString &imdbId, const QStringList &tags) {
  if (m_activeId != imdbId) {
    return;
  }
  const int row = findCandidateRow(imdbId);
  if (row < 0) {
    return;
  }
  m_appliedTagIds.insert(imdbId);

  const QStringList merged = normalizeTags(m_candidates[row].tags + tags);
  if (merged == m_candidates[row].tags) {
    return;
  }
  m_candidates[row].tags = merged;
  emit candidateTagsUpdated(imdbId, merged);
}

void BookmarkImportController::startImport(const BookmarkImportRequest &request) {
  if (importInFlight()) {
    return;
  }
  if (request.deleteAfterImport &&
      (!request.source || !isDeletableSource(*request.source) ||
       !bookmarkServiceAvailable())) {
    emit warningRequested(QStringLiteral("Bookmark kept"),
                          QStringLiteral("The selected source has no verified Chrome identity, "
                                         "so it cannot be deleted safely."));
    return;
  }

  if (m_client) {
    // Keep the row and the typed notes until the daemon confirms the create:
    // a refusal must leave the user's input where it was.
    m_awaitingImportId = request.id;
    m_awaitingImportWasIgnored = request.isIgnored;
    m_awaitingImportDeleteSource = request.deleteAfterImport;
    m_awaitingImportSource = request.deleteAfterImport ? request.source : std::nullopt;
    emit importShow(request.id, request.title, request.season, request.isMovie, request.watched,
                    request.notes, request.tags, request.isIgnored);
    return;
  }

  emit importShow(request.id, request.title, request.season, request.isMovie, request.watched,
                  request.notes, request.tags, request.isIgnored);
  if (request.deleteAfterImport) {
    emit warningRequested(QStringLiteral("Bookmark kept"),
                          QStringLiteral("This dialog has no Watchlist completion callback, so "
                                         "the Chrome bookmark was not deleted."));
  }
  m_existingImdbIds.insert(request.id.toLower());
  removeIgnoredAfterImport(request.id, request.isIgnored);
  removeCandidate(request.id);
  emit importCompleted(request.id);
}

void BookmarkImportController::resetAwaitingImport() {
  m_awaitingImportId.clear();
  m_awaitingImportWasIgnored = false;
  m_awaitingImportDeleteSource = false;
  m_awaitingImportSource.reset();
}

void BookmarkImportController::removeIgnoredAfterImport(const QString &imdbId, bool wasIgnored) {
  if (!wasIgnored && m_ignoredImdbIds.remove(imdbId)) {
    emit ignoredIdsChanged(m_ignoredImdbIds);
  }
}

void BookmarkImportController::onItemAddCompleted(const QString &imdbId, bool success, bool offline,
                                                  const QString &error) {
  if (m_awaitingImportId.isEmpty() ||
      imdbId.compare(m_awaitingImportId, Qt::CaseInsensitive) != 0) {
    return;
  }
  const bool wasIgnored = m_awaitingImportWasIgnored;
  const bool deleteSource = m_awaitingImportDeleteSource;
  const auto source = m_awaitingImportSource;
  resetAwaitingImport();
  if (!success && !offline) {
    emit warningRequested(
        QStringLiteral("Bookmark not imported"),
        error.isEmpty() ? QStringLiteral("The watchlist daemon refused the item. Your notes and "
                                         "choices are still here.")
                        : error);
    return;
  }
  m_existingImdbIds.insert(imdbId.toLower());
  if (deleteSource && offline) {
    emit warningRequested(QStringLiteral("Chrome bookmark kept"),
                          QStringLiteral("The Watchlist add is queued offline, so it has not been "
                                         "confirmed by the daemon. The Chrome bookmark was kept; "
                                         "delete it after the import is confirmed."));
  } else if (deleteSource && success && source && bookmarkServiceAvailable()) {
    QString deletionError;
    const BookmarkEntry bookmark = bookmarkEntryForSource(*source);
    if (m_bookmarkService->enqueueDelete(bookmark, &deletionError).isEmpty()) {
      emit warningRequested(
          QStringLiteral("Imported; Chrome bookmark kept"),
          deletionError.isEmpty()
              ? QStringLiteral("The Watchlist import succeeded, but Chrome deletion could not be "
                               "queued.")
              : deletionError);
    }
  }
  removeIgnoredAfterImport(imdbId, wasIgnored);
  removeCandidate(imdbId);
  emit importCompleted(imdbId);
}

bool BookmarkImportController::ensureBookmarkServiceUsable() {
  if (!bookmarkServiceAvailable()) {
    emit warningRequested(QStringLiteral("Bookmark service unavailable"),
                          QStringLiteral("Chrome bookmark creation is unavailable here."));
    return false;
  }
  return true;
}

void BookmarkImportController::createChromeBookmark(const QString &url, const QString &title) {
  if (!ensureBookmarkServiceUsable()) {
    return;
  }
  QString error;
  if (m_bookmarkService->enqueueCreate(url, title, &error).isEmpty()) {
    emit warningRequested(QStringLiteral("Bookmark not queued"), error);
  }
}

void BookmarkImportController::deleteSource(const std::optional<BookmarkSourceIdentity> &source) {
  if (!source || !isDeletableSource(*source) || !bookmarkServiceAvailable()) {
    emit warningRequested(
        QStringLiteral("Bookmark cannot be deleted safely"),
        QStringLiteral("Choose a live Chrome bookmark with a verified profile and instance "
                       "identity."));
    return;
  }
  QString error;
  if (m_bookmarkService->enqueueDelete(bookmarkEntryForSource(*source), &error).isEmpty()) {
    emit warningRequested(QStringLiteral("Bookmark not queued"), error);
  }
}
