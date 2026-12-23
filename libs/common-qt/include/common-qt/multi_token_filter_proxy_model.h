#pragma once

#include <QSortFilterProxyModel>
#include <QStringList>

#include <functional>

namespace CommonUi {

/// Filters rows when every query token appears in at least one configured role.
class MultiTokenFilterProxyModel : public QSortFilterProxyModel {
  Q_OBJECT
public:
  using RowPredicate =
      std::function<bool(int, const QModelIndex &, const QStringList &)>;
  /// A category filter that runs before the token search (an app-specific
  /// "only local" or "only available" switch).
  using CategoryPredicate = std::function<bool(int sourceRow, const QModelIndex &)>;
  explicit MultiTokenFilterProxyModel(QObject *parent = nullptr);

  void setSearchRoles(QList<int> roles);
  void setSearchText(const QString &query);
  void setRowPredicate(RowPredicate predicate);
  void setCategoryPredicate(CategoryPredicate predicate);
  QString searchText() const { return m_searchText; }

  int matchedCount() const { return rowCount(); }
  int totalCount() const { return sourceModel() ? sourceModel()->rowCount() : 0; }

  void setEditable(bool editable);
  bool isEditable() const { return m_editable; }

  Qt::ItemFlags flags(const QModelIndex &index) const override;

protected:
  bool filterAcceptsRow(int sourceRow,
                        const QModelIndex &sourceParent) const override;

private:
  QList<int> m_searchRoles{Qt::DisplayRole};
  QString m_searchText;
  QStringList m_tokens;
  RowPredicate m_rowPredicate;
  CategoryPredicate m_categoryPredicate;
  bool m_editable = false;
};

}