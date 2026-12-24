#pragma once

#include <common-qt/chromium_bookmarks.h>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtGlobal>

// Candidate matching for local bookmark source files.

using BookmarkEntry = CommonUi::BookmarkItem;

struct BookmarkSourceIdentity {
  QString profileId;
  QString bookmarkId;
  QString parentId;
  QString url;
  QString title;
  QString folderPath;
  qint64 dateAdded = 0;
  bool unmodifiable = false;
  bool unmodifiableKnown = false;
  bool syncing = false;
  bool syncingKnown = false;
};

struct BookmarkCandidate {
  QString title;
  QString url;
  QString id;
  QString folder;
  QString notes;
  QStringList tags;
  int originalIndex = 0;
  qint64 dateAdded = 0;
  bool ignored = false;
  QList<BookmarkSourceIdentity> sources;
};

QList<BookmarkCandidate> bookmarkCandidatesFromEntries(
    const QList<BookmarkEntry> &allEntries, const QStringList &scanFolders,
    const QSet<QString> &existingImdbIds, const QSet<QString> &ignoredImdbIds = {});
