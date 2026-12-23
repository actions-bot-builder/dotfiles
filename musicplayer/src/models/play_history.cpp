#include "play_history.h"

void PlayHistory::record(const TrackItem &track, const QString &playlistName) {
  if (track.filePath.isEmpty()) {
    return;
  }

  // Newest first, one row per file.
  for (int i = m_entries.size() - 1; i >= 0; --i) {
    if (m_entries.at(i).track.filePath == track.filePath) {
      m_entries.removeAt(i);
    }
  }
  m_entries.prepend({track, playlistName});

  while (m_entries.size() > kLimit) {
    m_entries.removeLast();
  }
}

void PlayHistory::clear() {
  m_entries.clear();
}

const PlayHistoryEntry *PlayHistory::at(int index) const {
  if (index < 0 || index >= m_entries.size()) {
    return nullptr;
  }
  return &m_entries.at(index);
}
