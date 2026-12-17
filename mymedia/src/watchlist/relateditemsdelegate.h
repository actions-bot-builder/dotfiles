#pragma once

#include <QStyledItemDelegate>

class ImdbApi;

class RelatedItemsDelegate : public QStyledItemDelegate {
  Q_OBJECT
public:
  explicit RelatedItemsDelegate(ImdbApi *api, QObject *parent = nullptr);

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
  ImdbApi *m_api = nullptr;
};
