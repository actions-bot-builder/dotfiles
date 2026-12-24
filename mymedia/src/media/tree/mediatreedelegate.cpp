#include "media/tree/mediatreedelegate.h"
#include <common-qt/widgets.h>
#include <common-qt/ui.h>
#include "media/tree/mediatreemodel.h"
#include "app/styles.h"
#include <common-qt/thumbnail_manager.h>

MediaTreeDelegate::MediaTreeDelegate(ThumbnailManager *thumbMgr, QObject *parent)
    : QStyledItemDelegate(parent), m_thumbMgr(thumbMgr) {}

QSize MediaTreeDelegate::sizeHint(const QStyleOptionViewItem &option,
                                  const QModelIndex &index) const {
  const bool isMedia = index.data(MediaTreeModel::IsMediaRole).toBool();
  QSize base = QStyledItemDelegate::sizeHint(option, index);
  base.setHeight(isMedia ? 20 : 32);
  return base;
}

void MediaTreeDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                              const QModelIndex &index) const {
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);

  const auto highlightTerms = [this](const QString &field) {
    return m_highlighter ? m_highlighter->termsForField(field) : CommonUi::HighlightTerms{};
  };

  const bool hasFocus =
      option.widget && (option.widget->hasFocus() || (option.widget->parentWidget() &&
                                                      option.widget->parentWidget()->hasFocus()));
  const bool isSelected = (option.state & QStyle::State_Selected);
  const bool isHovered = (option.state & QStyle::State_MouseOver);
  const bool isMedia = index.data(MediaTreeModel::IsMediaRole).toBool();
  const bool isTopFolder = index.data(MediaTreeModel::IsTopFolderRole).toBool();
  const bool isIncomplete = index.data(MediaTreeModel::IsIncompleteRole).toBool();
  const bool isLastPlayed = index.data(MediaTreeModel::IsLastPlayedRole).toBool();
  const QString name = index.data(Qt::DisplayRole).toString();

  QRect rect = option.rect;

  // One bar for the whole row, indentation included: the tree paints a strip of
  // its own behind the branch area, and a cell fill on top of it would be a
  // second rectangle with its own corners.
  if (isSelected || isHovered) {
    CommonUi::paintTreeRowBar(painter, option,
                              themeColor(isSelected ? (hasFocus ? ColorRole::Selection
                                                                : ColorRole::InactiveSelection)
                                                    : ColorRole::ElevatedSurface));
  }

  int left = rect.left() + 2;

  if (!isMedia) {
    const int frameW = 46;
    const int frameH = 28;
    QRect frameRect(left, rect.top() + (rect.height() - frameH) / 2, frameW, frameH);

    QIcon decIcon = index.data(Qt::DecorationRole).value<QIcon>();
    if (!decIcon.isNull()) {
      decIcon.paint(painter, frameRect, Qt::AlignCenter);
    }

    left = frameRect.right() + 8;

    QFont folderFont = option.font;
    folderFont.setPointSize(10);
    folderFont.setBold(true);
    painter->setFont(folderFont);
    const QColor folderColor = themeColor(ColorRole::PrimaryText);

    QFontMetrics fm(folderFont);
    const int folderIconSize = 13;

    int maxNameWidth = rect.right() - left - folderIconSize - 8;
    const QString fullPath =
        isTopFolder ? index.data(MediaTreeModel::FullPathRole).toString() : QString();
    if (isTopFolder && !fullPath.isEmpty()) {
      maxNameWidth = std::min(maxNameWidth, std::max(120, (rect.width() - left) / 3));
    }

    const QString elided = fm.elidedText(name, Qt::ElideRight, std::max(10, maxNameWidth));
    const int textW = fm.horizontalAdvance(elided);

    QRect textRect(left, rect.top(), textW, rect.height());
    CommonUi::Text::drawHighlightedText(painter, textRect, Qt::AlignLeft | Qt::AlignVCenter,
                                       elided, highlightTerms(CommonUi::SearchField::Title),
                                       folderColor);

    QRect folderIconRect(textRect.right() + 5, rect.top() + (rect.height() - folderIconSize) / 2,
                         folderIconSize, folderIconSize);
    QIcon folderIcon =
        CommonUi::Icons::themeIcon({QStringLiteral("folder")}, QStyle::SP_DirIcon);
    folderIcon.paint(painter, folderIconRect, Qt::AlignCenter);

    if (isTopFolder && !fullPath.isEmpty()) {
      const int pathLeft = folderIconRect.right() + 8;
      const int pathWidth = rect.right() - pathLeft - 6;
      if (pathWidth > 20) {
        QFont pathFont = option.font;
        pathFont.setPointSize(8);
        pathFont.setBold(false);
        painter->setFont(pathFont);
        const QColor pathColor = isSelected ? themeColor(ColorRole::AccentText)
                                            : themeColor(ColorRole::DimText);

        QFontMetrics fmPath(pathFont);
        const QString elidedPath = fmPath.elidedText(fullPath, Qt::ElideMiddle, pathWidth);
        QRect pathRect(pathLeft, rect.top(), pathWidth, rect.height());
        CommonUi::Text::drawHighlightedText(painter, pathRect, Qt::AlignLeft | Qt::AlignVCenter,
                                           elidedPath,
                                           highlightTerms(CommonUi::SearchField::Subtitle), pathColor);
      }
    }
  } else {
    const int fileIconSize = 14;
    QRect iconRect(left, rect.top() + (rect.height() - fileIconSize) / 2, fileIconSize,
                   fileIconSize);
    QIcon fileIcon = isLastPlayed ? CommonUi::Icons::play()
                                  : CommonUi::Icons::video();
    fileIcon.paint(painter, iconRect, Qt::AlignCenter);

    left = iconRect.right() + 6;

    QFont fileFont = option.font;
    fileFont.setPointSize(10);
    fileFont.setBold(isLastPlayed);
    painter->setFont(fileFont);

    if (isLastPlayed) {
      painter->setPen(isSelected ? themeColor(ColorRole::PrimaryText)
                                 : themeColor(ColorRole::Accent));
    } else if (isIncomplete) {
      painter->setPen(CommonUi::themeColor(CommonUi::ColorRole::Orange));
    } else {
      painter->setPen(isSelected ? themeColor(ColorRole::PrimaryText)
                                 : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
    }

    QFontMetrics fm(fileFont);
    const int qbIconSize = 14;
    const int maxTextWidth =
        isIncomplete ? (rect.right() - left - qbIconSize - 8) : (rect.right() - left - 4);

    const QString elided = fm.elidedText(name, Qt::ElideRight, std::max(10, maxTextWidth));
    const int textW = fm.horizontalAdvance(elided);
    QRect textRect(left, rect.top(), textW, rect.height());
    CommonUi::Text::drawHighlightedText(painter, textRect, Qt::AlignLeft | Qt::AlignVCenter,
                                       elided, highlightTerms(CommonUi::SearchField::Title),
                                       painter->pen().color());

    if (isIncomplete) {
      QRect qbIconRect(textRect.right() + 6, rect.top() + (rect.height() - qbIconSize) / 2,
                       qbIconSize, qbIconSize);
      QIcon qbIcon = CommonUi::Icons::themeIcon({QStringLiteral("qbittorrent")});
      if (!qbIcon.isNull()) {
        qbIcon.paint(painter, qbIconRect, Qt::AlignCenter);
      }
    }
  }  painter->restore();

  if (isSelected || isHovered) {
    // The bar covered the arrow the tree drew before this delegate ran.
    CommonUi::paintTreeBranch(painter, option, index);
  }
}
