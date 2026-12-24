#pragma once

#include "core/anilistmodels.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

/// Watch order state as the daemon computes it; this header has no ordering or
/// status logic of its own.
enum class WatchOrderSection { Main, SideStory, Alternative, Summary, Reading };

WatchOrderSection watchOrderSectionFromKey(const QString &key);

struct WatchOrderStoredEntry {
  AniListAnimeNode node;
  WatchOrderSection section = WatchOrderSection::Main;
  quint64 anchorId = 0;
  /// The daemon's NEW badge decision for this row.
  bool isNew = false;
  /// Watchlist item this related title was added as, when known.
  QString linkedWatchlistId;
  /// Manually marked watched when the entry has no watchlist item to read
  /// progress from.
  bool seen = false;
  /// The user excluded this row from the watch order (a bad AniList entry).
  /// Persisted in `WatchOrderRecord::overrides`, so an AniList refresh keeps
  /// it; the row stays visible so it can be un-ignored again.
  bool ignored = false;
  /// The row's season number inside its franchise (a split cour's second batch
  /// shares the season number of the first).
  int season = 0;
  bool seasonStarted = false;
  bool hasSeasonOverride = false;
  bool hasLinkOverride = false;
  QString statusState = {};
  QString statusText = {};
  int displayOrder = 0;
  /// Unwatched video rows before this one, resolved per row by the daemon.
  QStringList missingEarlier = {};
};

struct WatchOrderRecord {
  quint64 anilistId = 0;
  QString watchlistId;
  QString title;
  QDateTime lastCheckedAt;
  QJsonObject overrides;
  QList<WatchOrderStoredEntry> entries;
  /// Set once the user dragged a row: the saved order wins.
  bool manualOrder = false;
  int airedUnits = 0;
  QString continuation;
  QString mainWatchlistId;
  quint64 latestAiringAnilistId = 0;

  bool isEmpty() const { return entries.isEmpty(); }
  const WatchOrderStoredEntry *entryFor(quint64 id) const;
  WatchOrderStoredEntry *entryFor(quint64 id);
};

/// Titles to watch before `season`, as the daemon reports them per row. A movie
/// uses its own seasonless row; linked rows are never borrowed.
QStringList watchOrderPredecessors(const WatchOrderRecord &record, const QString &itemId,
                                   quint32 season);
