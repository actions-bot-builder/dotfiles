#pragma once

#include <common-qt/standard_list_item_delegate.h>

// Delegate for bookmark rows.

class BookmarkItemDelegate : public CommonUi::StandardListItemDelegate {
  Q_OBJECT
public:
  explicit BookmarkItemDelegate(QObject *parent = nullptr);

  CommonUi::StandardListItemOptions extractOptions(const QStyleOptionViewItem &option,
                                                   const QModelIndex &index) const override;
};
