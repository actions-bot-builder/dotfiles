#include "watchlist/model/watchlistmodel.h"
#include "watchlist/model/watchlistmodelinternal.h"

#include <common-qt/perf_timer.h>

#include <common-qt/model_utils.h>
#include <common-qt/reorder_mime.h>
#include <common-qt/widgets.h>


using WatchlistModelInternal::recentlyWatchedTime;

void WatchlistModel::setFilter(const QString &query, const QStringList &tagFilters) {
  m_query = query.trimmed().toCaseFolded();
  m_searchQuery = parseSearchQuery(query);
  m_tagFilters.clear();
  m_filterNoTags = false;
  const QString noTagsSentinel = QString::fromLatin1(kNoTagsFilter).toCaseFolded();
  for (const QString &tf : tagFilters) {
    const QString clean = tf.trimmed().toCaseFolded();
    if (clean.isEmpty()) {
      continue;
    }
    if (clean == noTagsSentinel) {
      m_filterNoTags = true;
      continue;
    }
    if (!m_tagFilters.contains(clean)) {
      m_tagFilters.append(clean);
    }
  }
  applyFilter();
}

void WatchlistModel::setWatchOrderRecords(const QList<WatchOrderRecord> &records) {
  QHash<QString, WatchOrderRecord> byId;
  byId.reserve(records.size());
  for (qsizetype i = 0; i < records.size(); ++i) {
    const WatchOrderRecord &record = records.at(i);
    const QString key = record.watchlistId.trimmed().toLower();
    byId.insert(key.isEmpty() ? QStringLiteral("\x1f%1").arg(i) : key, record);
  }
  setWatchOrderRecordsById(byId);
}

void WatchlistModel::setWatchOrderRecordsById(const QHash<QString, WatchOrderRecord> &records) {
  m_watchOrderRecords = records;
  if (!m_searchQuery.relatedTerms.isEmpty()) {
    applyFilter();
  }
}

void WatchlistModel::setFilter(const QString &query, const QString &tagFilter) {
  setFilter(query, tagFilter.isEmpty() ? QStringList{} : QStringList{tagFilter});
}

int WatchlistModel::pendingCount() const {
  if (m_cachedPendingCount >= 0) {
    return m_cachedPendingCount;
  }
  int count = 0;
  for (const auto &s : m_allShows) {
    if (!s.isDeleted && !s.isIgnored && evaluationFor(s).priority <= 3) {
      count++;
    }
  }
  m_cachedPendingCount = count;
  return count;
}

void WatchlistModel::applyFilter() {
  CommonUi::PerfTimer timer("WatchlistModel::applyFilter", "MYMEDIA_PERF");
  reloadAllRows();
  setSearchText(m_query);
  timer.detail("rules", m_allShows.size());
  timer.detail("matched", rowCount());
}

bool WatchlistModel::isRecentlyWatched(const MediaItem &s) const {
  return recentlyWatchedTime(s, m_lastWatchedCache).isValid();
}

bool WatchlistModel::isUpToDate(const MediaItem &s) const {
  // Tiers above 4 (deleted/ignored/shelved) are handled by their own badge and
  // must keep their normal weight; the panel only quietens rows with nothing
  // pending.
  return evaluationFor(s).priority == 4;
}

bool WatchlistModel::matchesCategory(const MediaItem &s, int category) {
  if (category == 1 && !(s.isTV() || s.isMovie()))
    return false;
  if (category == 2 && !s.isReading())
    return false;
  if (category == 3 && !s.isGame())
    return false;
  return true;
}

WatchlistModel::SearchQuery WatchlistModel::parseSearchQuery(const QString &query) {
  SearchQuery parsed;
  const QStringList tokens = CommonUi::ModelUtils::searchTokens(query);
  for (const QString &token : tokens) {
    // A field token with no value ("title:") carries no constraint; the token
    // is consumed either way so it never falls through to the plain haystack.
    const auto takeFieldTerm = [&token](const QString &prefix, QStringList *terms) {
      if (!token.startsWith(prefix)) {
        return false;
      }
      const QString value = token.mid(prefix.size());
      if (!value.isEmpty()) {
        terms->append(value);
      }
      return true;
    };
    if (takeFieldTerm(QStringLiteral("title:"), &parsed.titleTerms)) {
      continue;
    }
    if (takeFieldTerm(QStringLiteral("notes:"), &parsed.notesTerms)) {
      continue;
    }
    if (takeFieldTerm(QStringLiteral("all:"), &parsed.allTerms)) {
      continue;
    }
    if (takeFieldTerm(QStringLiteral("related:"), &parsed.relatedTerms)) {
      continue;
    }
    parsed.plainTerms.append(token);
  }
  return parsed;
}

bool WatchlistModel::matchesParsedQuery(const MediaItem &s, const SearchQuery &query,
                                        const QStringList &relatedTitles) {
  if (query.isEmpty()) {
    return true;
  }
  const auto allContain = [](const QStringList &terms, const QString &haystack) {
    return std::all_of(terms.cbegin(), terms.cend(),
                       [&haystack](const QString &term) { return haystack.contains(term); });
  };

  // Plain words search the title only. Personal notes and the provider id are
  // reached through the explicit notes: or all: prefixes, so a stray word in a
  // note no longer pulls unrelated titles into the results.
  const QString titleHaystack = s.title.toCaseFolded();
  if (!allContain(query.plainTerms, titleHaystack)) {
    return false;
  }
  // `all:` is the explicit wide search: title, id, creator and notes.
  if (!query.allTerms.isEmpty()) {
    const QString everything =
        (s.title + " " + s.id + " " + s.creator + " " + s.notes).toCaseFolded();
    if (!allContain(query.allTerms, everything)) {
      return false;
    }
  }
  if (!allContain(query.titleTerms, titleHaystack)) {
    return false;
  }
  if (!allContain(query.notesTerms, s.notes.toCaseFolded())) {
    return false;
  }
  // `related:` reads only the watch order rows, so it finds a franchise sibling
  // (related:Example Series B -> Example Series A) without matching the notes or the
  // title itself.
  if (!allContain(query.relatedTerms, relatedTitles.join(QLatin1Char(' ')).toCaseFolded())) {
    return false;
  }
  return true;
}

bool WatchlistModel::matchesSearch(const MediaItem &s, const QString &query,
                                   const QStringList &relatedTitles) {
  return matchesParsedQuery(s, parseSearchQuery(query), relatedTitles);
}

QStringList WatchlistModel::relatedTitlesFor(const MediaItem &item) const {
  QStringList titles;
  const QString itemId = item.id.trimmed();
  const QString itemTitle = item.title.trimmed();
  for (const WatchOrderRecord &record : m_watchOrderRecords) {
    // Exact id or title only: a look-alike must not borrow a franchise order.
    const bool belongsToItem =
        (!itemId.isEmpty() && record.watchlistId.compare(itemId, Qt::CaseInsensitive) == 0) ||
        (!itemTitle.isEmpty() &&
         record.title.trimmed().compare(itemTitle, Qt::CaseInsensitive) == 0);
    if (!belongsToItem) {
      continue;
    }
    for (const WatchOrderStoredEntry &entry : record.entries) {
      if (entry.ignored) {
        continue;
      }
      for (const QString &title : {entry.node.titleEnglish, entry.node.titleRomaji}) {
        if (!title.trimmed().isEmpty()) {
          titles.append(title);
        }
      }
    }
  }
  return titles;
}

bool WatchlistModel::matchesSearchQuery(const MediaItem &s) const {
  if (m_searchQuery.relatedTerms.isEmpty()) {
    return matchesParsedQuery(s, m_searchQuery, QStringList());
  }
  return matchesParsedQuery(s, m_searchQuery, relatedTitlesFor(s));
}

bool WatchlistModel::matchesItem(const MediaItem &s) const {
  if (m_showLocalOnly && localFolderFor(s).isEmpty())
    return false;
  if (m_showAvailableAnywhere && !isAvailableAnywhere(s))
    return false;
  if (!matchesCategory(s, m_categoryFilter))
    return false;
  if (m_sortByRecentlyWatched && !isRecentlyWatched(s))
    return false;
  for (const QString &filterTag : m_tagFilters) {
    if (std::none_of(s.tags.cbegin(), s.tags.cend(), [&filterTag](const QString &tag) {
          return tag.toCaseFolded().contains(filterTag);
        }))
      return false;
  }
  if (m_filterNoTags && !s.tags.isEmpty())
    return false;
  if (m_playlistFilterEnabled &&
      !m_playlistFilterItemIds.contains(s.id.trimmed().toCaseFolded())) {
    return false;
  }
  return matchesSearchQuery(s);
}

bool WatchlistModel::matchesFilter(int sourceRow, const QStringList &) const {
  if (sourceRow < 0 || sourceRow >= m_allShows.size())
    return false;
  return matchesItem(m_allShows[sourceRow]);
}

QStringList WatchlistModel::matchedTitles() const {
  QStringList titles;
  titles.reserve(rowCount());
  for (int row = 0; row < rowCount(); ++row) {
    if (const MediaItem *item = showAt(row))
      titles.append(item->title);
  }
  return titles;
}
