#pragma once

#include "bookmarks/import/bookmarkcandidates.h"

#include <QHash>
#include <QList>
#include <common-qt/lru_cache.h>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <optional>

class BookmarkService;
class CatalogueController;
class WatchlistClient;

struct BookmarkImportRequest {
  QString id;
  QString title;
  std::optional<quint32> season;
  bool isMovie = false;
  bool watched = false;
  QString notes;
  QStringList tags;
  bool isIgnored = false;
  bool deleteAfterImport = false;
  std::optional<BookmarkSourceIdentity> source;
};

/// Owns bookmark import state and workflow: candidate loading/edit preservation,
/// ignored-id persistence, preview/synopsis caching, provider tag merging and
/// the queued-import confirmation state. Dialogs render the state and gather
/// user input; daemon/catalogue/bookmark interactions stay here.
class BookmarkImportController : public QObject {
  Q_OBJECT
public:
  BookmarkImportController(const QString &bookmarksPath, const QStringList &scanFolders,
                           const QSet<QString> &existingImdbIds,
                           QSet<QString> ignoredImdbIds, CatalogueController *catalogue,
                           WatchlistClient *client,
                           BookmarkService *bookmarkService, QObject *parent = nullptr);

  int candidateCount() const { return m_candidates.size(); }
  const QList<BookmarkCandidate> &candidates() const { return m_candidates; }
  const BookmarkCandidate *candidateAt(int row) const;
  const BookmarkCandidate *candidateById(const QString &imdbId) const;

  bool isIgnored(const QString &imdbId) const { return m_ignoredImdbIds.contains(imdbId); }
  QSet<QString> ignoredIds() const { return m_ignoredImdbIds; }
  bool importInFlight() const { return !m_awaitingImportId.isEmpty(); }
  bool bookmarkServiceAvailable() const;
  bool hasLibraryClient() const;

  void toggleIgnored(const QString &imdbId);
  void setCandidateTitle(int row, const QString &title);
  void setCandidateNotes(int row, const QString &notes);
  void setCandidateTags(int row, const QStringList &tags);
  bool removeCandidate(const QString &imdbId);

  void setActiveCandidate(const QString &imdbId) { m_activeId = imdbId; }
  QString cachedSynopsis(const QString &imdbId) const;
  bool hasCachedSynopsis(const QString &imdbId) const;
  void fetchCandidatePreview(const QString &imdbId, bool isMovie);

  void startImport(const BookmarkImportRequest &request);

  bool ensureBookmarkServiceUsable();
  void createChromeBookmark(const QString &url, const QString &title);
  void deleteSource(const std::optional<BookmarkSourceIdentity> &source);

  static BookmarkEntry bookmarkEntryForSource(const BookmarkSourceIdentity &source);
  static bool isDeletableSource(const BookmarkSourceIdentity &source);

signals:
  void importShow(const QString &imdbId, const QString &title, std::optional<quint32> season,
                  bool isMovie, bool watched, const QString &notes, const QStringList &tags,
                  bool isIgnored);
  void ignoredIdsChanged(const QSet<QString> &ignoredIds);
  void warningRequested(const QString &title, const QString &message);
  void candidatesChanged(const QString &targetImdbId);
  void importCompleted(const QString &imdbId);
  void synopsisReady(const QString &imdbId, const QString &synopsis);
  void candidateTagsUpdated(const QString &imdbId, const QStringList &tags);

private:
  void refreshCandidates(const QString &targetImdbId = QString());
  void onBookmarkServiceChanged();
  void onItemAddCompleted(const QString &imdbId, bool success, bool offline, const QString &error);
  void sortCandidates();
  int findCandidateRow(const QString &imdbId) const;
  void applyFetchedTags(const QString &imdbId, const QStringList &tags);
  void removeIgnoredAfterImport(const QString &imdbId, bool wasIgnored);
  void resetAwaitingImport();

  CatalogueController *m_catalogue = nullptr;
  WatchlistClient *m_client = nullptr;
  BookmarkService *m_bookmarkService = nullptr;
  QString m_bookmarksPath;
  QStringList m_scanFolders;
  QSet<QString> m_existingImdbIds;
  QSet<QString> m_ignoredImdbIds;
  QList<BookmarkCandidate> m_candidates;
  CommonUi::LruCache<QString, QString> m_synopsisCache{64};
  QSet<QString> m_pendingSynopsisIds;
  QSet<QString> m_appliedTagIds;
  QString m_activeId;
  QString m_awaitingImportId;
  bool m_awaitingImportWasIgnored = false;
  bool m_awaitingImportDeleteSource = false;
  std::optional<BookmarkSourceIdentity> m_awaitingImportSource;
};
