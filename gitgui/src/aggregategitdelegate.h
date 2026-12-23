#pragma once

#include "aggregategitmodel.h"

#include <common-qt/standard_list_item_delegate.h>

// Delegate for the aggregate cross-repository change list.

class AggregateGitItemDelegate : public CommonUi::StandardListItemDelegate {
  Q_OBJECT
public:
  using CommonUi::StandardListItemDelegate::StandardListItemDelegate;

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;

protected:
  CommonUi::StandardListItemOptions extractOptions(const QStyleOptionViewItem &option,
                                                    const QModelIndex &index) const override;
};
