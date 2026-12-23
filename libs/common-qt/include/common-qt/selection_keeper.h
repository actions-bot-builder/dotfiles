#pragma once

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

class QAbstractItemView;
class QEvent;
class QItemSelectionModel;
class QModelIndex;
class QTreeView;

namespace CommonUi {

/// Remembers a stable key across a model rebuild and restores the row it
/// identifies. Rows are addressed by key, not by row number, because a sort or
/// a refresh moves them.
class SelectionKeeper : public QObject {
  Q_OBJECT
public:
  using KeyResolver = std::function<QString(const QModelIndex &)>;

  SelectionKeeper(QAbstractItemView *view, KeyResolver keyOf, QObject *parent = nullptr);

  void setKey(const QString &key);
  QString key() const { return m_key; }

  /// Selects the row whose key matches and scrolls to it. Returns whether a row
  /// was found.
  bool restore();

signals:
  void keyChanged(const QString &key);

private:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void refreshSelectionModel();
  void onCurrentChanged(const QModelIndex &current);

  QPointer<QAbstractItemView> m_view;
  QPointer<QItemSelectionModel> m_selectionModel;
  KeyResolver m_keyOf;
  QString m_key;
  bool m_restoring = false;
};

/// Remembers which tree rows are expanded by key.
class ExpandedStateKeeper : public QObject {
  Q_OBJECT
public:
  using KeyResolver = std::function<QString(const QModelIndex &)>;

  ExpandedStateKeeper(QTreeView *view, KeyResolver keyOf, QObject *parent = nullptr);

  QStringList expandedKeys() const;
  void restore(const QStringList &keys);
  void snapshot();

private:
  void visit(const QModelIndex &parent, QStringList &keys) const;

  QTreeView *m_view = nullptr;
  KeyResolver m_keyOf;
  QSet<QString> m_keys;
};

}
