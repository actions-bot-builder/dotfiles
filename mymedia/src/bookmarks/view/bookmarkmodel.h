#pragma once

#include <common-qt/chromium_bookmarks.h>
#include <common-qt/multi_token_filter_proxy_model.h>

using BookmarkEntry = CommonUi::BookmarkItem;

/// Filters bookmarks for the viewer. Entries live once in a QAbstractListModel;
/// roles are computed on demand instead of duplicated into a QStandardItem and
/// nine QVariants per row.
class BookmarkModel : public CommonUi::MultiTokenFilterProxyModel {
public:
  enum Roles { TitleRole = Qt::UserRole + 1, UrlRole, FolderRole };

  explicit BookmarkModel(QObject *parent = nullptr);

  void setEntries(QList<BookmarkEntry> entries);
  void setFilter(const QString &query, bool searchTitle, bool searchUrl, bool searchPath);

  const BookmarkEntry *entryAt(int row) const;

private:
  class Rows;
  Rows *m_rows = nullptr;
};
