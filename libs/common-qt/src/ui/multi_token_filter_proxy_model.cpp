#include "common-qt/multi_token_filter_proxy_model.h"

#include "common-qt/model_utils.h"

namespace CommonUi {

MultiTokenFilterProxyModel::MultiTokenFilterProxyModel(QObject *parent)
    : QSortFilterProxyModel(parent) {
  setDynamicSortFilter(true);
}

void MultiTokenFilterProxyModel::setSearchRoles(QList<int> roles) {
  if (roles == m_searchRoles) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
#endif
  m_searchRoles = std::move(roles);
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidateFilter();
#endif
}

void MultiTokenFilterProxyModel::setSearchText(const QString &query) {
  if (query == m_searchText) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
#endif
  m_searchText = query;
  m_tokens = ModelUtils::searchTokens(query);
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidateFilter();
#endif
}

void MultiTokenFilterProxyModel::setRowPredicate(RowPredicate predicate) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
#endif
  m_rowPredicate = std::move(predicate);
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidateFilter();
#endif
}

void MultiTokenFilterProxyModel::setCategoryPredicate(CategoryPredicate predicate) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
#endif
  m_categoryPredicate = std::move(predicate);
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidateFilter();
#endif
}

void MultiTokenFilterProxyModel::setEditable(bool editable) {
  m_editable = editable;
}

Qt::ItemFlags
MultiTokenFilterProxyModel::flags(const QModelIndex &index) const {
  if (!index.isValid()) {
    return QSortFilterProxyModel::flags(index);
  }
  Qt::ItemFlags itemFlags = QSortFilterProxyModel::flags(index);
  if (!m_editable) {
    itemFlags &= ~Qt::ItemIsEditable;
  }
  return itemFlags;
}

bool MultiTokenFilterProxyModel::filterAcceptsRow(
    int sourceRow, const QModelIndex &sourceParent) const {
  if (!sourceModel()) return false;
  const QModelIndex row = sourceModel()->index(sourceRow, 0, sourceParent);
  if (m_categoryPredicate && !m_categoryPredicate(sourceRow, row)) return false;
  if (m_rowPredicate) return m_rowPredicate(sourceRow, row, m_tokens);
  if (m_searchRoles.isEmpty()) return false;
  if (m_tokens.isEmpty()) return true;

  for (const QString &token : m_tokens) {
    bool found = false;
    for (const int role : m_searchRoles) {
      if (row.data(role).toString().toCaseFolded().contains(token)) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return true;
}

}