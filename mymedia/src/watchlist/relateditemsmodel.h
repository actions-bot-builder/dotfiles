#pragma once

#include "core/models.h"

#include <QAbstractListModel>
#include <QList>

class RelatedItemsModel : public QAbstractListModel {
  Q_OBJECT
public:
  enum Roles {
    SourceIdRole = Qt::UserRole + 1,
    SourceTitleRole,
    RelatedIdRole,
    TitleRole,
    TypeRole,
    ReleaseDateRole,
    PosterUrlRole,
    SourcePosterUrlRole,
  };

  explicit RelatedItemsModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

  void setItems(const QList<RelatedItem> &items);
  /// Drops every row for `relatedId`: a hidden title is hidden under all of
  /// the sources that relate to it, not only the row that was right-clicked.
  void removeRelatedId(const QString &relatedId);
  const RelatedItem *itemAt(int row) const;

private:
  QList<RelatedItem> m_items;
};
