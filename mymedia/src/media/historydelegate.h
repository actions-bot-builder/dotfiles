#pragma once

#include <common-qt/thumbnail_manager.h>
#include <common-qt/standard_list_item_delegate.h>

// Delegate for watch-history rows.

using ThumbnailManager = CommonUi::ThumbnailManager;

class HistoryItemDelegate : public CommonUi::StandardListItemDelegate {
  Q_OBJECT
public:
  explicit HistoryItemDelegate(ThumbnailManager *thumbMgr, QObject *parent = nullptr);

private:
  CommonUi::StandardListItemOptions extractOptions(const QStyleOptionViewItem &option,
                                                   const QModelIndex &index) const override;
  void paintSubtitle(QPainter *painter, const QRect &rect, const QFont &font,
                     const CommonUi::StandardListItemOptions &options,
                     const QModelIndex &index) const override;

  ThumbnailManager *m_thumbMgr;
};
