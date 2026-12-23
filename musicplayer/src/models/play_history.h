#pragma once

#include "track_item.h"

#include <QList>
#include <QString>

// Play history entries and persistence helpers.

struct PlayHistoryEntry {
  TrackItem track;
  QString playlistName;
};

class PlayHistory {
public:
  static constexpr int kLimit = 20;

  void record(const TrackItem &track, const QString &playlistName);
  void clear();

  const QList<PlayHistoryEntry> &entries() const { return m_entries; }
  int size() const { return m_entries.size(); }
  bool isEmpty() const { return m_entries.isEmpty(); }
  const PlayHistoryEntry *at(int index) const;

private:
  QList<PlayHistoryEntry> m_entries;
};
