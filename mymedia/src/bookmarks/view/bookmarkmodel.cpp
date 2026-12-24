#include "bookmarks/view/bookmarkmodel.h"
#include "app/styles.h"

#include <common-qt/standard_list_item_delegate.h>

#include <QAbstractListModel>

#include <algorithm>
#include <utility>

class BookmarkModel::Rows : public QAbstractListModel {
public:
  using QAbstractListModel::QAbstractListModel;

  int rowCount(const QModelIndex &parent = {}) const override {
    return parent.isValid() ? 0 : m_entries.size();
  }

  const BookmarkEntry *entryAt(int row) const {
    return (row >= 0 && row < m_entries.size()) ? &m_entries.at(row) : nullptr;
  }

  QVariant data(const QModelIndex &index, int role) const override {
    const BookmarkEntry *entry = entryAt(index.row());
    if (!entry) {
      return {};
    }
    switch (role) {
    case Qt::DisplayRole:
    case BookmarkModel::TitleRole:
      return entry->title;
    case BookmarkModel::UrlRole:
      return entry->url;
    case BookmarkModel::FolderRole:
      return entry->folderPath;
    case CommonUi::SubtitleRole:
      return entry->url;
    case CommonUi::HeaderTrailingTextRole:
      return entry->folderPath;
    case CommonUi::SubtitleOnSecondLineRole:
      return true;
    case CommonUi::SubtitleColorRole:
      return themeColor(ColorRole::Accent);
    case CommonUi::TrailingColorRole:
      return themeColor(ColorRole::SecondaryText);
    default:
      return {};
    }
  }

  void setEntries(QList<BookmarkEntry> entries) {
    beginResetModel();
    m_entries = std::move(entries);
    endResetModel();
  }

private:
  QList<BookmarkEntry> m_entries;
};

BookmarkModel::BookmarkModel(QObject *parent)
    : CommonUi::MultiTokenFilterProxyModel(parent), m_rows(new Rows(this)) {
  setSourceModel(m_rows);
  setSearchRoles({TitleRole, UrlRole, FolderRole});
}

const BookmarkEntry *BookmarkModel::entryAt(int row) const {
  const QModelIndex source = mapToSource(index(row, 0));
  return source.isValid() ? m_rows->entryAt(source.row()) : nullptr;
}

void BookmarkModel::setEntries(QList<BookmarkEntry> entries) {
  std::stable_sort(entries.begin(), entries.end(),
                   [](const BookmarkEntry &left, const BookmarkEntry &right) {
                     return left.dateAdded > right.dateAdded;
                   });
  m_rows->setEntries(std::move(entries));
  setFilter(QString(), true, true, true);
}

void BookmarkModel::setFilter(const QString &query, bool searchTitle, bool searchUrl,
                              bool searchPath) {
  QList<int> roles;
  if (searchTitle)
    roles.append(TitleRole);
  if (searchUrl)
    roles.append(UrlRole);
  if (searchPath)
    roles.append(FolderRole);
  setSearchRoles(std::move(roles));
  setSearchText(query);
}
