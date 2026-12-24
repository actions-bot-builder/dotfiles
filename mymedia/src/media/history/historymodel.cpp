#include "media/history/historymodel.h"
#include <common-qt/standard_list_item_delegate.h>
#include "core/settingsmanager.h"
#include <common-qt/media_filename_parser.h>
#include <common-qt/prelude.h>

// The view asks for roles of visible rows. Read them from the history snapshot
// so a large log needs only one entry and one row number per active path.
class HistoryModel::Rows : public QAbstractListModel {
public:
  using QAbstractListModel::QAbstractListModel;

  int rowCount(const QModelIndex &parent = {}) const override {
    return parent.isValid() ? 0 : m_active.size();
  }

  const HistoryEntry *entryAt(int row) const {
    if (row < 0 || row >= m_active.size())
      return nullptr;
    return &m_entries.at(m_active.at(row));
  }

  QVariant data(const QModelIndex &index, int role) const override {
    const HistoryEntry *entry = entryAt(index.row());
    if (!entry)
      return {};
    switch (role) {
    case Qt::DisplayRole:
    case Qt::EditRole:
    case FileNameRole: return entry->fileName;
    case PathRole: return entry->rawPath;
    case DirectoryRole:
    case CommonUi::SubtitleRole: return entry->directory;
    case ExistsRole: return entry->isTorrent || entry->exists;
    case IsIncompleteRole: return entry->isIncomplete;
    case IsTorrentRole: return entry->isTorrent;
    default: return {};
    }
  }

  const QList<HistoryEntry> &entries() const { return m_entries; }

  void replace(QList<HistoryEntry> entries, const QStringList &ignored, bool excludeMissing) {
    beginResetModel();
    m_entries = std::move(entries);
    m_active.clear();
    m_active.reserve(m_entries.size());
    for (qsizetype i = 0; i < m_entries.size(); ++i) {
      const auto &entry = m_entries.at(i);
      if ((!excludeMissing || entry.exists || entry.isTorrent) &&
          (entry.isTorrent || ignored.isEmpty() ||
           !SettingsManager::isPathIgnored(entry.rawPath, entry.directory, ignored))) {
        m_active.append(i);
      }
    }
    endResetModel();
  }

private:
  QList<HistoryEntry> m_entries;
  QList<int> m_active;
};

HistoryModel::HistoryModel(QObject *parent)
    : CommonUi::MultiTokenFilterProxyModel(parent), m_rows(new Rows(this)) {
  setSourceModel(m_rows);
  setSearchRoles({FileNameRole, PathRole, DirectoryRole});
}

const HistoryEntry *HistoryModel::entryAt(int row) const {
  return m_rows->entryAt(mapToSource(index(row, 0)).row());
}

const HistoryEntry *HistoryModel::entryForIndex(const QModelIndex &index) const {
  if (!index.isValid()) {
    return nullptr;
  }
  return entryAt(index.row());
}

void HistoryModel::setEntries(QList<HistoryEntry> entries) {
  QSet<QPair<QString, QString>> seen;
  entries.removeIf([&seen](const HistoryEntry &entry) {
    const auto size = seen.size();
    seen.insert({entry.rawPath, entry.fileName});
    return seen.size() == size;
  });
  m_rows->replace(std::move(entries), m_ignoredFolders, m_excludeMissing);
}

void HistoryModel::setIgnoredFolders(const QStringList &ignored) {
  QStringList normalized;
  for (const QString &f : ignored) {
    const QString norm = SettingsManager::normalizeFolderPath(f);
    if (!norm.isEmpty() && !normalized.contains(norm)) {
      normalized.append(norm);
    }
  }
  if (normalized != m_ignoredFolders) {
    m_ignoredFolders = std::move(normalized);
    rebuildActiveEntries();
  }
}

void HistoryModel::setExcludeMissing(bool exclude) {
  if (m_excludeMissing != exclude) {
    m_excludeMissing = exclude;
    rebuildActiveEntries();
  }
}

void HistoryModel::rebuildActiveEntries() {
  m_rows->replace(m_rows->entries(), m_ignoredFolders, m_excludeMissing);
}

void HistoryModel::setFilter(const QString &query) {
  setSearchText(query);
}

bool HistoryModel::checkIncompleteFiles() {
  QList<HistoryEntry> entries = m_rows->entries();
  bool changed = false;
  for (qsizetype i = 0; i < entries.size(); ++i) {
    if (!entries.at(i).isIncomplete)
      continue;
    QString path = entries.at(i).rawPath;
    if (CommonUi::MediaFilenameParser::resolveIncompleteDownload(path)) {
      auto &entry = entries[i];
      entry.rawPath = std::move(path);
      entry.isIncomplete = false;
      entry.exists = true;
      changed = true;
    }
  }
  if (changed)
    m_rows->replace(std::move(entries), m_ignoredFolders, m_excludeMissing);
  return changed;
}

QStringList HistoryModel::incompleteFilePaths() const {
  QStringList paths;
  for (const auto &entry : m_rows->entries()) {
    if (entry.isIncomplete) {
      paths.append(entry.rawPath);
    }
  }
  return paths;
}
