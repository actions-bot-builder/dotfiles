#pragma once

#include <common-qt/card_delegate.h>
#include <common-qt/interactive_card_delegate.h>
#include <common-qt/standard_list_item_delegate.h>

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

// Delegates drawing interactive showcase cards.

class ShowcaseInteractiveDelegate : public CommonUi::InteractiveCardDelegate {
  Q_OBJECT
public:
  enum ActionId { ActionPlay = 1, ActionPin, ActionDelete };

  explicit ShowcaseInteractiveDelegate(QObject *parent = nullptr);

  QVector<CommonUi::CardAction>
  actionAreas(const QStyleOptionViewItem &option,
              const QModelIndex &index) const override;
  QSize sizeHint(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override;
  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
};

class ShowcaseBaseCardDelegate : public CommonUi::BaseCardDelegate {
  Q_OBJECT
public:
  explicit ShowcaseBaseCardDelegate(QObject *parent = nullptr);

protected:
  CommonUi::CardDrawOptions
  extractOptions(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override;
};

QPixmap createSampleThumbnail(const QString &text, const QColor &bg);
