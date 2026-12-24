#pragma once

#include <QColor>
#include <QStyledItemDelegate>

// Delegate for related-items rows.

class CatalogueController;

class RelatedItemsDelegate : public QStyledItemDelegate {
  Q_OBJECT
public:
  explicit RelatedItemsDelegate(CatalogueController *catalogue, QObject *parent = nullptr);

  /// Text ink for a premiere row: aired rows use their own accent colour.
  static QColor premiereDetailColor(bool aired);

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
  CatalogueController *m_catalogue = nullptr;
};
