#pragma once

#include <QList>
#include <QString>

namespace CommonUi {

/// One URL from a Chromium-family bookmark file.
struct BookmarkItem {
  QString title;
  QString url;
  /// Folder path with " / " between levels; empty for a top-level bookmark.
  QString folderPath;
  /// Pre-folded copies, so a filter over thousands of entries does not
  /// re-case the same strings on every keystroke.
  QString titleLower;
  QString urlLower;
  QString folderLower;
  qint64 dateAdded = 0;
  /// Chrome's profile-local identity for this bookmark. Empty for older files
  /// or entries that did not carry an id; such entries cannot be deleted via
  /// the live Chrome bridge because a URL is not a unique bookmark identity.
  QString id;
  QString parentId;
  QString profileId;
  QString folderType;
  /// True when Chrome stores this bookmark in the account-backed model.
  bool syncing = false;
  bool syncingKnown = false;
  /// True when Chrome forbids modifications (managed or policy nodes).
  bool unmodifiable = false;
  bool unmodifiableKnown = false;
  /// Chrome's `dateLastUsed`, in Unix milliseconds; zero when never opened.
  qint64 dateLastUsed = 0;
};

/// Reader for the JSON bookmark files Chrome, Chromium, Brave, Edge and Vivaldi
/// write. The schema is the same across them: `roots` holds
/// bookmark_bar/other/synced trees whose nodes are folders or URLs.
class ChromiumBookmarks {
public:
  /// First existing bookmark file among the usual Brave/Chrome/Chromium config
  /// directories; empty when the user has none.
  static QString defaultBookmarksPath();

  /// Every URL in the file, in file order. Returns nothing for a missing or
  /// malformed file.
  static QList<BookmarkItem> load(const QString &jsonFilePath);
};

}
