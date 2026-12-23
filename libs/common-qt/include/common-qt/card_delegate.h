#pragma once

#include <QColor>
#include <QPixmap>
#include <QStyledItemDelegate>

#include "common-qt/theme.h"

namespace CommonUi {

/// Draws a compact rounded text badge inside a card.
void paintCardBadge(QPainter *painter, const QRect &rect, const QFont &font,
                   const QString &text, const QColor &background,
                   const QColor &border, const QColor &textColor);

struct CardDrawOptions {
  QString title;
  QString subtitle;
  QPixmap thumbnail;
  QString placeholderText;

  bool isSelected = false;
  bool isHovered = false;
  bool isDimmed = false;

  QColor customBg;
  QColor customBorder;
  QColor customTitleColor;
  QColor customSubtitleColor;

  QColor stripeColor;
  QString badgeText;
  QColor badgeColor;
  QColor badgeTextColor = themeColor(ColorRole::PrimaryText);

  bool showPin = false;
  bool showAction = false;
  QString actionText;
  QRect actionRect;
};

class BaseCardDelegate : public QStyledItemDelegate {
  Q_OBJECT
public:
  explicit BaseCardDelegate(QObject *parent = nullptr);

  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;

protected:
  virtual CardDrawOptions extractOptions(const QStyleOptionViewItem &option,
                                         const QModelIndex &index) const = 0;
  virtual int cardHeight(const QModelIndex &index) const;
  virtual int thumbnailWidth(const QModelIndex &index) const;
  virtual int thumbnailHeight(const QModelIndex &index) const;
};

}
