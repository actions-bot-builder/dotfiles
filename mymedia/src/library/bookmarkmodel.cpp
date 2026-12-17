#include "library/bookmarkmodel.h"
#include "core/styles.h"
#include <common-qt/standard_list_item_delegate.h>

#include <algorithm>

BookmarkModel::BookmarkModel(QObject *parent)
    : CommonUi::EntityListModel<BookmarkEntry>(parent) {
  setRowBuilder(&BookmarkModel::buildRow);
  setSearchRoles({TitleRole, UrlRole, FolderRole});
}

QStandardItem *BookmarkModel::buildRow(const BookmarkEntry &entry) {
  auto *row = new QStandardItem(entry.title);
  row->setData(entry.title, TitleRole);
  row->setData(entry.url, UrlRole);
  row->setData(entry.folderPath, FolderRole);
  row->setData(entry.url, CommonUi::SubtitleRole);
  row->setData(entry.folderPath, CommonUi::HeaderTrailingTextRole);
  row->setData(true, CommonUi::SubtitleOnSecondLineRole);
  row->setData(themeColor(ColorRole::Accent), CommonUi::SubtitleColorRole);
  row->setData(themeColor(ColorRole::SecondaryText), CommonUi::TrailingColorRole);
  return row;
}

void BookmarkModel::setEntries(QList<BookmarkEntry> entries) {
  std::stable_sort(entries.begin(), entries.end(),
                   [](const BookmarkEntry &left, const BookmarkEntry &right) {
                     return left.dateAdded > right.dateAdded;
                   });
  setEntities(std::move(entries));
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
