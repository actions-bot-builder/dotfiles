#include "bookmarks/view/bookmarkdelegate.h"
#include "bookmarks/view/bookmarkmodel.h"
#include "app/styles.h"
#include <QStyle>

BookmarkItemDelegate::BookmarkItemDelegate(QObject *parent)
    : CommonUi::StandardListItemDelegate(parent) {}

CommonUi::StandardListItemOptions
BookmarkItemDelegate::extractOptions(const QStyleOptionViewItem &option,
                                     const QModelIndex &index) const {
  auto options = baseOptions(option, index);
  if (options.isSelected)
    options.subtitleColor = themeColor(ColorRole::AccentText);
  return options;
}
