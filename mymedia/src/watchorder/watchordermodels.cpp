#include "watchorder/watchordermodels.h"

const WatchOrderStoredEntry *WatchOrderRecord::entryFor(quint64 id) const {
  for (const WatchOrderStoredEntry &entry : entries) {
    if (entry.node.id == id) {
      return &entry;
    }
  }
  return nullptr;
}

WatchOrderStoredEntry *WatchOrderRecord::entryFor(quint64 id) {
  for (WatchOrderStoredEntry &entry : entries) {
    if (entry.node.id == id) {
      return &entry;
    }
  }
  return nullptr;
}

QStringList watchOrderPredecessors(const WatchOrderRecord &record, const QString &itemId,
                                   quint32 season) {
  QStringList missing;
  const auto collect = [&missing](const WatchOrderStoredEntry &entry) {
    for (const QString &title : entry.missingEarlier) {
      if (!missing.contains(title)) {
        missing.append(title);
      }
    }
  };
  bool seasonRowFound = false;
  for (const WatchOrderStoredEntry &entry : record.entries) {
    if (!entry.ignored && season > 0 && entry.season == static_cast<int>(season)) {
      seasonRowFound = true;
      collect(entry);
    }
  }
  if (seasonRowFound) {
    return missing;
  }
  for (const WatchOrderStoredEntry &entry : record.entries) {
    if (!entry.ignored && entry.season == 0 && !entry.linkedWatchlistId.isEmpty() &&
        entry.linkedWatchlistId.compare(itemId, Qt::CaseInsensitive) == 0) {
      collect(entry);
    }
  }
  return missing;
}

WatchOrderSection watchOrderSectionFromKey(const QString &key) {
  if (key == QStringLiteral("side")) {
    return WatchOrderSection::SideStory;
  }
  if (key == QStringLiteral("alternative")) {
    return WatchOrderSection::Alternative;
  }
  if (key == QStringLiteral("summary")) {
    return WatchOrderSection::Summary;
  }
  if (key == QStringLiteral("reading")) {
    return WatchOrderSection::Reading;
  }
  return WatchOrderSection::Main;
}
