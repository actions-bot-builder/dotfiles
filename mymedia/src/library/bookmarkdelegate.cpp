#include "library/bookmarkdelegate.h"
#include "library/bookmarkmodel.h"
#include "core/styles.h"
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
