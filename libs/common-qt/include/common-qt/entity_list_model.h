#pragma once

#include <common-qt/multi_token_filter_proxy_model.h>
#include <QList>
#include <QStandardItem>
#include <QStandardItemModel>
#include <functional>
#include <utility>

namespace CommonUi {

/// Generic list model with `QList<T>` storage and a filterable item-model view.
template <typename T>
class EntityListModel : public MultiTokenFilterProxyModel {
public:
  using RowBuilder = std::function<QStandardItem *(const T &item)>;

  explicit EntityListModel(QObject *parent = nullptr)
      : MultiTokenFilterProxyModel(parent) {
    setSourceModel(&m_storage);
  }

  void setRowBuilder(RowBuilder builder) {
    m_rowBuilder = std::move(builder);
  }

  void clearEntities() {
    m_entries.clear();
    m_storage.clear();
    m_storage.setColumnCount(1);
  }

  void setEntities(QList<T> entries) {
    m_entries = std::move(entries);
    rebuildStorage();
  }

  void appendEntities(const QList<T> &newEntries) {
    if (newEntries.isEmpty()) {
      return;
    }
    m_storage.setColumnCount(1);
    for (const T &entry : newEntries) {
      m_entries.append(entry);
      if (m_rowBuilder) {
        m_storage.appendRow(m_rowBuilder(entry));
      } else {
        m_storage.appendRow(new QStandardItem());
      }
    }
  }

  void appendEntity(T entry) {
    m_storage.setColumnCount(1);
    m_entries.append(std::move(entry));
    if (m_rowBuilder) {
      m_storage.appendRow(m_rowBuilder(m_entries.constLast()));
    } else {
      m_storage.appendRow(new QStandardItem());
    }
  }

  void rebuildStorage() {
    m_storage.clear();
    m_storage.setColumnCount(1);
    if (!m_rowBuilder) {
      return;
    }
    for (const T &entry : m_entries) {
      m_storage.appendRow(m_rowBuilder(entry));
    }
  }

  const T *entityAt(int viewRow) const {
    const QModelIndex src = mapToSource(index(viewRow, 0));
    return (src.isValid() && src.row() >= 0 && src.row() < m_entries.size())
               ? &m_entries.at(src.row())
               : nullptr;
  }

  T *entityAt(int viewRow) {
    const QModelIndex src = mapToSource(index(viewRow, 0));
    return (src.isValid() && src.row() >= 0 && src.row() < m_entries.size())
               ? &m_entries[src.row()]
               : nullptr;
  }

  bool removeEntityAt(int viewRow) {
    const QModelIndex src = mapToSource(index(viewRow, 0));
    if (!src.isValid() || src.row() < 0 || src.row() >= m_entries.size()) {
      return false;
    }
    const int srcRow = src.row();
    m_entries.removeAt(srcRow);
    m_storage.removeRow(srcRow);
    return true;
  }

  const QList<T> &entities() const { return m_entries; }
  QList<T> &entities() { return m_entries; }

  /// Virtual so a model that pages or filters its own storage (cliphist's
  /// "Pinned only" view) can report the count it is actually showing.
  virtual int totalCount() const { return m_entries.size(); }
  int matchedCount() const { return rowCount(); }

  QStandardItemModel &storageModel() { return m_storage; }
  const QStandardItemModel &storageModel() const { return m_storage; }

protected:
  QList<T> m_entries;
  QStandardItemModel m_storage;
  RowBuilder m_rowBuilder;
};

}
