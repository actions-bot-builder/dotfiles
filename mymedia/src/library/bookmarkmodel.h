#pragma once

#include <common-qt/chromium_bookmarks.h>
#include <common-qt/entity_list_model.h>

using BookmarkEntry = CommonUi::BookmarkItem;

class BookmarkModel : public CommonUi::EntityListModel<BookmarkEntry> {
public:
  enum Roles { TitleRole = Qt::UserRole + 1, UrlRole, FolderRole };

  explicit BookmarkModel(QObject *parent = nullptr);

  void setEntries(QList<BookmarkEntry> entries);
  void setFilter(const QString &query, bool searchTitle, bool searchUrl, bool searchPath);

  const BookmarkEntry *entryAt(int row) const { return entityAt(row); }

private:
  static QStandardItem *buildRow(const BookmarkEntry &entry);
};
