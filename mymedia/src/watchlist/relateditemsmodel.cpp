#include "watchlist/relateditemsmodel.h"

RelatedItemsModel::RelatedItemsModel(QObject *parent) : QAbstractListModel(parent) {}

int RelatedItemsModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : static_cast<int>(m_items.size());
}

QVariant RelatedItemsModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size()) {
    return {};
  }
  const RelatedItem &item = m_items.at(index.row());
  switch (role) {
  case SourceIdRole:
    return item.sourceId;
  case SourceTitleRole:
    return item.sourceTitle;
  case RelatedIdRole:
    return item.id;
  case TitleRole:
    return item.title;
  case TypeRole:
    return item.type;
  case ReleaseDateRole:
    return item.releaseDate;
  case PosterUrlRole:
    return item.posterUrl;
  case SourcePosterUrlRole:
    return item.sourcePosterUrl;
  case Qt::ToolTipRole:
    return item.type.trimmed().isEmpty() ? item.title
                                         : QStringLiteral("%1 · %2").arg(item.title, item.type);
  default:
    return {};
  }
}

void RelatedItemsModel::setItems(const QList<RelatedItem> &items) {
  beginResetModel();
  m_items = items;
  endResetModel();
}

void RelatedItemsModel::removeRelatedId(const QString &relatedId) {
  if (relatedId.isEmpty()) {
    return;
  }
  for (int row = m_items.size() - 1; row >= 0; --row) {
    if (m_items.at(row).id != relatedId) {
      continue;
    }
    beginRemoveRows(QModelIndex(), row, row);
    m_items.removeAt(row);
    endRemoveRows();
  }
}

const RelatedItem *RelatedItemsModel::itemAt(int row) const {
  if (row < 0 || row >= m_items.size()) {
    return nullptr;
  }
  return &m_items.at(row);
}
