#include "bookmarks/import/bookmarkcandidates.h"

#include <QRegularExpression>

#include <utility>

namespace {

QString extractImdbIdFromUrl(const QString &url) {
  static const QRegularExpression imdbRegex(R"(tt\d{7,10})",
                                            QRegularExpression::CaseInsensitiveOption);
  const auto match = imdbRegex.match(url);
  return match.hasMatch() ? match.captured(0).toLower() : QString();
}

void parseBookmarkTitleAndNotes(const QString &rawTitle, QString &cleanTitle, QString &notes) {
  cleanTitle = rawTitle.trimmed();
  notes.clear();

  static const QRegularExpression imdbWithParenRegex(
      R"(^(.*?)\s*(\((?:TV|\d{4}|[^)]*Series)[^)]*\))\s*(?:[-–—]\s*IMDb)?\s*(.*)$)",
      QRegularExpression::CaseInsensitiveOption);

  auto match = imdbWithParenRegex.match(cleanTitle);
  if (match.hasMatch() && !match.captured(1).trimmed().isEmpty()) {
    cleanTitle = match.captured(1).trimmed();
    QString trailing = match.captured(3).trimmed();
    if (trailing.startsWith(':')) {
      trailing = trailing.mid(1).trimmed();
    }
    if (!trailing.isEmpty()) {
      notes = std::move(trailing);
    }
    return;
  }

  static const QRegularExpression imdbOnlyRegex(R"(^(.*?)\s*[-–—]\s*IMDb\s*(.*)$)",
                                                QRegularExpression::CaseInsensitiveOption);

  auto imdbMatch = imdbOnlyRegex.match(cleanTitle);
  if (imdbMatch.hasMatch() && !imdbMatch.captured(1).trimmed().isEmpty()) {
    cleanTitle = imdbMatch.captured(1).trimmed();
    QString trailing = imdbMatch.captured(2).trimmed();
    if (trailing.startsWith(':')) {
      trailing = trailing.mid(1).trimmed();
    }
    notes = std::move(trailing);
    return;
  }

  static const QRegularExpression trailingNoteRegex(R"(^(.*?)\s*[-–—]\s+(\S.*)$)");

  auto noteMatch = trailingNoteRegex.match(cleanTitle);
  if (noteMatch.hasMatch() && !noteMatch.captured(1).trimmed().isEmpty()) {
    cleanTitle = noteMatch.captured(1).trimmed();
    notes = QStringLiteral("- ") + noteMatch.captured(2).trimmed();
  }

  // Strip dangling trailing dashes left over from provider bookmark titles (e.g. "Show -").
  static const QRegularExpression trailingDashRegex(R"(\s*[-–—]\s*$)");
  cleanTitle.remove(trailingDashRegex);
  cleanTitle = cleanTitle.trimmed();
}

} // namespace

QList<BookmarkCandidate> bookmarkCandidatesFromEntries(
    const QList<BookmarkEntry> &allEntries, const QStringList &scanFolders,
    const QSet<QString> &existingImdbIds, const QSet<QString> &ignoredImdbIds) {
  QList<BookmarkCandidate> results;
  QHash<QString, int> candidateByImdbId;

  for (const auto &entry : allEntries) {
    bool folderMatches = false;
    const QString lowerFolder = entry.folderLower;

    for (const QString &scanFolder : scanFolders) {
      const QString foldedScanFolder = scanFolder.trimmed().toCaseFolded();
      if (!foldedScanFolder.isEmpty() && lowerFolder.contains(foldedScanFolder)) {
        folderMatches = true;
        break;
      }
    }

    if (!folderMatches) {
      continue;
    }

    const QString id = extractImdbIdFromUrl(entry.url);
    if (id.isEmpty() || existingImdbIds.contains(id)) {
      continue;
    }

    const BookmarkSourceIdentity source{entry.profileId,
                                        entry.id,
                                        entry.parentId,
                                        entry.url,
                                        entry.title,
                                        entry.folderPath,
                                        entry.dateAdded,
                                        entry.unmodifiable,
                                        entry.unmodifiableKnown,
                                        entry.syncing,
                                        entry.syncingKnown};
    const auto existingCandidate = candidateByImdbId.constFind(id);
    if (existingCandidate != candidateByImdbId.cend()) {
      results[*existingCandidate].sources.append(source);
      continue;
    }

    QString cleanTitle;
    QString initialNotes;
    parseBookmarkTitleAndNotes(entry.title, cleanTitle, initialNotes);

    // Bookmark placement supplies the anime tag when the provider cannot.
    QStringList initialTags;
    if (lowerFolder.contains(QStringLiteral("anime"))) {
      initialTags.append(QStringLiteral("ANIME"));
    }

    BookmarkCandidate candidate{cleanTitle,
                                entry.url,
                                id,
                                entry.folderPath,
                                initialNotes,
                                initialTags,
                                static_cast<int>(results.size()),
                                entry.dateAdded,
                                ignoredImdbIds.contains(id),
                                {}};
    candidate.sources.append(source);
    candidateByImdbId.insert(id, results.size());
    results.append(std::move(candidate));
  }

  return results;
}
