#include "common-qt/card_delegate.h"
#include "common-qt/icons.h"
#include "common-qt/theme.h"

#include <QFontMetrics>
#include <QPainter>

namespace CommonUi {

void paintCardBadge(QPainter *painter, const QRect &rect, const QFont &font,
                   const QString &text, const QColor &background,
                   const QColor &border, const QColor &textColor) {
  painter->save();
  painter->setFont(font);
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(background);
  painter->setPen(border.isValid() && border.alpha() > 0 ? QPen(border) : QPen(Qt::NoPen));
  painter->drawRoundedRect(rect, rect.height() / 2.0, rect.height() / 2.0);
  painter->setPen(textColor);
  painter->drawText(rect, Qt::AlignCenter, text);
  painter->restore();
}

BaseCardDelegate::BaseCardDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

int BaseCardDelegate::cardHeight(const QModelIndex &) const {
  return 48;
}

int BaseCardDelegate::thumbnailWidth(const QModelIndex &) const {
  return 36;
}

int BaseCardDelegate::thumbnailHeight(const QModelIndex &) const {
  return 44;
}

QSize BaseCardDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const {
  return QSize(200, cardHeight(index));
}

void BaseCardDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                             const QModelIndex &index) const {
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);

  const CardDrawOptions opts = extractOptions(option, index);

  QRect rect = option.rect.adjusted(2, 1, -2, -1);

  QColor bgColor = opts.customBg.isValid()
                       ? opts.customBg
                       : (opts.isSelected ? themeColor(ColorRole::Selection)
                                          : (opts.isHovered ? themeColor(ColorRole::ElevatedSurface)
                                                            : themeColor(ColorRole::Surface)));

  painter->setBrush(bgColor);
  painter->setPen(Qt::NoPen);
  painter->drawRoundedRect(rect, 4, 4);
  if (opts.customBorder.isValid() && opts.customBorder.alpha() > 0) {
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(opts.customBorder));
    painter->drawRoundedRect(rect.adjusted(0, 0, -1, -1), 4, 4);
  }

  if (opts.stripeColor.isValid()) {
    painter->setBrush(opts.stripeColor);
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(QRect(rect.left(), rect.top() + 2, 4, rect.height() - 4), 2, 2);
  }

  int left = rect.left() + 8;
  const int thumbW = thumbnailWidth(index);
  const int thumbH = thumbnailHeight(index);

  if (thumbW > 0 && thumbH > 0) {
    QRect thumbRect(left, rect.top() + (rect.height() - thumbH) / 2, thumbW, thumbH);
    if (!opts.thumbnail.isNull()) {
      if (opts.isDimmed) {
        painter->save();
        painter->setOpacity(0.45);
        painter->drawPixmap(thumbRect, opts.thumbnail);
        painter->restore();
      } else {
        painter->drawPixmap(thumbRect, opts.thumbnail);
      }
    } else if (!opts.placeholderText.isEmpty()) {
      painter->setBrush(themeColor(ColorRole::WindowBackground));
      painter->setPen(Qt::NoPen);
      painter->drawRoundedRect(thumbRect, 2, 2);

      QFont f = option.font;
      f.setPointSize(7);
      painter->setFont(f);
      painter->setPen(themeColor(ColorRole::SecondaryText));
      painter->drawText(thumbRect, Qt::AlignCenter, opts.placeholderText);
    }
    left = thumbRect.right() + 8;
  }

  int right = rect.right() - 8;

  if (opts.showPin) {
    constexpr int kPinSize = 14;
    const QRect pinRect(right - kPinSize, rect.center().y() - kPinSize / 2, kPinSize, kPinSize);
    painter->save();
    Icons::pin().paint(painter, pinRect, Qt::AlignCenter);
    painter->restore();
    right -= (kPinSize + 6);
  }

  if (opts.showAction && opts.actionRect.isValid() && !opts.actionText.isEmpty()) {
    painter->setBrush(opts.isSelected ? themeColor(ColorRole::SelectionHover)
                                      : themeColor(ColorRole::FocusedSurface));
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(opts.actionRect, 4, 4);

    QFont btnFont = option.font;
    btnFont.setPointSize(8);
    btnFont.setBold(true);
    painter->setFont(btnFont);
    painter->setPen(themeColor(ColorRole::PrimaryText));
    painter->drawText(opts.actionRect, Qt::AlignCenter, opts.actionText);

    right = opts.actionRect.left() - 6;
  }

  QRect contentRect = rect;
  contentRect.setLeft(left);
  contentRect.setRight(right);

  QFont titleFont = option.font;
  titleFont.setPointSize(10);
  titleFont.setBold(true);

  QFont subFont = option.font;
  subFont.setPointSize(8);

  QRect titleRect = contentRect;
  titleRect.setHeight(contentRect.height() / 2);

  QRect subRect = contentRect;
  subRect.setTop(titleRect.bottom());
  subRect.setHeight(contentRect.height() - titleRect.height());

  painter->setFont(titleFont);
  painter->setPen(opts.customTitleColor.isValid() ? opts.customTitleColor
                                                  : themeColor(ColorRole::PrimaryText));

  QFontMetrics fmTitle(titleFont);
  painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                    fmTitle.elidedText(opts.title, Qt::ElideRight, titleRect.width()));

  painter->setFont(subFont);
  painter->setPen(
      opts.customSubtitleColor.isValid()
          ? opts.customSubtitleColor
          : (opts.isSelected ? themeColor(ColorRole::AccentText) : themeColor(ColorRole::Accent)));

  QFontMetrics fmSub(subFont);
  const int subTextWidth = fmSub.horizontalAdvance(opts.subtitle);
  const int availableSubWidth = subRect.width();

  QRect subTextRect = subRect;
  if (!opts.badgeText.isEmpty()) {
    QFont badgeFont = subFont;
    badgeFont.setBold(true);
    QFontMetrics fmBadge(badgeFont);
    const int badgeWidth = fmBadge.horizontalAdvance(opts.badgeText) + 8;

    subTextRect.setWidth(
        std::min(subTextWidth + 4, std::max(0, availableSubWidth - badgeWidth - 6)));

    QRect badgeRect = subRect;
    badgeRect.setLeft(subTextRect.right() + 6);
    badgeRect.setWidth(std::min(badgeWidth, availableSubWidth - badgeRect.left()));

    painter->setFont(badgeFont);
    painter->setPen(opts.badgeTextColor);
    painter->setBrush(opts.badgeColor.isValid() ? opts.badgeColor : themeColor(ColorRole::Accent));
    painter->drawRoundedRect(QRect(badgeRect.left(),
                                   badgeRect.top() + (badgeRect.height() - 16) / 2,
                                   badgeRect.width(), 16),
                             3, 3);
    painter->drawText(badgeRect, Qt::AlignCenter, opts.badgeText);
    painter->setFont(subFont);
    painter->setPen(opts.customSubtitleColor.isValid()
                        ? opts.customSubtitleColor
                        : (opts.isSelected ? themeColor(ColorRole::AccentText)
                                           : themeColor(ColorRole::Accent)));
  }

  painter->drawText(subTextRect, Qt::AlignLeft | Qt::AlignVCenter,
                    fmSub.elidedText(opts.subtitle, Qt::ElideRight, subTextRect.width()));

  painter->restore();
}

}
