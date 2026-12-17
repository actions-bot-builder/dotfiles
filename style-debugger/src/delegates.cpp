#include "delegates.h"
#include <common-qt/ui.h>


#include <common-qt/widgets.h>

QPixmap createSampleThumbnail(const QString &text, const QColor &bg) {
  QPixmap pm(120, 80);
  pm.fill(bg);
  QPainter painter(&pm);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  QFont font = painter.font();
  font.setPointSize(9);
  font.setBold(true);
  painter.setFont(font);
  painter.drawText(pm.rect(), Qt::AlignCenter, text);
  return pm;
}

ShowcaseInteractiveDelegate::ShowcaseInteractiveDelegate(QObject *parent)
    : CommonUi::InteractiveCardDelegate(parent) {}

QSize ShowcaseInteractiveDelegate::sizeHint(const QStyleOptionViewItem &,
                                            const QModelIndex &) const {
  return QSize(240, 52);
}

QVector<CommonUi::CardAction>
ShowcaseInteractiveDelegate::actionAreas(const QStyleOptionViewItem &option,
                                         const QModelIndex &index) const {
  QVector<CommonUi::CardAction> areas;
  if (!index.isValid()) {
    return areas;
  }
  const QRect cell = option.rect.adjusted(4, 2, -4, -2);
  const int btnHeight = 24;

  const QRect playRect(cell.right() - 56, cell.top() + (cell.height() - btnHeight) / 2, 52,
                       btnHeight);
  areas.append({playRect, ActionPlay, QStringLiteral("Play Item"), Qt::PointingHandCursor});

  const QRect pinRect(playRect.left() - 32, cell.top() + (cell.height() - btnHeight) / 2, 28,
                      btnHeight);
  areas.append({pinRect, ActionPin, QStringLiteral("Toggle Pin"), Qt::PointingHandCursor});

  const QRect delRect(pinRect.left() - 32, cell.top() + (cell.height() - btnHeight) / 2, 28,
                      btnHeight);
  areas.append({delRect, ActionDelete, QStringLiteral("Remove Item"), Qt::PointingHandCursor});

  return areas;
}

void ShowcaseInteractiveDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                        const QModelIndex &index) const {
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);

  const QRect cell = option.rect.adjusted(4, 2, -4, -2);
  const bool selected = option.state & QStyle::State_Selected;
  const bool hovered = option.state & QStyle::State_MouseOver;

  QColor bgColor =
      selected ? CommonUi::themeColor(CommonUi::ColorRole::Selection)
               : (hovered ? CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface) : CommonUi::themeColor(CommonUi::ColorRole::Surface));
  painter->setBrush(bgColor);
  painter->setPen(selected ? CommonUi::themeColor(CommonUi::ColorRole::Accent)
                           : CommonUi::themeColor(CommonUi::ColorRole::Border));
  painter->drawRoundedRect(cell, 4, 4);

  const QColor stripe = index.row() % 2 == 0 ? CommonUi::themeColor(CommonUi::ColorRole::Success)
                                             : CommonUi::themeColor(CommonUi::ColorRole::Accent);
  painter->setBrush(stripe);
  painter->setPen(Qt::NoPen);
  painter->drawRoundedRect(QRect(cell.left(), cell.top() + 2, 4, cell.height() - 4), 2, 2);

  const QRect thumb(cell.left() + 8, cell.top() + 8, 50, 36);
  painter->setBrush(CommonUi::themeColor(CommonUi::ColorRole::Surface));
  painter->setPen(CommonUi::themeColor(CommonUi::ColorRole::Border));
  painter->drawRoundedRect(thumb, 3, 3);
  painter->setPen(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
  QFont thumbFont = option.font;
  thumbFont.setPointSize(7);
  painter->setFont(thumbFont);
  painter->drawText(thumb, Qt::AlignCenter, QStringLiteral("MEDIA"));

  const int left = thumb.right() + 8;
  const int right = cell.right() - 130;
  const QRect titleRect(left, cell.top() + 6, std::max(20, right - left), 20);
  const QRect subRect(left, titleRect.bottom() + 2, std::max(20, right - left), 18);

  QFont titleFont = option.font;
  titleFont.setPointSize(10);
  titleFont.setBold(true);
  painter->setFont(titleFont);
  painter->setPen(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                    index.data(Qt::DisplayRole).toString());

  QFont subFont = option.font;
  subFont.setPointSize(8);
  painter->setFont(subFont);
  painter->setPen(CommonUi::themeColor(CommonUi::ColorRole::Accent));
  painter->drawText(subRect, Qt::AlignLeft | Qt::AlignVCenter,
                    QStringLiteral("Card Row %1  •  Interactive Area").arg(index.row()));

  const QVector<CommonUi::CardAction> actions = actionAreas(option, index);
  for (const auto &act : actions) {
    const bool btnHovered = (hoveredIndex() == index && hoveredActionId() == act.actionId);
    QColor btnBg = btnHovered ? CommonUi::themeColor(CommonUi::ColorRole::Selection)
                              : CommonUi::themeColor(CommonUi::ColorRole::FocusedSurface);
    QColor btnBorder = btnHovered ? CommonUi::themeColor(CommonUi::ColorRole::Accent)
                                  : CommonUi::themeColor(CommonUi::ColorRole::Border);
    painter->setBrush(btnBg);
    painter->setPen(btnBorder);
    painter->drawRoundedRect(act.rect, 3, 3);

    painter->setPen(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
    QFont btnFont = option.font;
    btnFont.setPointSize(8);
    btnFont.setBold(true);
    painter->setFont(btnFont);

    QIcon icon;
    if (act.actionId == ActionPlay) {
      icon = CommonUi::Icons::play();
    } else if (act.actionId == ActionPin) {
      icon = CommonUi::Icons::pin();
    } else if (act.actionId == ActionDelete) {
      icon = CommonUi::Icons::remove();
    }
    if (!icon.isNull()) {
      painter->save();
      icon.paint(painter, act.rect, Qt::AlignCenter);
      painter->restore();
    }
  }

  painter->restore();
}

ShowcaseBaseCardDelegate::ShowcaseBaseCardDelegate(QObject *parent)
    : CommonUi::BaseCardDelegate(parent) {}

CommonUi::CardDrawOptions
ShowcaseBaseCardDelegate::extractOptions(const QStyleOptionViewItem &option,
                                         const QModelIndex &index) const {
  CommonUi::CardDrawOptions opts;
  opts.title = index.data(Qt::DisplayRole).toString();
  opts.subtitle = QStringLiteral("BaseCard subtitle • Season %1").arg(index.row() + 1);
  opts.isSelected = (option.state & QStyle::State_Selected);
  opts.isHovered = (option.state & QStyle::State_MouseOver);
  opts.stripeColor = (index.row() % 2 == 0) ? CommonUi::themeColor(CommonUi::ColorRole::Success)
                                            : CommonUi::themeColor(CommonUi::ColorRole::Warning);
  opts.badgeText = (index.row() % 2 == 0) ? QStringLiteral("ACTIVE") : QStringLiteral("PENDING");
  opts.badgeColor = (index.row() % 2 == 0) ? CommonUi::themeColor(CommonUi::ColorRole::Success)
                                           : CommonUi::themeColor(CommonUi::ColorRole::Error);
  opts.showPin = (index.row() == 0);
  opts.showAction = true;
  opts.actionText = QStringLiteral("Open");
  QRect cell = option.rect.adjusted(2, 1, -2, -1);
  opts.actionRect = QRect(cell.right() - 58, cell.top() + (cell.height() - 22) / 2, 50, 22);
  opts.placeholderText = QStringLiteral("CARD");
  return opts;
}
